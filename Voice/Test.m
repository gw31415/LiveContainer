#include "Chain.h"
#include "Route.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

// Exercise the property policy without changing the Mac's input device.
static UInt32 mockValues[2]={0,1};
static int writes;
static bool refuseWrite;
static OSStatus mockRead(AudioUnit u,AudioUnitPropertyID id,AudioUnitScope scope,
                         AudioUnitElement bus,void *data,UInt32 *size) {
    assert(scope==kAudioUnitScope_Global && *size==sizeof(UInt32));
    if (bus) return kAudioUnitErr_InvalidElement;
    *(UInt32 *)data=mockValues[id==kAUVoiceIOProperty_VoiceProcessingEnableAGC];
    return noErr;
}
static OSStatus mockWrite(AudioUnit u,AudioUnitPropertyID id,AudioUnitScope scope,
                          AudioUnitElement bus,const void *data,UInt32 size) {
    assert(scope==kAudioUnitScope_Global && bus==0 && size==sizeof(UInt32));
    if (refuseWrite) return kAudioUnitErr_InvalidProperty;
    writes++;
    mockValues[id==kAUVoiceIOProperty_VoiceProcessingEnableAGC]=*(const UInt32 *)data;
    return noErr;
}
#define AudioUnitGetProperty mockRead
#define AudioUnitSetProperty mockWrite
#include "Processing.h"
#undef AudioUnitGetProperty
#undef AudioUnitSetProperty
static void testProperties(void) {
    VoiceProcessing p={0};
    AudioUnitPropertyID bp=kAUVoiceIOProperty_BypassVoiceProcessing;
    AudioUnitPropertyID agc=kAUVoiceIOProperty_VoiceProcessingEnableAGC;
    assert(!voiceOverride(NULL,bp,&p.bypass,0) && writes==0);
    assert(!voiceOverride(NULL,agc,&p.agc,1) && mockValues[1]==0 && !mockValues[0]);
    assert(!voiceOverride(NULL,bp,&p.bypass,2) && mockValues[0] && !mockValues[1]);
    refuseWrite=true;
    assert(voiceOverride(NULL,bp,&p.bypass,0) && p.bypass.overridden);
    refuseWrite=false;
    assert(!voiceOverride(NULL,bp,&p.bypass,0) && !mockValues[0]);
    assert(!voiceOverride(NULL,agc,&p.agc,0) && mockValues[1]);
    assert(writes==4);
    puts("Voice processing override, failure and restore OK");
}

static void start(VoiceChain *c, VoiceOptions options) {
    voicePublish(options);
    voiceReset(c,voiceSnapshot());
}

int main(void) {
    testProperties();
    assert(!voiceNeedsRepair(true,false,false,false,2,6,8,12));
    assert(voiceNeedsRepair(true,false,false,false,2,2,8,12));
    assert(voiceNeedsRepair(true,false,false,false,0,0,8,8));
    assert(voiceNeedsRepair(true,false,false,false,2,2,8,8));
    assert(voiceNeedsRepair(true,false,false,true,2,6,8,12));
    assert(voiceNeedsRepair(true,false,true,false,0,0,0,0));
    assert(!voiceNeedsRepair(false,false,true,true,2,2,8,8));
    assert(!voiceNeedsRepair(true,true,true,true,2,2,8,8));
    VoiceChain *c = calloc(1,sizeof(*c));
    VoiceFormat f = {1,4,false};
    float x[480], y[480];
    AudioBufferList a = {1,{{1,sizeof(x),x}}}, b = {1,{{1,sizeof(y),y}}};
    start(c,(VoiceOptions){.monitor=true,.monitorGain=.5,.programGain=.25});
    for (int i=0;i<480;i++) { x[i]=.25; y[i]=.5; }
    voiceInput(c,f,&a,480,true);
    voiceOutput(c,f,&b,480,NULL,true);
    assert(x[479]==.25 && y[479]==.25);
    voiceInput(c,f,&a,480,true);
    voiceOutput(c,f,&b,480,NULL,false);
    assert(c->head==c->tail && y[0]==.25);
    start(c,(VoiceOptions){.gate=true});
    for (int i=0;i<480;i++) x[i]=.0001;
    voiceInput(c,f,&a,480,true);
    assert(x[479]==0 && c->head==0);
    int16_t samples[]={-32768,32767,0,1};
    AudioBufferList pair={1,{{2,sizeof(samples),samples}}};
    voiceInput(c,(VoiceFormat){2,2,false},&pair,3,true);
    assert(samples[0]==-32768);
    voiceInput(c,(VoiceFormat){2,2,false},&pair,2,true);
    assert(samples[0]==0 && samples[1]==0);
    for (int m=0;m<4;m++) {
        start(c,(VoiceOptions){.pitch=m&1?3:0,.formant=m&2?1.5:0,.reduce=m==0||m==3});
        double energy=0, diff=0;
        for (int block=0;block<100;block++) {
            for (int i=0;i<480;i++) x[i]=y[i]=.3*sin(2*M_PI*220*(480*block+i)/48000);
            voiceInput(c,f,&a,480,false);
            assert(!c->failed);
            for (int i=0;i<480;i++) {
                assert(isfinite(x[i]) && fabs(x[i])<=1);
                energy+=x[i]*x[i];
                diff+=fabs(x[i]-y[i]);
            }
        }
        printf("mode %d energy %.3f difference %.3f\n",m,energy,diff);
        assert(energy>0 && diff>1);
    }
    VoiceOptions live={.monitor=true,.monitorGain=.5,.programGain=1};
    start(c,live);
    void *noise=c->noise;
    double diff=0;
    // 120 control events/s during a two-second drag, with no unit restart.
    for (int step=0;step<240;step++) {
        live.pitch=step<120 ? step*.05f : 6-(step-120)*.05f;
        live.formant=-live.pitch*.5f;
        live.monitorGain=.2f+step*.005f;
        live.programGain=1-step*.003f;
        voicePublish(live);
        float previous=c->pitch;
        for (int i=0;i<400;i++) x[i]=y[i]=.3f*sin(2*M_PI*220*(400*step+i)/48000);
        voiceInput(c,f,&a,400,true);
        assert(!c->failed && c->noise==noise);
        if(step>1 && step<120) assert(c->pitch>previous && c->pitch<live.pitch);
        if(step>122) assert(c->pitch<previous && c->pitch>live.pitch);
        assert(fabsf(c->formant-live.formant)<.05f);
        for(int i=0;i<400;i++) diff+=fabs(x[i]-y[i]);
        voiceOutput(c,f,&b,400,NULL,true);
        assert(fabs(c->monitor-live.monitorGain)<.001 && fabs(c->program-live.programGain)<.001);
    }
    assert(diff>100);
    printf("240 live updates OK, difference %.3f\n",diff);
    for (int j=0;j<40;j++) {
        live.gate=j&1; live.reduce=j&2; live.monitor=j&4;
        live.pitch=j&8 ? 12 : -12; live.formant=-live.pitch;
        voicePublish(live);
        voiceInput(c,f,&a,480,true);
        voiceOutput(c,f,&b,480,NULL,true);
        assert(!c->failed && c->noise==noise);
        for(int i=0;i<480;i++) assert(isfinite(x[i]) && isfinite(y[i]));
    }
    // Verify an audible pitch change while a single stream is running.
    // Search the dominant frequency of the last 100 ms of each plateau.
    start(c,(VoiceOptions){0});
    for (int semitones=0;semitones<=6;semitones+=3) {
        voicePublish((VoiceOptions){.pitch=semitones});
        float tone[4800];
        for (int block=0;block<30;block++) {
            for(int i=0;i<480;i++) x[i]=.3f*sin(2*M_PI*220*(480*block+i)/48000);
            voiceInput(c,f,&a,480,false);
            if (block>=20) memcpy(tone+(block-20)*480,x,sizeof(x));
        }
        int peak=0;
        double power=0;
        for (int hz=150;hz<=380;hz++) {
            double re=0,im=0;
            for(int i=0;i<4800;i++) {
                double phase=2*M_PI*hz*i/48000;
                re+=tone[i]*cos(phase);
                im+=tone[i]*sin(phase);
            }
            if (re*re+im*im>power) { peak=hz; power=re*re+im*im; }
        }
        printf("%d st -> %d Hz\n",semitones,peak);
        assert(abs(peak-(int)round(220*exp2(semitones/12.)))<=12);
    }
    start(c,(VoiceOptions){.monitor=true,.monitorGain=1,.programGain=1});
    for (int i=0;i<VoiceStageCount;i++) voiceTakePeak(i);
    atomic_store(&voiceUnderruns,0);
    atomic_store(&voiceMissingFrames,0);
    for (int i=0;i<480;i++) x[i]=.25f;
    voiceInput(c,f,&a,240,true);
    for(int i=0;i<VoiceStageCount;i++) {
        assert(fabsf(voiceTakePeak(i)-.25f)<.0001f);
        assert(voiceTakePeak(i)==0);
    }
    voiceOutput(c,f,&b,480,NULL,true);
    assert(voiceUnderruns==1 && voiceMissingFrames==240);
    AudioUnitRenderActionFlags silent=kAudioUnitRenderAction_OutputIsSilence;
    voiceOutput(c,f,&b,480,&silent,true);
    assert(voiceUnderruns==2 && voiceMissingFrames==720);
    voiceOutput(c,f,&b,480,NULL,false);
    voicePublish((VoiceOptions){0});
    voiceOutput(c,f,&b,480,NULL,true);
    assert(voiceUnderruns==2 && voiceMissingFrames==720);
    start(c,(VoiceOptions){.gate=true});
    for(int i=0;i<480;i++) x[i]=.002f;
    voiceInput(c,f,&a,480,false);
    assert(voiceTakePeak(VoiceMic)>.0019f && voiceTakePeak(VoiceClean)>.0019f);
    assert(voiceTakePeak(VoiceKoe)==0);
    puts("3 meter taps, gate and monitor underruns OK");
    voiceDisposeChain(c);
    atomic_store(&voiceInputGain,0.5f);
    start(c,(VoiceOptions){0});
    for(int i=0;i<480;i++) x[i]=.25f;
    voiceInput(c,f,&a,480,false);
    assert(fabsf(x[479]-.125f)<.0001f);
    assert(fabsf(voiceMicRMS-.25f)<.0001f && fabsf(voiceOutRMS-.125f)<.0001f);
    atomic_store(&voiceInputGain,1.f);
    voiceInput(c,f,&a,480,false);
    assert(x[0]>.0625f && x[0]<.063f && fabsf(x[479]-.125f)<.0001f);
    voiceDisposeChain(c);
    // Gain alone must preserve channels, even with opposite polarity.
    atomic_store(&voiceInputGain,.5f);
    start(c,(VoiceOptions){0});
    samples[0]=16000; samples[1]=-16000;
    voiceInput(c,(VoiceFormat){2,2,false},&pair,1,false);
    printf("trim stereo: %d %d\n",samples[0],samples[1]);
    bool stereoOK=samples[0]==8000 && samples[1]==-8000;
    atomic_store(&voiceInputGain,1);
    // A large input callback can feed several smaller playback callbacks.
    start(c,(VoiceOptions){.monitor=true,.monitorGain=1,.programGain=1});
    float burst[1920];
    AudioBufferList input={1,{{1,sizeof(burst),burst}}};
    for (int i=0;i<1920;i++) burst[i]=(i+1)/2048.f;
    atomic_store(&voiceMissingFrames,0);
    bool ordered=true;
    for (int k=0;k<6;k++) {
        voiceInput(c,f,&input,1920,true);
        for (int j=0;j<4;j++) {
            memset(y,0,sizeof(y));
            voiceOutput(c,f,&b,480,NULL,true);
            if (memcmp(y,burst+j*480,sizeof(y))) ordered=false;
        }
    }
    printf("1920 -> 4 x 480: ordered=%d missing=%u\n",ordered,atomic_load(&voiceMissingFrames));
    fflush(stdout);
    assert(stereoOK && ordered && !voiceMissingFrames);
    // Drop only samples captured before a device change, even across wrap.
    atomic_store(&c->head,UINT_MAX-80);
    atomic_store(&c->tail,UINT_MAX-80);
    for (int i=0;i<480;i++) x[i]=.25f;
    voiceInput(c,f,&a,240,true);
    voiceFlushMonitor(c);
    for (int i=0;i<480;i++) x[i]=.5f;
    voiceInput(c,f,&a,240,true);
    memset(y,0,sizeof(y));
    voiceOutput(c,f,&b,240,NULL,true);
    assert(y[0]==.5f && y[239]==.5f && c->head==c->tail);
    for (int j=1;j<=3;j++) {
        for (int i=0;i<240;i++) x[i]=j*.125f;
        voiceInput(c,f,&a,240,true);
    }
    memset(y,0,sizeof(y));
    voiceOutput(c,f,&b,240,NULL,true);
    assert(y[0]==.375f && c->head==c->tail);
    puts("Device boundary, counter wrap, 5ms stale queue trim OK");
    voiceDisposeChain(c);
    free(c);
    puts("Voice chain OK");
}

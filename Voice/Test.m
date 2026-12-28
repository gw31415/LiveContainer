#include "Chain.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static void start(VoiceChain *c, VoiceOptions options) {
    voicePublish(options);
    voiceReset(c,voiceSnapshot());
}

int main(void) {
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
    voiceDisposeChain(c);
    free(c);
    puts("Voice chain OK");
}

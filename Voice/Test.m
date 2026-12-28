#include "Chain.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

int main(void) {
    VoiceChain *c = calloc(1,sizeof(*c));
    VoiceFormat f = {1,4,false};
    float x[480], y[480];
    AudioBufferList a = {1,{{1,sizeof(x),x}}}, b = {1,{{1,sizeof(y),y}}};
    voiceReset(c,(VoiceOptions){.monitor=true,.monitorGain=.5,.programGain=.25});
    for (int i=0;i<480;i++) { x[i]=.25; y[i]=.5; }
    voiceInput(c,f,&a,480,true);
    voiceOutput(c,f,&b,480,NULL,true);
    assert(x[479]==.25 && y[479]==.25);
    voiceInput(c,f,&a,480,true);
    voiceOutput(c,f,&b,480,NULL,false);
    assert(c->head==c->tail && y[0]==.25);
    voiceReset(c,(VoiceOptions){.gate=true});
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
        voiceReset(c,(VoiceOptions){.pitch=m&1?3:0,.formant=m&2?1.5:0,.reduce=m==0||m==3});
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
    voiceReset(c,(VoiceOptions){0});
    free(c);
    puts("Voice chain OK");
}

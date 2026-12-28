#pragma once
#include <AudioToolbox/AudioToolbox.h>
#include <stdatomic.h>
#include <math.h>
#include <string.h>
#include "monitor.h"
#include "specbleach_denoiser.h"

extern specbleach_denoiser *ar_denoise_create(unsigned frames, float db);
typedef uint32_t (*VoiceRender)(dsp_Processor *, uint64_t, uint64_t);
typedef struct {
    bool gate, reduce, monitor;
    float pitch, formant, programGain, monitorGain;
} VoiceOptions;

// A whole gesture update is published as one lock-free word. Pitch/formant
// use cents, and the two linear monitor gains use unsigned Q2.16.
_Static_assert(ATOMIC_LLONG_LOCK_FREE == 2, "audio controls must be lock free");
static _Atomic unsigned long long voiceControls;
static unsigned long long voiceFixed(float x, float scale, float limit) {
    return (unsigned long long)roundf(fmaxf(0, fminf(limit, x)) * scale);
}
static void voicePublish(VoiceOptions o) {
    unsigned long long word = voiceFixed(o.pitch+12,100,24)
        | voiceFixed(o.formant+12,100,24)<<12
        | voiceFixed(o.programGain,65536,1)<<24
        | voiceFixed(o.monitorGain,65536,3.99f)<<42
        | (unsigned long long)o.gate<<60
        | (unsigned long long)o.reduce<<61
        | (unsigned long long)o.monitor<<62;
    atomic_store_explicit(&voiceControls,word,memory_order_relaxed);
}
static VoiceOptions voiceSnapshot(void) {
    unsigned long long w = atomic_load_explicit(&voiceControls,memory_order_relaxed);
    return (VoiceOptions){
        .pitch = ((int)(w&4095)-1200)*.01f,
        .formant = ((int)((w>>12)&4095)-1200)*.01f,
        .programGain = ((w>>24)&262143)/65536.f,
        .monitorGain = ((w>>42)&262143)/65536.f,
        .gate = (w>>60)&1, .reduce = (w>>61)&1, .monitor = (w>>62)&1
    };
}

static _Atomic float voiceInputGain=1.f, voiceMicRMS, voiceOutRMS;
// Peak magnitudes. The panel consumes each interval with atomic exchange.
// All units in the guest contribute, with no locks or allocations on render.
enum { VoiceMic, VoiceClean, VoiceKoe, VoiceStageCount };
static _Atomic unsigned voicePeaks[VoiceStageCount];
static _Atomic unsigned voiceUnderruns, voiceMissingFrames;
static inline void voicePeak(unsigned stage, float amplitude) {
    unsigned peak=(unsigned)(fminf(1,amplitude)*16777216.f);
    unsigned prev=atomic_load_explicit(&voicePeaks[stage],memory_order_relaxed);
    while (peak>prev && !atomic_compare_exchange_weak_explicit(
        &voicePeaks[stage],&prev,peak,memory_order_relaxed,memory_order_relaxed)) {}
}

static float voiceTakePeak(unsigned stage) {
    return atomic_exchange_explicit(&voicePeaks[stage],0,memory_order_relaxed)/16777216.f;
}

enum { VoiceCapacity = 8192 };
typedef struct {
    // Capture and playback never mutate the same smoothing state.
    float pitch, formant, reduction, wet, inputGain;
    float delayed[128];
    unsigned cursor;
    float program, monitor;
    dsp_Processor dsp;
    VoiceRender render;

    specbleach_denoiser *noise;
    float envelope, gain;
    bool failed;
    // One input producer and one playout consumer per duplex unit.
    _Atomic unsigned head, tail, captureFrames, discardThrough;
    _Atomic bool discardPending;
    float samples[VoiceCapacity];
} VoiceChain;

// Initialize once on the control thread, including initially bypassed stages.
static void voiceDisposeChain(VoiceChain *c) {
    if (c->noise) specbleach_denoiser_free(c->noise);
    memset(c,0,sizeof(*c));
}
static void voiceReset(VoiceChain *c, VoiceOptions o) {
    voiceDisposeChain(c);
    c->noise = ar_denoise_create(128,9.f);
    c->render = (VoiceRender)koe_monitor_callback();
    c->failed = !c->render || !koe_monitor_prepare(&c->dsp);
    c->pitch=o.pitch;
    c->formant=o.formant;
    c->reduction=o.reduce;
    c->wet=o.gate || o.reduce || o.pitch || o.formant;
    c->inputGain=atomic_load(&voiceInputGain);
    c->gain=!o.gate;
    c->program=o.monitor ? o.programGain : 1;
    c->monitor=o.monitor ? o.monitorGain : 0;
}

static float voiceApproach(float value, float target, float step) {
    return value + fmaxf(-step,fminf(step,target-value));
}

static float voiceClip(float x) {
    return isfinite(x) ? fmaxf(-1, fminf(x, 1)) : 0;
}

// Keep both paths warm. Align the dry denoiser path with AudioRouter's
// 128-frame latency so a switch never splices unrelated points in time.
static void voiceProcess(VoiceChain *c, float *x, unsigned n, VoiceOptions o) {
    float clean[64], cleanPeak=0;
    bool ok = c->noise && specbleach_denoiser_process(c->noise,n,x,clean);
    if (!ok && (o.reduce || c->reduction)) c->failed=true;
    for (unsigned i=0;i<n;i++) {
        float dry=c->delayed[c->cursor];
        c->delayed[c->cursor]=x[i];
        c->cursor=(c->cursor+1)%128;
        c->reduction=voiceApproach(c->reduction,o.reduce,1.f/480);
        float sample=ok ? dry+(clean[i]-dry)*c->reduction : dry;
        cleanPeak=fmaxf(cleanPeak,fabsf(sample));
        c->envelope=fmaxf(fabsf(sample),c->envelope*.9996f);
        float target=!o.gate || c->envelope>=.003981f;
        c->gain+=(target-c->gain)*(target ? .02f : .001f);
        c->dsp.scratch[i]=sample*c->gain;
    }
    voicePeak(VoiceClean,cleanPeak);
    // About 8 ms time constant, independent of the host's callback size.
    float alpha=-expm1f(-(float)n/384.f);
    c->pitch+=(o.pitch-c->pitch)*alpha;
    c->formant+=(o.formant-c->formant)*alpha;
    if (fabsf(o.pitch-c->pitch)<.001f) c->pitch=o.pitch;
    if (fabsf(o.formant-c->formant)<.001f) c->formant=o.formant;
    float pair[]={c->pitch,c->formant};
    uint64_t mix;
    memcpy(&mix,pair,sizeof(mix));
    if (!c->failed && !c->render(&c->dsp,mix,n)) c->failed=true;
    float target=o.gate || o.reduce || o.pitch || o.formant;
    for (unsigned i=0;i<n;i++) {
        c->wet=voiceApproach(c->wet,target,1.f/480);
        x[i]=c->failed ? 0 : x[i]*(1-c->wet)+c->dsp.scratch[i]*c->wet;
    }
}

typedef struct { unsigned channels, bytes; bool planar; } VoiceFormat;
static VoiceFormat voiceFormat(AudioStreamBasicDescription f) {
    bool planar = f.mFormatFlags & kAudioFormatFlagIsNonInterleaved;
    bool fp = f.mFormatFlags & kAudioFormatFlagIsFloat;
    unsigned bytes = fp ? 4 : 2;
    if (f.mFormatID != kAudioFormatLinearPCM || f.mSampleRate != 48000 ||
        !f.mChannelsPerFrame || f.mChannelsPerFrame > 2 ||
        (f.mFormatFlags & kAudioFormatFlagIsBigEndian) ||
        (!fp && !(f.mFormatFlags & kAudioFormatFlagIsSignedInteger)) ||
        f.mBitsPerChannel != bytes * 8 ||
        f.mBytesPerFrame != bytes * (planar ? 1 : f.mChannelsPerFrame))
        return (VoiceFormat){0};
    return (VoiceFormat){f.mChannelsPerFrame, bytes, planar};
}

static bool voiceValid(VoiceFormat f, AudioBufferList *a, unsigned n) {
    if (!f.channels || !a || !n || n > VoiceCapacity ||
        a->mNumberBuffers != (f.planar ? f.channels : 1)) return false;
    for (unsigned i = 0; i < a->mNumberBuffers; ++i) {
        AudioBuffer b = a->mBuffers[i];
        if (!b.mData || b.mNumberChannels != (f.planar ? 1 : f.channels) ||
            b.mDataByteSize < n * b.mNumberChannels * f.bytes) return false;
    }
    return true;
}

static void *voiceSample(VoiceFormat f, AudioBufferList *a, unsigned i, unsigned channel) {
    unsigned index = f.planar ? i : i * f.channels + channel;
    return (char *)a->mBuffers[f.planar ? channel : 0].mData + index * f.bytes;
}
static float voiceRead(void *p, unsigned bytes) {
    return bytes == 4 ? voiceClip(*(float *)p) : *(int16_t *)p / 32768.f;
}
static void voiceWrite(void *p, unsigned bytes, float value) {
    float v = voiceClip(value);
    if (bytes == 4) *(float *)p = v;
    else *(int16_t *)p = (int16_t)fminf(32767, roundf(v * 32768));
}

static void voiceInput(VoiceChain *c, VoiceFormat f, AudioBufferList *a, unsigned n, bool listen) {
    if (!voiceValid(f, a, n)) return;
    unsigned head = atomic_load_explicit(&c->head, memory_order_relaxed);
    unsigned room = VoiceCapacity - (head - atomic_load_explicit(&c->tail, memory_order_acquire));
    bool queue = listen && voiceSnapshot().monitor && room >= n;
    float inputPeak=0, outputPeak=0, inPower=0, outPower=0;
    for (unsigned pos = 0; pos < n;) {
        VoiceOptions o=voiceSnapshot();
        float targetGain=atomic_load_explicit(&voiceInputGain,memory_order_relaxed);
        bool trim=targetGain!=1 || c->inputGain!=1;
        bool effect=c->wet || o.gate || o.reduce || o.pitch || o.formant || c->failed;
        bool stereoTrim=trim && !effect && f.channels==2;
        float x[64];
        unsigned count = n - pos > 64 ? 64 : n - pos;
        for (unsigned i = 0; i < count; ++i) {
            x[i] = 0;
            for (unsigned j = 0; j < f.channels; ++j)
                x[i] += voiceRead(voiceSample(f,a,pos+i,j), f.bytes) / f.channels;
            inputPeak=fmaxf(inputPeak,fabsf(x[i]));
            inPower+=x[i]*x[i];
            c->inputGain=voiceApproach(c->inputGain,targetGain,1.f/480);
            x[i]*=c->inputGain;
            // The monitor is mono, but a trim-only guest capture stays stereo.
            if (stereoTrim) for (unsigned j=0;j<2;j++) {
                void *p=voiceSample(f,a,pos+i,j);
                voiceWrite(p,f.bytes,voiceRead(p,f.bytes)*c->inputGain);
            }
        }
        voiceProcess(c, x, count, o);
        for (unsigned i = 0; i < count; ++i) {
            outPower+=x[i]*x[i];
            outputPeak=fmaxf(outputPeak,fabsf(x[i]));
            if (effect || c->failed || (trim && !stereoTrim)) for (unsigned j = 0; j < f.channels; ++j)
                voiceWrite(voiceSample(f,a,pos+i,j), f.bytes, x[i]);
            if (queue) c->samples[head++ % VoiceCapacity] = voiceClip(x[i]);
        }
        pos += count;
    }
    if (n) {
        atomic_store(&voiceMicRMS,sqrtf(inPower/n));
        atomic_store(&voiceOutRMS,sqrtf(outPower/n));
    }
    voicePeak(VoiceMic,inputPeak);
    voicePeak(VoiceKoe,outputPeak);
    if (queue) {
        atomic_store_explicit(&c->captureFrames,n,memory_order_relaxed);
        atomic_store_explicit(&c->head, head, memory_order_release);
    }
}

// Control thread marks the old route boundary. Only playback advances tail.
static void voiceFlushMonitor(VoiceChain *c) {
    atomic_store(&c->discardThrough,atomic_load(&c->head));
    atomic_store(&c->discardPending,true);
}

static void voiceOutput(VoiceChain *c, VoiceFormat f, AudioBufferList *a, unsigned n,
                        AudioUnitRenderActionFlags *flags, bool listen) {
    if (!voiceValid(f,a,n)) return;
    VoiceOptions o=voiceSnapshot();
    bool flush=atomic_exchange_explicit(&c->discardPending,false,memory_order_acquire);
    unsigned boundary=flush ? atomic_load(&c->discardThrough) : 0;
    unsigned head = atomic_load_explicit(&c->head, memory_order_acquire);
    unsigned tail = atomic_load_explicit(&c->tail, memory_order_relaxed);
    if (!listen || (!o.monitor && c->monitor==0 && c->program==1)) {
        c->monitor=0;
        c->program=1;
        atomic_store_explicit(&c->tail, head, memory_order_release);
        return;
    }
    if (flush && boundary-tail<=head-tail) {
        tail=boundary;
        atomic_store_explicit(&c->tail,tail,memory_order_release);
    }
    // Count missing monitor data even if the guest output buffer is silent.
    // One event per short playback request, including startup starvation.
    unsigned available=head-tail;
    if (o.monitor && available<n) {
        atomic_fetch_add_explicit(&voiceUnderruns,1,memory_order_relaxed);
        atomic_fetch_add_explicit(&voiceMissingFrames,n-available,memory_order_relaxed);
    }
    // One capture burst may span multiple playback callbacks. Only trim
    // stale backlog beyond that burst, preserving the newest complete input.
    unsigned burst=atomic_load_explicit(&c->captureFrames,memory_order_relaxed);
    // Preserve one burst or 5 ms of jitter tolerance, whichever is larger.
    unsigned slack=burst>240 ? burst : 240;
    if (available>n+slack) tail=head-(burst>n ? burst : n);
    bool silent = flags && (*flags & kAudioUnitRenderAction_OutputIsSilence);
    if (silent && tail == head && o.monitor) return;
    for (unsigned i = 0; i < n; ++i) {
        if (!(i%64)) o=voiceSnapshot();
        c->program=voiceApproach(c->program,o.monitor ? o.programGain : 1,1.f/480);
        c->monitor=voiceApproach(c->monitor,o.monitor ? o.monitorGain : 0,1.f/480);
        float wet = tail == head ? 0 : c->samples[tail++ % VoiceCapacity];
        for (unsigned j = 0; j < f.channels; ++j) {
            void *p = voiceSample(f,a,i,j);
            float dry = silent ? 0 : voiceRead(p,f.bytes);
            voiceWrite(p,f.bytes,dry*c->program + wet*c->monitor);
        }
    }
    if (!o.monitor && c->monitor==0) tail=head;
    atomic_store_explicit(&c->tail, tail, memory_order_release);
    if (flags) *flags &= ~kAudioUnitRenderAction_OutputIsSilence;
}

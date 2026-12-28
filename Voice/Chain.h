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

enum { VoiceCapacity = 8192 };
typedef struct {
    VoiceOptions options;
    dsp_Processor dsp;
    VoiceRender render;
    uint64_t mix;
    specbleach_denoiser *noise;
    float envelope, gain;
    bool failed;
    // One input producer and one playout consumer per duplex unit.
    _Atomic unsigned head, tail;
    float samples[VoiceCapacity];
} VoiceChain;

// Only call while stopped. Koe's processor requires a zero-filled initial state.
static void voiceReset(VoiceChain *c, VoiceOptions options) {
    if (c->noise) specbleach_denoiser_free(c->noise);
    memset(c, 0, sizeof(*c));
    c->options = options;
    if (options.reduce) {
        c->noise = ar_denoise_create(128, 9.f);
        c->failed = !c->noise;
    }
    if (options.pitch || options.formant) {
        float pair[] = {options.pitch, options.formant};
        memcpy(&c->mix, pair, sizeof(pair));
        c->render = (VoiceRender)koe_monitor_callback();
        if (!c->render || !koe_monitor_prepare(&c->dsp)) c->failed = true;
    }
}

static float voiceClip(float x) {
    return isfinite(x) ? fmaxf(-1, fminf(x, 1)) : 0;
}

static void voiceProcess(VoiceChain *c, float *x, unsigned n) {
    if (!c->failed && c->noise && !specbleach_denoiser_process(c->noise, n, x, x))
        c->failed = true;
    if (c->options.gate) {
        for (unsigned i = 0; i < n; ++i) {
            // -48 dBFS peak threshold, decay and smooth edges at 48 kHz.
            c->envelope = fmaxf(fabsf(x[i]), c->envelope * .9996f);
            float target = c->envelope >= .003981f;
            c->gain += (target - c->gain) * (target ? .02f : .001f);
            x[i] *= c->gain;
        }
    }
    if (!c->failed && c->render) {
        memcpy(c->dsp.scratch, x, n * sizeof(float));
        if (!c->render(&c->dsp, c->mix, n)) c->failed = true;
        memcpy(x, c->dsp.scratch, n * sizeof(float));
    }
    if (c->failed) memset(x, 0, n * sizeof(float));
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
    bool queue = listen && c->options.monitor && room >= n;
    bool effect = c->options.gate || c->options.reduce || c->render || c->failed;
    if (!effect && !queue) return;
    for (unsigned pos = 0; pos < n;) {
        float x[256];
        unsigned count = n - pos > 256 ? 256 : n - pos;
        for (unsigned i = 0; i < count; ++i) {
            x[i] = 0;
            for (unsigned j = 0; j < f.channels; ++j)
                x[i] += voiceRead(voiceSample(f,a,pos+i,j), f.bytes) / f.channels;
        }
        voiceProcess(c, x, count);
        for (unsigned i = 0; i < count; ++i) {
            if (effect) for (unsigned j = 0; j < f.channels; ++j)
                voiceWrite(voiceSample(f,a,pos+i,j), f.bytes, x[i]);
            if (queue) c->samples[head++ % VoiceCapacity] = voiceClip(x[i]);
        }
        pos += count;
    }
    if (queue) atomic_store_explicit(&c->head, head, memory_order_release);
}

static void voiceOutput(VoiceChain *c, VoiceFormat f, AudioBufferList *a, unsigned n,
                        AudioUnitRenderActionFlags *flags, bool listen) {
    if (!c->options.monitor || !voiceValid(f,a,n)) return;
    unsigned head = atomic_load_explicit(&c->head, memory_order_acquire);
    unsigned tail = atomic_load_explicit(&c->tail, memory_order_relaxed);
    if (!listen) {
        atomic_store_explicit(&c->tail, head, memory_order_release);
        return;
    }
    if (head - tail > n + 1024) tail = head - n;
    bool silent = flags && (*flags & kAudioUnitRenderAction_OutputIsSilence);
    if (silent && tail == head) return;
    for (unsigned i = 0; i < n; ++i) {
        float wet = tail == head ? 0 : c->samples[tail++ % VoiceCapacity];
        for (unsigned j = 0; j < f.channels; ++j) {
            void *p = voiceSample(f,a,i,j);
            float dry = silent ? 0 : voiceRead(p,f.bytes);
            voiceWrite(p,f.bytes,dry*c->options.programGain + wet*c->options.monitorGain);
        }
    }
    atomic_store_explicit(&c->tail, tail, memory_order_release);
    if (flags) *flags &= ~kAudioUnitRenderAction_OutputIsSilence;
}

#pragma once
#include <AudioToolbox/AudioToolbox.h>

// The saved preference is 0 = follow guest, 1 = off, 2 = on.
// Preserve the guest's original value until our override is released.
typedef struct {
    UInt32 saved;
    bool overridden;
} VoiceOverride;

typedef struct {
    VoiceOverride bypass, agc;
    bool active, supported;
} VoiceProcessing;

static OSStatus voiceReadProperty(AudioUnit unit, AudioUnitPropertyID property,
                                  UInt32 *value, UInt32 *bus) {
    *bus=property==kAUVoiceIOProperty_VoiceProcessingEnableAGC ? 1 : 0;
    UInt32 size=sizeof(*value);
    OSStatus error=AudioUnitGetProperty(unit,property,kAudioUnitScope_Global,*bus,value,&size);
    if (error==kAudioUnitErr_InvalidElement) {
        *bus=1-*bus;
        size=sizeof(*value);
        error=AudioUnitGetProperty(unit,property,kAudioUnitScope_Global,*bus,value,&size);
    }
    return error;
}

static OSStatus voiceOverride(AudioUnit unit, AudioUnitPropertyID property,
                              VoiceOverride *state, unsigned choice) {
    if (!choice && !state->overridden) return noErr;
    UInt32 current=0, bus=0;
    OSStatus error=voiceReadProperty(unit,property,&current,&bus);
    if (error) return error;
    if (!state->overridden) state->saved=current;
    UInt32 target=choice ? choice==2 : state->saved;
    if (target!=current) {
        error=AudioUnitSetProperty(unit,property,kAudioUnitScope_Global,bus,&target,sizeof(target));
        if (error) return error;
    }
    state->overridden=choice!=0;
    return noErr;
}

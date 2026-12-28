// Included by the host bootstrap so litehook excludes our own AudioToolbox calls.
#import <AVFoundation/AVFoundation.h>
#include "Chain.h"

typedef struct VoiceCallback {
    AURenderCallbackStruct original;
    struct VoiceUnit *owner;
    struct VoiceCallback *next;
} VoiceCallback;
typedef struct VoiceUnit {
    _Atomic(AudioUnit) unit;
    _Atomic bool running;
    VoiceFormat input, output;
    VoiceCallback *callbacks;
    VoiceChain chain;
} VoiceUnit;

static VoiceUnit voiceUnits[4];
static VoiceOptions voiceOptions;
static _Atomic bool voiceHeadphones;
static char voiceBundle[PATH_MAX];

// dyld and Foundation can use different aliases for the same sandbox.
static const char *voicePath(const char *path) {
    return strncmp(path, "/private/var/", 13) == 0 ? path + 8 : path;
}

static bool voiceGuestImage(const mach_header_u *image) {
    Dl_info info;
    return dladdr(image, &info) && info.dli_fname &&
        !strncmp(voicePath(info.dli_fname), voiceBundle, strlen(voiceBundle));
}

static void voiceRoute(void) {
    NSArray *ports = AVAudioSession.sharedInstance.currentRoute.outputs;
    bool listen = ports.count > 0;
    for (AVAudioSessionPortDescription *port in ports) {
        NSString *type = port.portType;
        listen &= [type isEqual:AVAudioSessionPortHeadphones] ||
                  [type isEqual:AVAudioSessionPortBluetoothHFP] ||
                  [type isEqual:AVAudioSessionPortBluetoothA2DP] ||
                  [type isEqual:AVAudioSessionPortBluetoothLE] ||
                  [type isEqual:AVAudioSessionPortUSBAudio];
    }
    atomic_store(&voiceHeadphones, listen);
}

static VoiceUnit *voiceFind(AudioUnit unit) {
    if (unit) for (unsigned i=0; i<4; ++i)
        if (atomic_load(&voiceUnits[i].unit) == unit) return &voiceUnits[i];
    return NULL;
}

// AudioUnit configuration and disposal are serialized by the caller per unit.
static VoiceUnit *voiceTrack(AudioUnit unit) {
    VoiceUnit *v = voiceFind(unit);
    if (v || !unit) return v;
    AudioComponentDescription d = {0};
    if (AudioComponentGetDescription(AudioComponentInstanceGetComponent(unit), &d) ||
        d.componentType != kAudioUnitType_Output ||
        (d.componentSubType != kAudioUnitSubType_RemoteIO &&
         d.componentSubType != kAudioUnitSubType_VoiceProcessingIO)) return NULL;
    for (unsigned i=0; i<4; ++i) {
        AudioUnit empty = NULL;
        if (atomic_compare_exchange_strong(&voiceUnits[i].unit, &empty, unit)) return &voiceUnits[i];
    }
    return NULL;
}

static VoiceFormat voiceStream(AudioUnit u, AudioUnitScope scope, UInt32 bus) {
    AudioStreamBasicDescription f = {0};
    UInt32 size = sizeof(f);
    if (AudioUnitGetProperty(u, kAudioUnitProperty_StreamFormat, scope, bus, &f, &size))
        return (VoiceFormat){0};
    return voiceFormat(f);
}

static OSStatus voiceStart(AudioUnit unit) {
    VoiceUnit *v = voiceTrack(unit);
    if (v && !atomic_load(&v->running)) {
        UInt32 enabled = 0, size = sizeof(enabled);
        OSStatus status = AudioUnitGetProperty(unit, kAudioOutputUnitProperty_EnableIO,
                                              kAudioUnitScope_Input, 1, &enabled, &size);
        v->input = (status || enabled) ? voiceStream(unit, kAudioUnitScope_Output, 1) : (VoiceFormat){0};
        v->output = voiceStream(unit, kAudioUnitScope_Input, 0);
        voiceReset(&v->chain, voiceOptions);
        if (voiceOptions.monitor) voiceRoute();
        atomic_store(&v->running, true);
    }
    OSStatus result = AudioOutputUnitStart(unit);
    if (result && v) atomic_store(&v->running, false);
    return result;
}

static OSStatus voiceStop(AudioUnit unit) {
    OSStatus result = AudioOutputUnitStop(unit);
    VoiceUnit *v = voiceFind(unit);
    if (!result && v) atomic_store(&v->running, false);
    return result;
}

static OSStatus voiceDispose(AudioComponentInstance unit) {
    VoiceUnit *v = voiceFind(unit);
    OSStatus result = AudioComponentInstanceDispose(unit);
    if (!result && v) {
        atomic_store(&v->running, false);
        voiceReset(&v->chain, (VoiceOptions){0});
        while (v->callbacks) {
            VoiceCallback *cb = v->callbacks;
            v->callbacks = cb->next;
            free(cb);
        }
        atomic_store(&v->unit, NULL);
    }
    return result;
}

static OSStatus voiceCapture(AudioUnit u, AudioUnitRenderActionFlags *flags,
                             const AudioTimeStamp *time, UInt32 bus, UInt32 n, AudioBufferList *a) {
    OSStatus result = AudioUnitRender(u,flags,time,bus,n,a);
    if (result || bus != 1 || (flags && (*flags & kAudioUnitRenderAction_OutputIsSilence))) return result;
    VoiceUnit *v = voiceFind(u);
    if (v && atomic_load(&v->running))
        voiceInput(&v->chain,v->input,a,n,atomic_load(&voiceHeadphones));
    return result;
}

static OSStatus voicePlayback(void *ctx, AudioUnitRenderActionFlags *flags,
                              const AudioTimeStamp *time, UInt32 bus, UInt32 n, AudioBufferList *a) {
    VoiceCallback *cb = ctx;
    VoiceUnit *v = cb->owner;
    OSStatus result = cb->original.inputProc(cb->original.inputProcRefCon,flags,time,bus,n,a);
    if (!result && atomic_load(&v->running) && v->input.channels)
        voiceOutput(&v->chain,v->output,a,n,flags,atomic_load(&voiceHeadphones));
    return result;
}

static OSStatus voiceProperty(AudioUnit u, AudioUnitPropertyID id, AudioUnitScope scope,
                              AudioUnitElement bus, const void *data, UInt32 bytes) {
    if (id == kAudioUnitProperty_SetRenderCallback && !bus &&
        data && bytes == sizeof(AURenderCallbackStruct)) {
        AURenderCallbackStruct original = *(const AURenderCallbackStruct *)data;
        VoiceUnit *v = voiceTrack(u);
        if (v && original.inputProc && original.inputProc != voicePlayback) {
            // Keep immutable contexts alive until disposal, including replaced callbacks.
            VoiceCallback *cb = malloc(sizeof(*cb));
            if (!cb) return kAudio_MemFullError;
            *cb = (VoiceCallback){original,v,v->callbacks};
            AURenderCallbackStruct wrapper = {voicePlayback,cb};
            OSStatus result = AudioUnitSetProperty(u,id,scope,bus,&wrapper,bytes);
            if (result) free(cb);
            else v->callbacks = cb;
            return result;
        }
    }
    return AudioUnitSetProperty(u,id,scope,bus,data,bytes);
}

static void voiceInstall(NSUserDefaults *prefs, NSBundle *guest) {
    if (![prefs boolForKey:@"VoiceEnabled"]) return;
    NSString *path = [guest.bundlePath stringByAppendingString:@"/"];
    if (!path || strlcpy(voiceBundle,voicePath(path.fileSystemRepresentation),sizeof(voiceBundle)) >= sizeof(voiceBundle)) return;
    voiceOptions = (VoiceOptions){
        .gate = [prefs boolForKey:@"VoiceGate"],
        .reduce = [prefs boolForKey:@"VoiceReduce"],
        .monitor = [prefs boolForKey:@"VoiceMonitor"],
        .pitch = [prefs boolForKey:@"VoicePitchOn"] ? [prefs floatForKey:@"VoicePitch"] : 0,
        .formant = [prefs boolForKey:@"VoiceFormantOn"] ? [prefs floatForKey:@"VoiceFormant"] : 0,
        .programGain = powf(10,[prefs floatForKey:@"VoiceProgramDB"]/20),
        .monitorGain = powf(10,[[prefs objectForKey:@"VoiceMonitorDB"] ?: @(-12) floatValue]/20)
    };
    if (voiceOptions.monitor) {
        [NSNotificationCenter.defaultCenter addObserverForName:AVAudioSessionRouteChangeNotification
            object:nil queue:nil usingBlock:^(NSNotification *note){ voiceRoute(); }];
        litehook_rebind_symbol(NULL, AudioUnitSetProperty, voiceProperty, voiceGuestImage);
    }
    litehook_rebind_symbol(NULL, AudioOutputUnitStart, voiceStart, voiceGuestImage);
    litehook_rebind_symbol(NULL, AudioOutputUnitStop, voiceStop, voiceGuestImage);
    litehook_rebind_symbol(NULL, AudioComponentInstanceDispose, voiceDispose, voiceGuestImage);
    litehook_rebind_symbol(NULL, AudioUnitRender, voiceCapture, voiceGuestImage);
}

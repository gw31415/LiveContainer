// Included by the host bootstrap so litehook excludes our own AudioToolbox calls.
#import <AVFoundation/AVFoundation.h>
#include "Chain.h"
#include "Processing.h"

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
    VoiceProcessing processing;
} VoiceUnit;

static VoiceUnit voiceUnits[4];

static _Atomic bool voiceHeadphones;
// Only the control thread and UI touch the property registry. Deregister
// before disposing a unit. Render callbacks never acquire this lock.
static NSObject *voicePropertyLock;
static unsigned voiceBypassChoice, voiceAGCChoice;

static void voiceApplyProcessing(VoiceUnit *v) {
    VoiceProcessing *p=&v->processing;
    if (!p->active || !p->supported) return;
    AudioUnit u=atomic_load(&v->unit);
    voiceOverride(u,kAUVoiceIOProperty_BypassVoiceProcessing,&p->bypass,voiceBypassChoice);
    voiceOverride(u,kAUVoiceIOProperty_VoiceProcessingEnableAGC,&p->agc,voiceAGCChoice);
}

static void voicePreferences(unsigned bypass, unsigned agc) {
    @synchronized(voicePropertyLock) {
        voiceBypassChoice=bypass<=2 ? bypass : 0;
        voiceAGCChoice=agc<=2 ? agc : 0;
        for (unsigned i=0;i<4;i++) voiceApplyProcessing(&voiceUnits[i]);
    }
}

static NSString *voicePropertyText(AudioUnit u, AudioUnitPropertyID property,
                                   VoiceOverride state, unsigned choice, BOOL *on) {
    UInt32 value=0,bus=0;
    OSStatus error=voiceReadProperty(u,property,&value,&bus);
    if (error) return [NSString stringWithFormat:@"取得不可 (%d)",(int)error];
    if (on) *on=value!=0;
    BOOL mismatch=choice ? (value!=(choice==2)) : state.overridden;
    return [NSString stringWithFormat:@"%@%@",value ? @"ON" : @"OFF",mismatch ? @" (未反映)" : @""];
}

static NSString *voiceProcessingStatus(void) {
    @synchronized(voicePropertyLock) {
        BOOL remote=NO;
        for (unsigned i=0;i<4;i++) {
            VoiceUnit *v=&voiceUnits[i];
            VoiceProcessing p=v->processing;
            if (!p.active) continue;
            if (!p.supported) { remote=YES; continue; }
            AudioUnit u=atomic_load(&v->unit);
            BOOL bypassed=NO;
            NSString *bp=voicePropertyText(u,kAUVoiceIOProperty_BypassVoiceProcessing,p.bypass,voiceBypassChoice,&bypassed);
            NSString *agc=bypassed ? @"対象外" :
                voicePropertyText(u,kAUVoiceIOProperty_VoiceProcessingEnableAGC,p.agc,voiceAGCChoice,NULL);
            return [NSString stringWithFormat:@"バイパス %@   /   AGC %@",bp,agc];
        }
        return remote ? @"RemoteIO · iOS処理の切替対象外" : @"対応するマイク入力を待機中";
    }
}
#import "Session.h"
static _Atomic unsigned voiceUnitMode, voiceRequestedAU, voiceActiveAU;
static unsigned voiceKind(OSType sub) {
    return sub==kAudioUnitSubType_RemoteIO ? 1 : sub==kAudioUnitSubType_VoiceProcessingIO ? 2 : 0;
}
static AudioComponent voiceComponent(AudioComponent original) {
    AudioComponentDescription d={0};
    if (!original || AudioComponentGetDescription(original,&d) ||
        d.componentType!=kAudioUnitType_Output || d.componentManufacturer!=kAudioUnitManufacturer_Apple)
        return original;
    unsigned kind=voiceKind(d.componentSubType);
    if (!kind) return original;
    atomic_store(&voiceRequestedAU,kind);
    unsigned mode=atomic_load(&voiceUnitMode);
    if (!mode || mode>2 || mode==kind) return original;
    d.componentSubType=mode==1 ? kAudioUnitSubType_RemoteIO : kAudioUnitSubType_VoiceProcessingIO;
    d.componentFlags=d.componentFlagsMask=0;
    return AudioComponentFindNext(NULL,&d) ?: original;
}
static OSStatus voiceNew(AudioComponent original, AudioComponentInstance *out) {
    AudioComponent selected=voiceComponent(original);
    OSStatus err=AudioComponentInstanceNew(selected,out);
    return err && selected!=original ? AudioComponentInstanceNew(original,out) : err;
}
static void voiceInstantiate(AudioComponent original, AudioComponentInstantiationOptions options,
                             void (^done)(AudioComponentInstance,OSStatus)) {
    AudioComponent selected=voiceComponent(original);
    if (selected==original) return AudioComponentInstantiate(original,options,done);
    AudioComponentInstantiate(selected,options,^(AudioComponentInstance instance, OSStatus err) {
        if (err && !instance) AudioComponentInstantiate(original,options,done);
        else done(instance,err);
    });
}
#import "Panel.h"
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
        if (v->input.channels) {
            AudioComponentDescription desc={0};
            AudioComponentGetDescription(AudioComponentInstanceGetComponent(unit),&desc);
            @synchronized(voicePropertyLock) {
                v->processing.supported=desc.componentSubType==kAudioUnitSubType_VoiceProcessingIO;
                v->processing.active=true;
                voiceApplyProcessing(v);
            }
            voiceReset(&v->chain,voiceSnapshot());
            voiceRoute();
        } else voiceDisposeChain(&v->chain);
        atomic_store(&v->running, true);
    }
    OSStatus result = AudioOutputUnitStart(unit);
    if (!result && v && v->input.channels) {
        AudioComponentDescription active={0};
        if (!AudioComponentGetDescription(AudioComponentInstanceGetComponent(unit),&active))
            atomic_store(&voiceActiveAU,voiceKind(active.componentSubType));
    }
    if (result && v) {
        @synchronized(voicePropertyLock) { v->processing.active=false; }
        atomic_store(&v->running,false);
    }
    return result;
}

static OSStatus voiceStop(AudioUnit unit) {
    OSStatus result = AudioOutputUnitStop(unit);
    VoiceUnit *v = voiceFind(unit);
    if (!result && v) {
        @synchronized(voicePropertyLock) { v->processing.active=false; }
        atomic_store(&v->running,false);
    }
    return result;
}

static OSStatus voiceDispose(AudioComponentInstance unit) {
    VoiceUnit *v = voiceFind(unit);
    if (v) {
        @synchronized(voicePropertyLock) { v->processing=(VoiceProcessing){0}; }
    }
    OSStatus result = AudioComponentInstanceDispose(unit);
    if (!result && v) {
        atomic_store(&v->running, false);
        voiceDisposeChain(&v->chain);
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
    if (v && atomic_load(&v->running) && voiceValid(v->input,a,n)) {
        voiceInput(&v->chain,v->input,a,n,atomic_load(&voiceHeadphones));
        atomic_store_explicit(&voiceFault,v->chain.failed,memory_order_relaxed);
        atomic_fetch_add_explicit(&voicePackets,1,memory_order_relaxed);
    }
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
    voicePrefs=prefs;
    atomic_store(&voiceUnitMode,(unsigned)[prefs integerForKey:@"VoiceUnitMode"]);
    voiceSetInputDB(voiceLevel(@"VoiceInputDB",0));
    voicePropertyLock=[NSObject new];
    voicePreferences((unsigned)[prefs integerForKey:@"VoiceBypassMode"],
                     (unsigned)[prefs integerForKey:@"VoiceAGCMode"]);
    voicePublish(voiceReadOptions());
    lcInstallSession(prefs);
    voiceObserveWindows();
    [NSNotificationCenter.defaultCenter addObserverForName:AVAudioSessionRouteChangeNotification
        object:nil queue:nil usingBlock:^(NSNotification *note){ voiceRoute(); }];
    // Install even when monitoring starts off, so it can be enabled mid-call.
    litehook_rebind_symbol(NULL, AudioComponentInstanceNew, voiceNew, voiceGuestImage);
    litehook_rebind_symbol(NULL, AudioComponentInstantiate, voiceInstantiate, voiceGuestImage);
    litehook_rebind_symbol(NULL, AudioUnitSetProperty, voiceProperty, voiceGuestImage);
    litehook_rebind_symbol(NULL, AudioOutputUnitStart, voiceStart, voiceGuestImage);
    litehook_rebind_symbol(NULL, AudioOutputUnitStop, voiceStop, voiceGuestImage);
    litehook_rebind_symbol(NULL, AudioComponentInstanceDispose, voiceDispose, voiceGuestImage);
    litehook_rebind_symbol(NULL, AudioUnitRender, voiceCapture, voiceGuestImage);
}

#import "Lab.h"

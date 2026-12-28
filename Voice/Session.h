#pragma once
#ifndef LC_SESSION_TEST
#import <AVFoundation/AVFoundation.h>
#endif

// Only the guest process installs these methods. Preserve the most recent
// requested duplex configuration separately from the effective session.
typedef NS_ENUM(NSInteger, LCVoiceMode) {
    LCVoiceFollow, LCVoiceDefault, LCVoiceChat, LCVideoChat, LCMeasurement, LCVideoRecording, LCGameChat
};
typedef AVAudioSessionCategoryOptions LCOptions;
typedef AVAudioSessionRouteSharingPolicy LCPolicy;
static NSObject *lcSessionLock;
static LCVoiceMode lcSelection, lcMatch;
static AVAudioSessionMode lcModeName(LCVoiceMode mode) {
    switch (mode) {
        case LCVoiceDefault: return AVAudioSessionModeDefault;
        case LCVoiceChat: return AVAudioSessionModeVoiceChat;
        case LCVideoChat: return AVAudioSessionModeVideoChat;
        case LCMeasurement: return AVAudioSessionModeMeasurement;
        case LCVideoRecording: return AVAudioSessionModeVideoRecording;
        // GameKit may request this mode. Apple reserves setting it for GameKit.
        case LCGameChat: return AVAudioSessionModeGameChat;
        default: return nil;
    }
}
static BOOL lcRequestHQ, lcSessionChanged;
static AVAudioSessionMode lcGuestMode;
static LCOptions lcGuestOptions;
static NSInteger lcSessionError;
static _Thread_local BOOL lcInsideSession;

static BOOL lcCanRequestHQ(void) {
    if (@available(iOS 26.0,*)) return YES;
    return NO;
}

static void lcSelectMode(NSInteger selection, NSInteger match, BOOL requestHQ) {
    @synchronized(lcSessionLock) {
        lcSelection=(selection>=0 && selection<=LCVideoRecording) ? selection : LCVoiceFollow;
        lcMatch=(match>=0 && match<=LCGameChat) ? match : LCVoiceFollow;
        lcRequestHQ=lcSelection==LCVoiceDefault && requestHQ && lcCanRequestHQ();
    }
}

static LCOptions lcSessionOptions(LCOptions options, AVAudioSessionMode original,
                                  LCVoiceMode choice, BOOL highQuality) {
    if (choice==LCVoiceFollow) return options;
    // Preserve Bluetooth input eligibility that voiceChat normally implies.
    if ([original isEqual:AVAudioSessionModeVoiceChat] || [original isEqual:AVAudioSessionModeVideoChat])
        options |= AVAudioSessionCategoryOptionAllowBluetoothHFP;
    if (@available(iOS 26.0,*)) {
        options &= ~AVAudioSessionCategoryOptionBluetoothHighQualityRecording;
        if (choice==LCVoiceDefault && highQuality)
            options |= AVAudioSessionCategoryOptionBluetoothHighQualityRecording |
                       AVAudioSessionCategoryOptionAllowBluetoothHFP;
    }
    return options;
}

typedef BOOL (^LCOriginalSessionCall)(NSError **);

// Never hold the registry lock across AVFoundation calls or route changes.
// The thread guard also covers Apple's forwarding between overloads.
static BOOL lcConfigure(AVAudioSession *session, AVAudioSessionCategory category,
                        AVAudioSessionMode mode, LCPolicy policy, LCOptions options,
                        LCOriginalSessionCall original, NSError **error) {
    if (lcInsideSession) return original ? original(error) : NO;
    lcInsideSession=YES;
    @try {
        BOOL duplex=[category isEqual:AVAudioSessionCategoryPlayAndRecord];
        LCVoiceMode choice;
        BOOL hq, changed;
        @synchronized(lcSessionLock) {
            choice=(!lcMatch || [mode isEqual:lcModeName(lcMatch)]) ? lcSelection : LCVoiceFollow;
            hq=lcRequestHQ;
            changed=lcSessionChanged;
        }
        if (!duplex || (choice==LCVoiceFollow && (original || !changed))) {
            BOOL ok=original ? original(error) : YES;
            if (ok && original) {
                @synchronized(lcSessionLock) {
                    lcGuestMode=duplex ? mode : nil;
                    lcGuestOptions=options;
                    lcSessionChanged=NO;
                    lcSessionError=0;
                }
            }
            return ok;
        }
        AVAudioSessionMode requested=lcModeName(choice) ?: mode;
        LCOptions desired=lcSessionOptions(options,mode,choice,hq);
        NSError *failure=nil;
        BOOL ok=[session setCategory:category mode:requested routeSharingPolicy:policy
                             options:desired error:&failure];
        // If the system rejects the override, give the guest its original call.
        BOOL fallback=!ok && original && original(error);
        @synchronized(lcSessionLock) {
            lcSessionError=ok ? 0 : (failure.code ?: -1);
            if (ok || fallback) {
                lcGuestMode=mode;
                lcGuestOptions=options;
                lcSessionChanged=ok && choice!=LCVoiceFollow;
            }
        }
        if (!ok && !original && error) *error=failure;
        return ok || fallback;
    } @finally {
        lcInsideSession=NO;
    }
}

static void lcApplySession(void) {
    AVAudioSession *s=AVAudioSession.sharedInstance;
    if (![s.category isEqual:AVAudioSessionCategoryPlayAndRecord]) return;
    AVAudioSessionMode mode;
    LCOptions options;
    @synchronized(lcSessionLock) {
        mode=lcSessionChanged ? lcGuestMode : nil;
        options=lcGuestOptions;
    }
    if (!mode) { mode=s.mode; options=s.categoryOptions; }
    lcConfigure(s,s.category,mode,s.routeSharingPolicy,options,nil,NULL);
}

// Called only after a new Bluetooth input is selected. Reapply the saved
// guest request after a rejection, never setPreferredInput or force an output.
static void lcRetryHQ(void) {
    @synchronized(lcSessionLock) {
        if (!lcRequestHQ || (!lcSessionError && !lcSessionChanged)) return;
    }
    lcApplySession();
}

@implementation AVAudioSession (LCAudioRouterSession)
- (BOOL)lcar_setCategory:(AVAudioSessionCategory)c error:(NSError **)error {
    return lcConfigure(self,c,AVAudioSessionModeDefault,AVAudioSessionRouteSharingPolicyDefault,0,
        ^BOOL(NSError **e){ return [self lcar_setCategory:c error:e]; },error);
}
- (BOOL)lcar_setCategory:(AVAudioSessionCategory)c withOptions:(LCOptions)o error:(NSError **)error {
    return lcConfigure(self,c,AVAudioSessionModeDefault,AVAudioSessionRouteSharingPolicyDefault,o,
        ^BOOL(NSError **e){ return [self lcar_setCategory:c withOptions:o error:e]; },error);
}
- (BOOL)lcar_setCategory:(AVAudioSessionCategory)c mode:(AVAudioSessionMode)m
                 options:(LCOptions)o error:(NSError **)error {
    return lcConfigure(self,c,m,AVAudioSessionRouteSharingPolicyDefault,o,
        ^BOOL(NSError **e){ return [self lcar_setCategory:c mode:m options:o error:e]; },error);
}
- (BOOL)lcar_setCategory:(AVAudioSessionCategory)c mode:(AVAudioSessionMode)m
      routeSharingPolicy:(LCPolicy)p options:(LCOptions)o error:(NSError **)error {
    return lcConfigure(self,c,m,p,o,
        ^BOOL(NSError **e){ return [self lcar_setCategory:c mode:m routeSharingPolicy:p options:o error:e]; },error);
}
- (BOOL)lcar_setMode:(AVAudioSessionMode)m error:(NSError **)error {
    if (lcInsideSession) return [self lcar_setMode:m error:error];
    LCOptions options=self.categoryOptions;
    @synchronized(lcSessionLock) {
        if (lcSessionChanged) options=lcGuestOptions;
    }
    // A mode-only call after our override must not carry the injected HQ flag
    // into an unmatched mode. Restore the original category options with it.
    BOOL releaseOverride;
    @synchronized(lcSessionLock) {
        releaseOverride=lcSessionChanged && lcMatch && ![m isEqual:lcModeName(lcMatch)];
    }
    if (releaseOverride && [self.category isEqual:AVAudioSessionCategoryPlayAndRecord])
        return [self setCategory:self.category mode:m routeSharingPolicy:self.routeSharingPolicy
                         options:options error:error];
    return lcConfigure(self,self.category,m,self.routeSharingPolicy,options,
        ^BOOL(NSError **e){ return [self lcar_setMode:m error:e]; },error);
}
@end

// Run even when launching straight into a guest. Keep explicit custom modes
// and any subsequent opt-out, including changes made from the guest panel.
static void lcDefaultHQ(NSUserDefaults *prefs) {
    if (!prefs || !lcCanRequestHQ() || [prefs boolForKey:@"VoiceHQDefaultsV1"]) return;
    NSInteger mode=[prefs integerForKey:@"VoiceSessionMode"];
    if (mode==LCVoiceFollow || mode==LCVoiceDefault) {
        [prefs setInteger:LCVoiceDefault forKey:@"VoiceSessionMode"];
        [prefs setBool:YES forKey:@"VoiceBluetoothHQ"];
    }
    [prefs setBool:YES forKey:@"VoiceHQDefaultsV1"];
}

static void lcInstallSession(NSUserDefaults *prefs) {
    lcDefaultHQ(prefs);
    lcSessionLock=[NSObject new];
    lcSelectMode([prefs integerForKey:@"VoiceSessionMode"],[prefs integerForKey:@"VoiceSessionMatch"],
                 [prefs boolForKey:@"VoiceBluetoothHQ"]);
    Class cls=AVAudioSession.class;
    swizzle(cls,@selector(setCategory:error:),@selector(lcar_setCategory:error:));
    swizzle(cls,@selector(setCategory:withOptions:error:),@selector(lcar_setCategory:withOptions:error:));
    swizzle(cls,@selector(setCategory:mode:options:error:),@selector(lcar_setCategory:mode:options:error:));
    swizzle(cls,@selector(setCategory:mode:routeSharingPolicy:options:error:),
                @selector(lcar_setCategory:mode:routeSharingPolicy:options:error:));
    swizzle(cls,@selector(setMode:error:),@selector(lcar_setMode:error:));
}

#ifndef LC_SESSION_TEST
static NSString *lcSessionDetails(void) {
    AVAudioSession *s=AVAudioSession.sharedInstance;
    AVAudioSessionRouteDescription *route=s.currentRoute;
    AVAudioSessionPortDescription *mic=route.inputs.firstObject;
    NSString *quality=@"iOS 26 以降";
    if (@available(iOS 26.0,*)) {
        AVAudioSessionCapability *cap=mic.bluetoothMicrophoneExtension.highQualityRecording;
        if (cap) quality=cap.isEnabled ? @"対応・有効" : cap.isSupported ? @"対応・無効" : @"非対応";
        else quality=mic ? @"現在の入力では確認不可" : @"入力待ち";
    }
    NSInteger error;
    BOOL requested, changed;
    AVAudioSessionMode guest, target;
    @synchronized(lcSessionLock) { error=lcSessionError; requested=lcRequestHQ; changed=lcSessionChanged;
        guest=lcGuestMode; target=lcModeName(lcSelection); }
    NSString *mode=[s.mode stringByReplacingOccurrencesOfString:@"AVAudioSessionMode" withString:@""];
    NSString *category=[s.category stringByReplacingOccurrencesOfString:@"AVAudioSessionCategory" withString:@""];
    NSString *status=error ? [NSString stringWithFormat:@"設定拒否 (%ld)",(long)error] :
        [s.category isEqual:AVAudioSessionCategoryPlayAndRecord] ?
        (requested ? @"高音質を要求" : @"") : @"通話開始待ち";
    if (!error && changed && target && ![target isEqual:s.mode]) status=@"指定モード未反映";
    else if (!error && !changed && target && [s.category isEqual:AVAudioSessionCategoryPlayAndRecord])
        status=@"差し替え対象の指定待ち";
    NSString *source=[guest stringByReplacingOccurrencesOfString:@"AVAudioSessionMode" withString:@""];
    return [NSString stringWithFormat:
        @"入力  %@\n出力  %@\nアプリ指定  %@\n実モード  %@ · %@\n高音質  %@\n%@ Hz  ·  I/O %.1f ms\n入力遅延 %.1f ms  /  出力 %.1f ms\n%@",
        mic.portName ?: @"—",route.outputs.firstObject.portName ?: @"—",source ?: @"—",mode,category,quality,
        s.sampleRate>0 ? [NSString stringWithFormat:@"%.0f",s.sampleRate] : @"—",
        s.IOBufferDuration*1000,s.inputLatency*1000,s.outputLatency*1000,status];
}

#endif

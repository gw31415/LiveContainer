// macOS host test. Exercise the actual selector exchanges against a local
// session double, without touching hardware or changing the Mac audio route.
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#include <assert.h>
#define LC_SESSION_TEST 1
typedef NSString *AVAudioSessionMode;
typedef NSString *AVAudioSessionCategory;
typedef NSUInteger AVAudioSessionCategoryOptions;
typedef NSUInteger AVAudioSessionRouteSharingPolicy;
enum { AVAudioSessionRouteSharingPolicyDefault=0,
       AVAudioSessionCategoryOptionAllowBluetoothHFP=4,
       AVAudioSessionCategoryOptionBluetoothHighQualityRecording=1<<19 };
#define AVAudioSessionModeDefault @"Default"
#define AVAudioSessionModeVoiceChat @"VoiceChat"
#define AVAudioSessionModeVideoChat @"VideoChat"
#define AVAudioSessionModeVideoRecording @"VideoRecording"
#define AVAudioSessionModeMeasurement @"Measurement"
#define AVAudioSessionModeGameChat @"GameChat"
#define AVAudioSessionCategoryPlayAndRecord @"PlayAndRecord"
#define AVAudioSession LCTestSession
static void swizzle(Class cls,SEL a,SEL b) {
    method_exchangeImplementations(class_getInstanceMethod(cls,a),class_getInstanceMethod(cls,b));
}
@interface LCTestSession : NSObject
@property(nonatomic,copy,readonly) NSString *mode,*category;
@property(nonatomic,readonly) NSUInteger routeSharingPolicy,categoryOptions;
@property(nonatomic) BOOL rejectHQ;
@end
@implementation LCTestSession
+ (instancetype)sharedInstance {
    static LCTestSession *s;
    if (!s) s=[LCTestSession new];
    return s;
}
- (BOOL)setCategory:(NSString *)c mode:(NSString *)m routeSharingPolicy:(NSUInteger)p
            options:(NSUInteger)o error:(NSError **)e {
    if (_rejectHQ && (o & AVAudioSessionCategoryOptionBluetoothHighQualityRecording)) {
        if (e) *e=[NSError errorWithDomain:@"test" code:17 userInfo:nil];
        return NO;
    }
    _category=c; _mode=m; _routeSharingPolicy=p; _categoryOptions=o;
    return YES;
}
- (BOOL)setCategory:(NSString *)c mode:(NSString *)m options:(NSUInteger)o error:(NSError **)e {
    return [self setCategory:c mode:m routeSharingPolicy:0 options:o error:e];
}
- (BOOL)setCategory:(NSString *)c withOptions:(NSUInteger)o error:(NSError **)e {
    return [self setCategory:c mode:@"Default" options:o error:e];
}
- (BOOL)setCategory:(NSString *)c error:(NSError **)e {
    return [self setCategory:c withOptions:0 error:e];
}
- (BOOL)setMode:(NSString *)m error:(NSError **)e {
    return [self setCategory:_category mode:m options:_categoryOptions error:e];
}
@end
#import "Session.h"

int main(void) { @autoreleasepool {
    NSString *suite=NSUUID.UUID.UUIDString;
    NSUserDefaults *prefs=[[NSUserDefaults alloc] initWithSuiteName:suite];
    lcDefaultHQ(prefs);
    assert([prefs integerForKey:@"VoiceSessionMode"]==1 && [prefs boolForKey:@"VoiceBluetoothHQ"]);
    [prefs setBool:NO forKey:@"VoiceBluetoothHQ"];
    lcDefaultHQ(prefs);
    assert(![prefs boolForKey:@"VoiceBluetoothHQ"]);
    [prefs removePersistentDomainForName:suite];
    [prefs setInteger:LCMeasurement forKey:@"VoiceSessionMode"];
    lcDefaultHQ(prefs);
    assert([prefs integerForKey:@"VoiceSessionMode"]==LCMeasurement && ![prefs boolForKey:@"VoiceBluetoothHQ"]);
    [prefs removePersistentDomainForName:suite];
    lcInstallSession(nil);
    LCTestSession *s=LCTestSession.sharedInstance;
    NSString *duplex=AVAudioSessionCategoryPlayAndRecord;
    NSUInteger hq=AVAudioSessionCategoryOptionBluetoothHighQualityRecording;
    assert([s setCategory:duplex mode:@"VoiceChat" options:1 error:nil]);
    assert([s.mode isEqual:@"VoiceChat"] && s.categoryOptions==1);
    lcSelectMode(LCVoiceDefault,LCVoiceChat,YES);
    lcApplySession();
    assert([s.mode isEqual:@"Default"] && s.categoryOptions==(hq|5));
    assert([s setMode:@"VideoChat" error:nil]);
    assert([s.mode isEqual:@"VideoChat"] && s.categoryOptions==1);
    assert([s setMode:@"VoiceChat" error:nil] && [s.mode isEqual:@"Default"]);
    lcSelectMode(LCMeasurement,LCVoiceChat,YES);
    lcApplySession();
    assert([s.mode isEqual:@"Measurement"] && s.categoryOptions==5);
    lcSelectMode(LCVoiceFollow,0,NO);
    lcApplySession();
    assert([s.mode isEqual:@"VoiceChat"] && s.categoryOptions==1);
    for (NSInteger target=1;target<=5;target++) {
        lcSelectMode(target,0,NO);
        assert([s setCategory:duplex withOptions:8 error:nil]);
        assert([s.mode isEqual:lcModeName(target)] && s.categoryOptions==8);
        assert([s setCategory:@"Playback" error:nil] && [s.mode isEqual:@"Default"]);
    }
    lcSelectMode(LCVoiceDefault,0,YES);
    s.rejectHQ=YES;
    assert([s setCategory:duplex mode:@"VoiceChat" routeSharingPolicy:0 options:1 error:nil]);
    assert(lcSessionError==17 && [s.mode isEqual:@"VoiceChat"] && s.categoryOptions==1);
    s.rejectHQ=NO;
    lcRetryHQ();
    assert(!lcSessionError && [s.mode isEqual:@"Default"] && (s.categoryOptions & hq));
    lcSelectMode(LCVoiceDefault,0,NO);
    lcApplySession();
    lcRetryHQ();
    assert(!(s.categoryOptions & hq));
    puts("HQ reconnect and user opt-out OK");
    puts("Session selectors, matching, HQ fallback, passthrough and restore OK");
    return 0;
} }

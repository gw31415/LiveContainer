// Standalone host only. Each take retains two taps from the same render calls.
enum { LabLimit=48000*12, LabSlice=8192 };
typedef struct {
    AudioUnit unit;
    VoiceChain chain;
    _Atomic unsigned frames;
    _Atomic OSStatus error;
    float scratch[LabSlice], samples[2][LabLimit];
} LCLabTake;

static OSStatus labInput(void *ctx, AudioUnitRenderActionFlags *flags,const AudioTimeStamp *t,
                         UInt32 bus,UInt32 n,AudioBufferList *unused) {
    LCLabTake *take=ctx;
    unsigned offset=atomic_load(&take->frames);
    if (offset>=LabLimit || !n) return noErr;
    if (n>LabSlice || n>VoiceCapacity) {
        atomic_store(&take->error,kAudioUnitErr_TooManyFramesToProcess);
        return noErr;
    }
    AudioBufferList a={1,{{1,n*sizeof(float),take->scratch}}};
    OSStatus status=AudioUnitRender(take->unit,flags,t,1,n,&a);
    if (status || a.mBuffers[0].mDataByteSize<n*sizeof(float)) {
        atomic_store(&take->error,status ?: kAudio_ParamError);
        return noErr;
    }
    n=MIN(n,LabLimit-offset);
    memcpy(take->samples[0]+offset,take->scratch,n*sizeof(float));
    voiceInput(&take->chain,(VoiceFormat){1,4,false},&a,n,false);
    if (take->chain.failed) atomic_store(&take->error,kAudioUnitErr_FailedInitialization);
    memcpy(take->samples[1]+offset,take->scratch,n*sizeof(float));
    atomic_store(&take->frames,offset+n);
    return noErr;
}
static OSStatus labSilence(void *ctx, AudioUnitRenderActionFlags *flags,const AudioTimeStamp *t,
                           UInt32 bus,UInt32 n,AudioBufferList *a) {
    for (unsigned i=0;i<a->mNumberBuffers;i++)
        memset(a->mBuffers[i].mData,0,a->mBuffers[i].mDataByteSize);
    *flags|=kAudioUnitRenderAction_OutputIsSilence;
    return noErr;
}
static OSStatus labConfigure(LCLabTake *take, BOOL vpio, unsigned agc) {
    AudioComponentDescription d={kAudioUnitType_Output,vpio ? kAudioUnitSubType_VoiceProcessingIO :
        kAudioUnitSubType_RemoteIO,kAudioUnitManufacturer_Apple,0,0};
    AudioComponent component=AudioComponentFindNext(NULL,&d);
    if (!component) return kAudio_ParamError;
    OSStatus e=AudioComponentInstanceNew(component,&take->unit);
    if (e) return e;
    AudioUnit u=take->unit;
    UInt32 on=1;
    AudioStreamBasicDescription f={48000,kAudioFormatLinearPCM,kAudioFormatFlagsNativeFloatPacked,4,1,4,1,32,0};
    AURenderCallbackStruct input={labInput,take},silence={labSilence,take};
#define LAB_SET(id,scope,bus,value) do { e=AudioUnitSetProperty(u,id,scope,bus,&value,sizeof(value)); if(e)return e; } while(0)
    LAB_SET(kAudioOutputUnitProperty_EnableIO,kAudioUnitScope_Input,1,on);
    LAB_SET(kAudioUnitProperty_StreamFormat,kAudioUnitScope_Output,1,f);
    LAB_SET(kAudioUnitProperty_StreamFormat,kAudioUnitScope_Input,0,f);
    LAB_SET(kAudioUnitProperty_SetRenderCallback,kAudioUnitScope_Input,0,silence);
    LAB_SET(kAudioOutputUnitProperty_SetInputCallback,kAudioUnitScope_Global,0,input);
#undef LAB_SET
    if ((e=AudioUnitInitialize(u))) return e;
    if (vpio) {
        VoiceProcessing p={0};
        if ((e=voiceOverride(u,kAUVoiceIOProperty_BypassVoiceProcessing,&p.bypass,1))) return e;
        if ((e=voiceOverride(u,kAUVoiceIOProperty_VoiceProcessingEnableAGC,&p.agc,agc))) return e;
    }
    return AudioOutputUnitStart(u);
}
// PCM16 mono WAV, little endian on iOS. No automatic normalization.
static NSData *labWAV(const float *samples,unsigned count,NSString **report) {
    uint32_t header[]={0x46464952,36+2*count,0x45564157,0x20746d66,16,65537,48000,
                       96000,0x00100002,0x61746164,2*count};
    NSMutableData *data=[NSMutableData dataWithLength:sizeof(header)+count*2];
    memcpy(data.mutableBytes,header,sizeof(header));
    int16_t *pcm=(int16_t *)((char *)data.mutableBytes+sizeof(header));
    float peak=0;
    double power=0,quiet=0;
    for (unsigned i=0;i<count;i++) {
        float x=voiceClip(samples[i]);
        pcm[i]=lrintf(x*32767);
        peak=fmaxf(peak,fabsf(x));
        power+=x*x;
        if (i>=48000 && i<144000) quiet+=x*x;
    }
    NSString *floor=count>=144000 ? [NSString stringWithFormat:@"%.1f",voiceDB(sqrt(quiet/96000))] : @"—";
    *report=[NSString stringWithFormat:@"背景 %@  ·  RMS %.1f  ·  Peak %.1f",floor,voiceDB(sqrt(power/count)),voiceDB(peak)];
    return data;
}

@interface LCVoiceLabController : UIViewController {
    LCLabTake *_take;
    UISegmentedControl *_source;
    UIButton *_record, *_play[4], *_share[4];
    UILabel *_status, *_stats[4], *_route[2];
    AVAudioPlayer *_player;
    NSData *_clips[4];
    NSTimer *_timer;
    NSDate *_start;
    NSURL *_folder;
    AVAudioSessionCategory _oldCategory;
    AVAudioSessionMode _oldMode;
    LCOptions _oldOptions;
    LCPolicy _oldPolicy;
    double _oldRate;
    BOOL _pending;
}
@end

@implementation LCVoiceLabController
+ (UIViewController *)controller { return [self new]; }
- (UILabel *)line:(NSString *)text {
    UILabel *label=[UILabel new];
    label.font=[UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    label.numberOfLines=0;
    label.text=text;
    return label;
}
- (UIButton *)button:(NSString *)text action:(SEL)action {
    UIButton *button=[UIButton buttonWithType:UIButtonTypeSystem];
    [button setTitle:text forState:UIControlStateNormal];
    [button addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
    [button.heightAnchor constraintGreaterThanOrEqualToConstant:44].active=YES;
    return button;
}
- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor=UIColor.systemBackgroundColor;
    UIScrollView *scroll=[UIScrollView new];
    UIStackView *stack=[UIStackView new];
    scroll.translatesAutoresizingMaskIntoConstraints=stack.translatesAutoresizingMaskIntoConstraints=NO;
    [self.view addSubview:scroll];
    [scroll addSubview:stack];
    UILayoutGuide *safe=self.view.safeAreaLayoutGuide,*area=scroll.contentLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [scroll.topAnchor constraintEqualToAnchor:safe.topAnchor],
        [scroll.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor],
        [scroll.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor],
        [scroll.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor],
        [stack.topAnchor constraintEqualToAnchor:area.topAnchor constant:16],
        [stack.bottomAnchor constraintEqualToAnchor:area.bottomAnchor constant:-24],
        [stack.leadingAnchor constraintEqualToAnchor:area.leadingAnchor constant:20],
        [stack.trailingAnchor constraintEqualToAnchor:area.trailingAnchor constant:-20],
        [stack.widthAnchor constraintEqualToAnchor:scroll.widthAnchor constant:-40]]];
    stack.axis=UILayoutConstraintAxisVertical;
    stack.spacing=10;
    UILabel *title=[self line:@"録音比較"];
    title.font=[UIFont preferredFontForTextStyle:UIFontTextStyleTitle2];
    [stack addArrangedSubview:[[UIStackView alloc] initWithArrangedSubviews:@[title,[self button:@"閉じる" action:@selector(closeLab)]]]];
    [stack addArrangedSubview:[self line:@"最初の3秒は静かにし、その後同じ言葉を話してください。背景は1〜3秒のRMS、全数値はdBFSです。最大12秒。閉じると録音は消えます。"]];
    _source=[[UISegmentedControl alloc] initWithItems:@[@"RemoteIO",@"VoiceProcessingIO"]];
    _source.selectedSegmentIndex=0;
    [stack addArrangedSubview:_source];
    _record=[self button:@"録音開始" action:@selector(toggle)];
    _record.configuration=UIButtonConfiguration.filledButtonConfiguration;
    [_record setTitle:@"録音開始" forState:UIControlStateNormal];
    [stack addArrangedSubview:_record];
    _status=[self line:@"入力はAU直後。処理後は入力ゲイン・軽減・ゲート・Koeの設定を反映。VPIOのバイパスは常にOFF。"];
    [stack addArrangedSubview:_status];
    for (int i=0;i<4;i++) {
        if (!(i%2)) {
            UILabel *heading=[self line:i ? @"VoiceProcessingIO" : @"RemoteIO"];
            heading.font=[UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
            [stack addArrangedSubview:heading];
            _route[i/2]=[self line:@"未録音"];
            [stack addArrangedSubview:_route[i/2]];
        }
        _play[i]=[self button:i%2 ? @"▶ 処理後" : @"▶ 入力" action:@selector(play:)];
        _share[i]=[self button:@"WAV を共有" action:@selector(share:)];
        _play[i].tag=_share[i].tag=i;
        _play[i].enabled=_share[i].enabled=NO;
        [stack addArrangedSubview:[[UIStackView alloc] initWithArrangedSubviews:@[_play[i],_share[i]]]];
        _stats[i]=[self line:@"—"];
        [stack addArrangedSubview:_stats[i]];
    }
    _folder=[[NSURL fileURLWithPath:NSTemporaryDirectory()] URLByAppendingPathComponent:NSUUID.UUID.UUIDString];
    for (NSString *name in @[UIApplicationDidEnterBackgroundNotification,AVAudioSessionInterruptionNotification])
        [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(interrupt:) name:name object:nil];
}
- (void)restoreSession {
    if (!_oldCategory) return;
    AVAudioSession *s=AVAudioSession.sharedInstance;
    [s setActive:NO withOptions:AVAudioSessionSetActiveOptionNotifyOthersOnDeactivation error:nil];
    [s setCategory:_oldCategory mode:_oldMode routeSharingPolicy:_oldPolicy options:_oldOptions error:nil];
    [s setPreferredSampleRate:_oldRate error:nil];
    _oldCategory=nil;
}
- (void)rememberSession {
    if (_oldCategory) return;
    AVAudioSession *s=AVAudioSession.sharedInstance;
    _oldCategory=s.category; _oldMode=s.mode; _oldOptions=s.categoryOptions;
    _oldPolicy=s.routeSharingPolicy; _oldRate=s.preferredSampleRate;
}
- (void)finish:(NSString *)reason {
    _pending=NO;
    [_timer invalidate]; _timer=nil;
    [_player stop]; _player=nil;
    if (_take) {
        if (_take->unit) {
            AudioOutputUnitStop(_take->unit);
            AudioUnitUninitialize(_take->unit);
            AudioComponentInstanceDispose(_take->unit);
        }
        unsigned n=atomic_load(&_take->frames);
        if (!reason && n) {
            int index=(int)_source.selectedSegmentIndex;
            _route[index].text=_status.text;
            for (int i=index*2;i<index*2+2;i++) {
                NSString *report=nil;
                _clips[i]=labWAV(_take->samples[i%2],n,&report);
                _stats[i].text=report;
            }
            _status.text=@"録音完了。もう一方の経路でも同じ位置で録音してください。";
        }
        voiceDisposeChain(&_take->chain);
        free(_take); _take=NULL;
    }
    [self restoreSession];
    if (reason) _status.text=reason;
    _record.enabled=_source.enabled=YES;
    [_record setTitle:@"録音開始" forState:UIControlStateNormal];
    for (int i=0;i<4;i++) _share[i].enabled=_play[i].enabled=_clips[i]!=nil;
}
- (void)refresh {
    if (!_take) return;
    unsigned n=atomic_load(&_take->frames);
    OSStatus e=atomic_load(&_take->error);
    if (e) {
        [self finish:[NSString stringWithFormat:@"入力またはDSPエラー (%d)",(int)e]];
        return;
    }
    if (-_start.timeIntervalSinceNow>18) { [self finish:@"入力タイムアウト"]; return; }
    AVAudioSession *s=AVAudioSession.sharedInstance;
    AVAudioSessionPortDescription *mic=s.currentRoute.inputs.firstObject;
    NSString *hq=@"確認不可";
    if (@available(iOS 26.0,*)) {
        AVAudioSessionCapability *cap=mic.bluetoothMicrophoneExtension.highQualityRecording;
        if (cap) hq=cap.isEnabled ? @"有効" : @"無効";
    }
    UInt32 agc=0,bus=0;
    NSString *autoGain=@"—";
    if (_source.selectedSegmentIndex && !voiceReadProperty(_take->unit,kAUVoiceIOProperty_VoiceProcessingEnableAGC,&agc,&bus))
        autoGain=agc ? @"ON" : @"OFF";
    _status.text=[NSString stringWithFormat:@"%@ · %@ · %.0f Hz\nHQ %@ · AGC %@ · %+.1f dB · %.1f 秒",
        mic.portName ?: @"入力待ち",[s.mode stringByReplacingOccurrencesOfString:@"AVAudioSessionMode" withString:@""],
        s.sampleRate,hq,autoGain,voiceDB(voiceInputGain),n/48000.];
    [_record setTitle:n<144000 ? @"静かにしてください · 停止" : @"話してください · 停止" forState:UIControlStateNormal];
    if (n==LabLimit) [self finish:nil];
}
- (void)begin {
    voicePrefs=NSUserDefaults.standardUserDefaults;
    [self rememberSession];
    AVAudioSession *s=AVAudioSession.sharedInstance;
    BOOL hq=[voicePrefs boolForKey:@"VoiceBluetoothHQ"];
    LCVoiceMode mode=hq ? LCVoiceDefault : (LCVoiceMode)[voicePrefs integerForKey:@"VoiceSessionMode"];
    if (!mode) mode=LCVoiceDefault;
    LCOptions options=lcSessionOptions(AVAudioSessionCategoryOptionAllowBluetoothHFP,AVAudioSessionModeDefault,mode,hq);
    NSError *error=nil;
    if (![s setCategory:AVAudioSessionCategoryPlayAndRecord mode:lcModeName(mode) ?: AVAudioSessionModeDefault
                 options:options error:&error]) { [self finish:error.localizedDescription]; return; }
    [s setPreferredSampleRate:48000 error:nil];
    if (![s setActive:YES error:&error]) { [self finish:error.localizedDescription]; return; }
    _take=calloc(1,sizeof(*_take));
    if (!_take) { [self finish:@"メモリ不足"]; return; }
    voiceSetInputDB(voiceLevel(@"VoiceInputDB",0));
    VoiceOptions o=voiceReadOptions();
    voicePublish(o);
    voiceReset(&_take->chain,o);
    _start=NSDate.date;
    OSStatus e=labConfigure(_take,_source.selectedSegmentIndex==1,(unsigned)[voicePrefs integerForKey:@"VoiceAGCMode"]);
    if (e) { [self finish:[NSString stringWithFormat:@"Audio Unit を開始できません (%d)",(int)e]]; return; }
    _record.enabled=YES;
    __weak LCVoiceLabController *weakSelf=self;
    _timer=[NSTimer scheduledTimerWithTimeInterval:0.1 repeats:YES block:^(NSTimer *timer){ [weakSelf refresh]; }];
    [self refresh];
}
- (void)toggle {
    if (_take) { [self refresh]; if (_take) [self finish:nil]; return; }
    [self finish:nil];
    _pending=YES;
    _source.enabled=_record.enabled=NO;
    for (int i=0;i<4;i++) _share[i].enabled=_play[i].enabled=NO;
    __weak LCVoiceLabController *weakSelf=self;
    [AVAudioApplication requestRecordPermissionWithCompletionHandler:^(BOOL ok) {
        dispatch_async(dispatch_get_main_queue(),^{
            LCVoiceLabController *controller=weakSelf;
            if (!controller || !controller->_pending || !controller.view.window) return;
            controller->_pending=NO;
            if (ok) [controller begin];
            else [controller finish:@"設定でマイクへのアクセスを許可してください"];
        });
    }];
}
- (void)play:(UIButton *)sender {
    [_player stop];
    [self rememberSession];
    AVAudioSession *s=AVAudioSession.sharedInstance;
    NSError *error=nil;
    if ([s setCategory:AVAudioSessionCategoryPlayback error:&error] && [s setActive:YES error:&error]) {
        _player=[[AVAudioPlayer alloc] initWithData:_clips[sender.tag] error:&error];
        if ([_player play]) return;
    }
    [self finish:error.localizedDescription ?: @"再生できません"];
}
- (void)share:(UIButton *)sender {
    [self finish:nil];
    NSString *name=[NSString stringWithFormat:@"%@-%@.wav",sender.tag<2 ? @"RemoteIO" : @"VPIO",sender.tag%2 ? @"processed" : @"input"];
    NSURL *url=[_folder URLByAppendingPathComponent:name];
    NSError *error=nil;
    if (![NSFileManager.defaultManager createDirectoryAtURL:_folder withIntermediateDirectories:YES attributes:nil error:&error] ||
        ![_clips[sender.tag] writeToURL:url options:NSDataWritingAtomic error:&error]) {
        _status.text=error.localizedDescription;
        return;
    }
    UIActivityViewController *sheet=[[UIActivityViewController alloc] initWithActivityItems:@[url] applicationActivities:nil];
    sheet.popoverPresentationController.sourceView=sender;
    sheet.popoverPresentationController.sourceRect=sender.bounds;
    sheet.completionWithItemsHandler=^(UIActivityType type,BOOL completed,NSArray *items,NSError *err){
        [NSFileManager.defaultManager removeItemAtURL:url error:nil];
    };
    [self presentViewController:sheet animated:YES completion:nil];
}
- (void)interrupt:(NSNotification *)note {
    dispatch_async(dispatch_get_main_queue(),^{ if (self->_take || self->_player || self->_pending) [self finish:@"中断しました"]; });
}
- (void)viewDidDisappear:(BOOL)animated {
    [super viewDidDisappear:animated];
    [self finish:nil];
}
- (void)closeLab {
    [self finish:nil];
    [self dismissViewControllerAnimated:YES completion:nil];
}
- (void)dealloc {
    if (_folder) [NSFileManager.defaultManager removeItemAtURL:_folder error:nil];
}
@end

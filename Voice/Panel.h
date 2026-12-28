#pragma once
#import "Dial.h"

// Host defaults are retained before LiveContainer switches to guest defaults.
static NSUserDefaults *voicePrefs;
static _Atomic unsigned voicePackets;
static _Atomic bool voiceFault;

static float voiceLevel(NSString *key, float fallback) {
    NSNumber *number=[voicePrefs objectForKey:key];
    return number ? number.floatValue : fallback;
}
static void voiceSetInputDB(float db) {
    atomic_store(&voiceInputGain,powf(10,fminf(12,fmaxf(-36,db))/20));
}
static float voiceDB(float v) { return 20*log10f(fmaxf(1e-6f,v)); }
static VoiceOptions voiceReadOptions(void) {
    return (VoiceOptions){
        .gate=[voicePrefs boolForKey:@"VoiceGate"],
        .reduce=[voicePrefs boolForKey:@"VoiceReduce"],
        .monitor=[voicePrefs boolForKey:@"VoiceMonitor"],
        .pitch=[voicePrefs boolForKey:@"VoicePitchOn"] ? voiceLevel(@"VoicePitch",0) : 0,
        .formant=[voicePrefs boolForKey:@"VoiceFormantOn"] ? voiceLevel(@"VoiceFormant",0) : 0,
        .programGain=powf(10,voiceLevel(@"VoiceProgramDB",0)/20),
        .monitorGain=powf(10,voiceLevel(@"VoiceMonitorDB",-12)/20)
    };
}

@interface LCVoicePanel : UIView {
    UIButton *_bubble;
    UIView *_card;
    UIScrollView *_scroll;
    UILabel *_status;
    UIScrollView *_diagnostics, *_sessionPage;
    UIButton *_destination, *_source;
    NSInteger _selectedMode, _matchMode;
    UISwitch *_quality;
    UILabel *_sessionDetails, *_unitInfo, *_gainInfo, *_hardwareInfo, *_power;
    UISlider *_hardware, *_input;
    UISegmentedControl *_tabs, *_bypass, *_agc;
    UIProgressView *_meters[3];
    UILabel *_readings[3], *_shortages, *_actual;
    unsigned _ticks, _baseCount, _baseFrames, _idleTicks;
    LCVoiceDial *_pitch, *_formant;
    UISwitch *_shift, *_shape, *_gate, *_reduce, *_loop;
    UISlider *_program, *_monitor;
    UILabel *_pitchText, *_formantText, *_programText, *_monitorText;
    NSTimer *_timer;
    unsigned _last;
    CGPoint _anchor;
    BOOL _dirty;
}
@end

@implementation LCVoicePanel
- (UILabel *)label:(NSString *)text frame:(CGRect)frame size:(CGFloat)size {
    UILabel *label=[[UILabel alloc] initWithFrame:frame];
    label.text=text;
    label.font=[UIFont systemFontOfSize:size weight:UIFontWeightMedium];
    label.textColor=UIColor.whiteColor;
    label.adjustsFontSizeToFitWidth=YES;
    [_scroll addSubview:label];
    return label;
}
- (UISwitch *)toggle:(NSString *)key title:(NSString *)name x:(CGFloat)x y:(CGFloat)y {
    UISwitch *control=[[UISwitch alloc] initWithFrame:CGRectMake(x,y,51,31)];
    control.on=[voicePrefs boolForKey:key];
    control.accessibilityLabel=name;
    control.onTintColor=UIColor.systemTealColor;
    [control addTarget:self action:@selector(changed:) forControlEvents:UIControlEventValueChanged];
    [_scroll addSubview:control];
    return control;
}
- (LCVoiceDial *)dial:(NSString *)key title:(NSString *)name x:(CGFloat)x color:(UIColor *)color {
    LCVoiceDial *dial=[[LCVoiceDial alloc] initWithFrame:CGRectMake(x,38,114,86)];
    dial.tintColor=color;
    dial.accessibilityLabel=name;
    dial.value=voiceLevel(key,0);
    [dial addTarget:self action:@selector(changed:) forControlEvents:UIControlEventValueChanged];
    [_scroll addSubview:dial];
    return dial;
}
- (UISlider *)level:(NSString *)key title:(NSString *)name y:(CGFloat)y monitor:(BOOL)monitor {
    UISlider *slider=[[UISlider alloc] initWithFrame:CGRectMake(18,y,264,36)];
    slider.minimumValue=-60;
    slider.maximumValue=monitor ? 12 : 0;
    slider.value=voiceLevel(key,monitor ? -12 : 0);
    slider.continuous=YES;
    slider.accessibilityLabel=name;
    slider.tintColor=monitor ? UIColor.systemTealColor : UIColor.systemBlueColor;
    [slider addTarget:self action:@selector(changed:) forControlEvents:UIControlEventValueChanged];
    [_scroll addSubview:slider];
    return slider;
}
- (UILabel *)diagnosticLabel:(NSString *)text y:(CGFloat)y {
    UILabel *label=[self label:text frame:CGRectMake(16,y,268,22) size:14];
    [_diagnostics addSubview:label];
    return label;
}
- (UISegmentedControl *)choice:(NSString *)key title:(NSString *)title y:(CGFloat)y {
    [self diagnosticLabel:title y:y];
    UISegmentedControl *control=[[UISegmentedControl alloc] initWithItems:@[@"アプリ設定",@"OFF",@"ON"]];
    control.frame=CGRectMake(16,y+24,268,32);
    control.accessibilityLabel=title;
    NSInteger mode=[voicePrefs integerForKey:key];
    control.selectedSegmentIndex=(mode>=0 && mode<=2) ? mode : 0;
    [control addTarget:self action:@selector(processingChanged) forControlEvents:UIControlEventValueChanged];
    [_diagnostics addSubview:control];
    return control;
}
- (void)processingChanged {
    [voicePrefs setInteger:_bypass.selectedSegmentIndex forKey:@"VoiceBypassMode"];
    [voicePrefs setInteger:_agc.selectedSegmentIndex forKey:@"VoiceAGCMode"];
    voicePreferences((unsigned)_bypass.selectedSegmentIndex,(unsigned)_agc.selectedSegmentIndex);
    _actual.text=voiceProcessingStatus();
}
- (void)resetShortages {
    _baseCount=atomic_load(&voiceUnderruns);
    _baseFrames=atomic_load(&voiceMissingFrames);
    _shortages.text=@"不足 0 回  ·  0 ms";
}
- (void)selectPage {
    _scroll.hidden=_tabs.selectedSegmentIndex!=0;
    _diagnostics.hidden=_tabs.selectedSegmentIndex!=1;
    _sessionPage.hidden=_tabs.selectedSegmentIndex!=2;
    _ticks=0;
    for (int i=0;i<VoiceStageCount;i++) voiceTakePeak(i);
    [self updateMeters];
}
- (void)updateMeters {
    if (!_sessionPage.hidden && !(_ticks++%10)) {
        OSStatus error=atomic_load(&voiceRepairError);
        NSString *repair=error ? [NSString stringWithFormat:@"経路復帰エラー %d",(int)error] :
            [NSString stringWithFormat:@"経路自動復帰 %u 回",atomic_load(&voiceRepairs)];
        _sessionDetails.text=[NSString stringWithFormat:@"%@\n%@",lcSessionDetails(),repair];
        NSArray *names=@[@"—",@"RemoteIO",@"VPIO"];
        _unitInfo.text=[NSString stringWithFormat:@"AU 要求 %@  /  最終起動 %@",names[atomic_load(&voiceRequestedAU)],names[atomic_load(&voiceActiveAU)]];
    }
    if (_diagnostics.hidden) return;
    for (int i=0;i<VoiceStageCount;i++) {
        float peak=voiceTakePeak(i);
        float db=20*log10f(fmaxf(peak,1e-6f));
        _meters[i].progress=fmaxf(0,1+db/72);
        _readings[i].text=peak>0 ? [NSString stringWithFormat:@"%.1f",db] : @"−∞";
    }
    _power.text=_idleTicks>=5 ? @"RMS  入力待ち" : [NSString stringWithFormat:@"RMS 入力 %.1f  /  Koe後 %.1f dBFS",voiceDB(voiceMicRMS),voiceDB(voiceOutRMS)];
    _gainInfo.text=[NSString stringWithFormat:@"入力ゲイン  %+.1f dB",_input.value];
    AVAudioSession *session=AVAudioSession.sharedInstance;
    _hardware.enabled=session.inputGainSettable;
    if (!_hardware.tracking) _hardware.value=session.inputGain;
    _hardwareInfo.text=_hardware.enabled ? [NSString stringWithFormat:@"機器ゲイン  %.0f%%",100*session.inputGain] : @"機器ゲイン  変更非対応";
    unsigned count=atomic_load(&voiceUnderruns)-_baseCount;
    unsigned frames=atomic_load(&voiceMissingFrames)-_baseFrames;
    _shortages.text=[NSString stringWithFormat:@"不足 %u 回  ·  %.1f ms",count,frames/48.0];
    if (!(_ticks++%10)) _actual.text=voiceProcessingStatus();
}
- (void)refreshModeMenus {
    for (int index=0;index<2;index++) {
        BOOL source=index==0;
        UIButton *button=source ? _source : _destination;
        NSArray *names=source ?
            @[@"すべて",@"Default",@"VoiceChat",@"VideoChat",@"Measurement",@"VideoRecording",@"GameChat"] :
            @[@"アプリ設定",@"Default",@"VoiceChat",@"VideoChat",@"Measurement",@"VideoRecording"];
        NSInteger selected=source ? _matchMode : _selectedMode;
        NSMutableArray *items=[NSMutableArray array];
        __weak LCVoicePanel *weakSelf=self;
        for (NSInteger i=0;i<(NSInteger)names.count;i++) {
            UIAction *item=[UIAction actionWithTitle:names[i] image:nil identifier:nil handler:^(UIAction *action){
                LCVoicePanel *panel=weakSelf;
                if (!panel) return;
                if (source) panel->_matchMode=i;
                else panel->_selectedMode=i;
                [panel sessionChanged:nil];
            }];
            item.state=i==selected ? UIMenuElementStateOn : UIMenuElementStateOff;
            [items addObject:item];
        }
        [button setTitle:names[selected] forState:UIControlStateNormal];
        button.menu=[UIMenu menuWithTitle:@"" children:items];
        button.accessibilityValue=names[selected];
    }
}
- (UIButton *)modeMenu:(NSString *)name y:(CGFloat)y {
    UILabel *label=[self diagnosticLabel:name y:y+10];
    label.frame=CGRectMake(16,y+10,92,22);
    [_sessionPage addSubview:label];
    UIButton *button=[UIButton buttonWithType:UIButtonTypeSystem];
    button.frame=CGRectMake(107,y,177,44);
    button.showsMenuAsPrimaryAction=YES;
    button.accessibilityLabel=name;
    button.tintColor=UIColor.systemTealColor;
    button.contentHorizontalAlignment=UIControlContentHorizontalAlignmentRight;
    [button setImage:[UIImage systemImageNamed:@"chevron.up.chevron.down"] forState:UIControlStateNormal];
    button.semanticContentAttribute=UISemanticContentAttributeForceRightToLeft;
    [_sessionPage addSubview:button];
    return button;
}
- (void)sessionChanged:(UIControl *)sender {
    if (sender==_quality && _quality.on) _selectedMode=LCVoiceDefault;
    if (_selectedMode!=LCVoiceDefault) _quality.on=NO;
    [voicePrefs setInteger:_selectedMode forKey:@"VoiceSessionMode"];
    [voicePrefs setInteger:_matchMode forKey:@"VoiceSessionMatch"];
    [voicePrefs setBool:_quality.on forKey:@"VoiceBluetoothHQ"];
    lcSelectMode(_selectedMode,_matchMode,_quality.on);
    [self refreshModeMenus];
    lcApplySession();
    _sessionDetails.text=lcSessionDetails();
}
- (void)buildSessionPage {
    _sessionPage=[[UIScrollView alloc] initWithFrame:CGRectZero];
    _sessionPage.hidden=YES;
    _sessionPage.contentInsetAdjustmentBehavior=UIScrollViewContentInsetAdjustmentNever;
    _sessionPage.contentSize=CGSizeMake(300,595);
    [_card addSubview:_sessionPage];
    _source=[self modeMenu:@"対象モード" y:0];
    _destination=[self modeMenu:@"差し替え先" y:44];
    _selectedMode=[voicePrefs integerForKey:@"VoiceSessionMode"];
    _matchMode=[voicePrefs integerForKey:@"VoiceSessionMatch"];
    if (_selectedMode<0 || _selectedMode>LCVideoRecording) _selectedMode=0;
    if (_matchMode<0 || _matchMode>LCGameChat) _matchMode=0;
    [self refreshModeMenus];
    UILabel *name=[self diagnosticLabel:@"Bluetooth 高音質録音" y:84];
    name.frame=CGRectMake(16,101,204,22);
    [_sessionPage addSubview:name];
    _quality=[[UISwitch alloc] initWithFrame:CGRectMake(230,96,51,31)];
    _quality.accessibilityLabel=name.text;
    _quality.enabled=lcCanRequestHQ();
    _quality.on=_quality.enabled && _selectedMode==LCVoiceDefault && [voicePrefs boolForKey:@"VoiceBluetoothHQ"];
    _quality.onTintColor=UIColor.systemTealColor;
    [_quality addTarget:self action:@selector(sessionChanged:) forControlEvents:UIControlEventValueChanged];
    [_sessionPage addSubview:_quality];
    UILabel *help=[self diagnosticLabel:_quality.enabled ?
        @"高音質をオンにするとDefaultに切り替わります。通話中の変更で音が途切れたり、入力遅延が増えたりすることがあります。" :
        @"Bluetooth高音質録音はiOS 26以降で使用できます。" y:115];
    help.frame=CGRectMake(16,132,268,65);
    help.numberOfLines=4;
    help.font=[UIFont systemFontOfSize:12];
    help.textColor=UIColor.secondaryLabelColor;
    [_sessionPage addSubview:help];
    UILabel *heading=[self diagnosticLabel:@"現在の接続  ·  iOSの報告値" y:203];
    heading.textColor=UIColor.systemTealColor;
    [_sessionPage addSubview:heading];
    _sessionDetails=[self diagnosticLabel:@"" y:209];
    _sessionDetails.frame=CGRectMake(16,226,268,222);
    _sessionDetails.font=[UIFont monospacedDigitSystemFontOfSize:13 weight:UIFontWeightRegular];
    _sessionDetails.numberOfLines=0;
    _sessionDetails.adjustsFontSizeToFitWidth=NO;
    [_sessionPage addSubview:_sessionDetails];
    _unitInfo=[self diagnosticLabel:@"" y:462];
    _unitInfo.adjustsFontSizeToFitWidth=YES;
    [_sessionPage addSubview:_unitInfo];
    UISegmentedControl *unit=[[UISegmentedControl alloc] initWithItems:@[@"アプリ設定",@"RemoteIO",@"VPIO"]];
    unit.frame=CGRectMake(16,491,268,34);
    unit.selectedSegmentIndex=atomic_load(&voiceUnitMode);
    [unit addTarget:self action:@selector(changeUnit:) forControlEvents:UIControlEventValueChanged];
    [_sessionPage addSubview:unit];
    [_sessionPage addSubview:[self diagnosticLabel:@"次回の生成時に適用（要再起動）" y:534]];
}
- (void)changeUnit:(UISegmentedControl *)control {
    atomic_store(&voiceUnitMode,(unsigned)control.selectedSegmentIndex);
    [voicePrefs setInteger:control.selectedSegmentIndex forKey:@"VoiceUnitMode"];
}
- (void)gainChanged:(UISlider *)slider {
    if (slider==_hardware) {
        if (![AVAudioSession.sharedInstance setInputGain:slider.value error:nil])
            slider.value=AVAudioSession.sharedInstance.inputGain;
    } else {
        voiceSetInputDB(slider.value);
        [voicePrefs setFloat:slider.value forKey:@"VoiceInputDB"];
    }
}
- (UISlider *)gainControl:(CGFloat)y {
    UISlider *slider=[[UISlider alloc] initWithFrame:CGRectMake(16,y,268,36)];
    [slider addTarget:self action:@selector(gainChanged:) forControlEvents:UIControlEventValueChanged];
    [_diagnostics addSubview:slider];
    return slider;
}
- (void)buildDiagnostics {
    _tabs=[[UISegmentedControl alloc] initWithItems:@[@"音声調整",@"診断",@"接続"]];
    _tabs.frame=CGRectMake(14,57,272,32);
    _tabs.selectedSegmentIndex=0;
    [_tabs addTarget:self action:@selector(selectPage) forControlEvents:UIControlEventValueChanged];
    [_card addSubview:_tabs];
    _diagnostics=[[UIScrollView alloc] initWithFrame:CGRectZero];
    _diagnostics.contentSize=CGSizeMake(300,675);
    _diagnostics.contentInsetAdjustmentBehavior=UIScrollViewContentInsetAdjustmentNever;
    _diagnostics.hidden=YES;
    [_card addSubview:_diagnostics];
    [self diagnosticLabel:@"ピーク音量  ·  dBFS" y:4].textColor=UIColor.secondaryLabelColor;
    NSArray *names=@[@"入力",@"軽減後",@"Koe後"];
    NSArray *colors=@[UIColor.systemBlueColor,UIColor.systemTealColor,UIColor.systemPurpleColor];
    for (int i=0;i<VoiceStageCount;i++) {
        CGFloat y=31+i*30;
        UILabel *name=[self diagnosticLabel:names[i] y:y];
        name.frame=CGRectMake(16,y,57,22);
        _meters[i]=[[UIProgressView alloc] initWithProgressViewStyle:UIProgressViewStyleDefault];
        _meters[i].frame=CGRectMake(75,y+9,151,4);
        _meters[i].progressTintColor=colors[i];
        _meters[i].isAccessibilityElement=NO;
        [_diagnostics addSubview:_meters[i]];
        _readings[i]=[self diagnosticLabel:@"−∞" y:y];
        _readings[i].font=[UIFont monospacedDigitSystemFontOfSize:13 weight:UIFontWeightMedium];
        _readings[i].frame=CGRectMake(229,y,55,22);
        _readings[i].textAlignment=NSTextAlignmentRight;
    }
    [self diagnosticLabel:@"ループバックのバッファ" y:126].textColor=UIColor.secondaryLabelColor;
    _shortages=[self diagnosticLabel:@"" y:149];
    _shortages.frame=CGRectMake(16,149,191,22);
    UIButton *reset=[UIButton buttonWithType:UIButtonTypeSystem];
    reset.frame=CGRectMake(205,136,86,44);
    [reset setTitle:@"リセット" forState:UIControlStateNormal];
    [reset addTarget:self action:@selector(resetShortages) forControlEvents:UIControlEventTouchUpInside];
    [_diagnostics addSubview:reset];
    _power=[self diagnosticLabel:@"" y:430];
    _power.adjustsFontSizeToFitWidth=YES;
    _gainInfo=[self diagnosticLabel:@"" y:469];
    _input=[self gainControl:496];
    _input.minimumValue=-36; _input.maximumValue=12;
    _input.value=voiceLevel(@"VoiceInputDB",0);
    _input.accessibilityLabel=@"入力ゲイン dB";
    _hardwareInfo=[self diagnosticLabel:@"" y:547];
    _hardware=[self gainControl:574];
    _hardware.accessibilityLabel=@"機器の入力ゲイン";
    [self diagnosticLabel:@"機器ゲインは現在の入力のみ" y:618];
    _bypass=[self choice:@"VoiceBypassMode" title:@"iOS音声処理のバイパス" y:188];
    _agc=[self choice:@"VoiceAGCMode" title:@"自動ゲイン調整（AGC）" y:253];
    _actual=[self diagnosticLabel:@"" y:318];
    _actual.textColor=UIColor.systemTealColor;
    UILabel *help=[self diagnosticLabel:@"バイパス中はAGCとエコー除去も停止します。イヤホン推奨。マイクモードは「標準」でお試しください。" y:346];
    help.frame=CGRectMake(16,345,268,68);
    help.numberOfLines=3;
    help.font=[UIFont systemFontOfSize:12];
    help.textColor=UIColor.secondaryLabelColor;
}
- (instancetype)initWithFrame:(CGRect)frame {
    if (!(self=[super initWithFrame:frame])) return nil;
    self.autoresizingMask=UIViewAutoresizingFlexibleWidth|UIViewAutoresizingFlexibleHeight;
    self.overrideUserInterfaceStyle=UIUserInterfaceStyleDark;
    _anchor=CGPointMake(1,.36);
    _bubble=[UIButton buttonWithType:UIButtonTypeSystem];
    _bubble.frame=CGRectMake(0,0,48,48);
    _bubble.backgroundColor=[UIColor colorWithRed:.09 green:.12 blue:.19 alpha:.96];
    _bubble.layer.cornerRadius=24;
    _bubble.tintColor=UIColor.systemTealColor;
    [_bubble setImage:[UIImage systemImageNamed:@"waveform"] forState:UIControlStateNormal];
    _bubble.accessibilityLabel=@"AudioRouter";
    [_bubble addTarget:self action:@selector(togglePanel) forControlEvents:UIControlEventTouchUpInside];
    [_bubble addGestureRecognizer:[[UIPanGestureRecognizer alloc] initWithTarget:self action:@selector(move:)]];
    [self addSubview:_bubble];
    _card=[[UIView alloc] initWithFrame:CGRectZero];
    _card.backgroundColor=_bubble.backgroundColor;
    _card.layer.cornerRadius=22;
    _card.layer.cornerCurve=kCACornerCurveContinuous;
    _card.clipsToBounds=YES;
    _card.hidden=YES;
    [self addSubview:_card];
    UIView *header=[[UIView alloc] initWithFrame:CGRectMake(0,0,248,64)];
    [_card addSubview:header];
    [header addGestureRecognizer:[[UIPanGestureRecognizer alloc] initWithTarget:self action:@selector(move:)]];
    _scroll=[[UIScrollView alloc] initWithFrame:CGRectZero];
    _scroll.contentInsetAdjustmentBehavior=UIScrollViewContentInsetAdjustmentNever;
    // Once a control has the touch, scrolling must not interrupt a long dial drag.
    _scroll.delaysContentTouches=NO;
    _scroll.canCancelContentTouches=NO;
    _scroll.contentSize=CGSizeMake(300,434);
    [_card addSubview:_scroll];
    UILabel *title=[self label:@"AudioRouter" frame:CGRectMake(18,8,217,24) size:19];
    [header addSubview:title];
    _status=[self label:@"マイク入力待ち" frame:CGRectMake(18,32,226,22) size:12];
    [header addSubview:_status];
    UIButton *close=[UIButton buttonWithType:UIButtonTypeSystem];
    close.frame=CGRectMake(248,5,48,48);
    close.tintColor=UIColor.secondaryLabelColor;
    close.accessibilityLabel=@"折りたたむ";
    [close setImage:[UIImage systemImageNamed:@"xmark.circle.fill"] forState:UIControlStateNormal];
    [close addTarget:self action:@selector(togglePanel) forControlEvents:UIControlEventTouchUpInside];
    [_card addSubview:close];

    [self label:@"Pitch" frame:CGRectMake(19,2,64,34) size:16];
    [self label:@"Formant" frame:CGRectMake(157,2,72,34) size:16];
    _shift=[self toggle:@"VoicePitchOn" title:@"Pitch" x:85 y:4];
    _shape=[self toggle:@"VoiceFormantOn" title:@"Formant" x:231 y:4];
    _pitch=[self dial:@"VoicePitch" title:@"Pitch" x:20 color:UIColor.systemBlueColor];
    _formant=[self dial:@"VoiceFormant" title:@"Formant" x:166 color:UIColor.systemPurpleColor];
    _pitchText=[self label:@"" frame:CGRectMake(20,110,114,25) size:17];
    _formantText=[self label:@"" frame:CGRectMake(166,110,114,25) size:17];
    _pitchText.textAlignment=_formantText.textAlignment=NSTextAlignmentCenter;
    _pitchText.textColor=_pitch.tintColor;
    _formantText.textColor=_formant.tintColor;
    UILabel *hint=[self label:@"上下にドラッグ  ·  ダブルタップで 0" frame:CGRectMake(10,137,280,20) size:12];
    hint.textColor=UIColor.secondaryLabelColor;
    hint.textAlignment=NSTextAlignmentCenter;
    [self label:@"ノイズ軽減" frame:CGRectMake(18,164,190,33) size:15];
    [self label:@"ノイズゲート" frame:CGRectMake(18,205,190,33) size:15];
    [self label:@"ループバック" frame:CGRectMake(18,246,190,33) size:15];
    _reduce=[self toggle:@"VoiceReduce" title:@"ノイズ軽減" x:231 y:165];
    _gate=[self toggle:@"VoiceGate" title:@"ノイズゲート" x:231 y:206];
    _loop=[self toggle:@"VoiceMonitor" title:@"ループバック" x:231 y:247];
    _programText=[self label:@"" frame:CGRectMake(18,289,264,24) size:14];
    _monitorText=[self label:@"" frame:CGRectMake(18,355,264,24) size:14];
    _program=[self level:@"VoiceProgramDB" title:@"アプリ音量" y:313 monitor:NO];
    _monitor=[self level:@"VoiceMonitorDB" title:@"自分の声" y:379 monitor:YES];
    [self buildDiagnostics];
    [self buildSessionPage];
    [self refresh];
    return self;
}
- (void)refresh {
    _pitch.enabled=_shift.on;
    _formant.enabled=_shape.on;
    _pitch.alpha=_pitchText.alpha=_shift.on ? 1 : .4;
    _formant.alpha=_formantText.alpha=_shape.on ? 1 : .4;
    _monitor.enabled=_program.enabled=_loop.on;
    _pitchText.text=[NSString stringWithFormat:@"%+.2f st",_pitch.value];
    _formantText.text=[NSString stringWithFormat:@"%+.2f st",_formant.value];
    _programText.text=[NSString stringWithFormat:@"アプリ音量   %+.1f dB",_program.value];
    _monitorText.text=[NSString stringWithFormat:@"自分の声   %+.1f dB",_monitor.value];
}
- (void)changed:(UIControl *)sender {
    if (sender==_loop && _loop.on && atomic_load(&voiceActiveAU)==1)
        voicePreferShortIO();
    voicePublish((VoiceOptions){
        .gate=_gate.on,.reduce=_reduce.on,.monitor=_loop.on,
        .pitch=_shift.on ? _pitch.value : 0,
        .formant=_shape.on ? _formant.value : 0,
        .programGain=powf(10,_program.value/20),
        .monitorGain=powf(10,_monitor.value/20)
    });
    [self refresh];
    _dirty=YES;
    [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(save) object:nil];
    [self performSelector:@selector(save) withObject:nil afterDelay:.25];
}
- (void)save {
    if (!_dirty) return;
    _dirty=NO;
    [voicePrefs setBool:_gate.on forKey:@"VoiceGate"];
    [voicePrefs setBool:_reduce.on forKey:@"VoiceReduce"];
    [voicePrefs setBool:_loop.on forKey:@"VoiceMonitor"];
    [voicePrefs setBool:_shift.on forKey:@"VoicePitchOn"];
    [voicePrefs setBool:_shape.on forKey:@"VoiceFormantOn"];
    [voicePrefs setDouble:_pitch.value forKey:@"VoicePitch"];
    [voicePrefs setDouble:_formant.value forKey:@"VoiceFormant"];
    [voicePrefs setDouble:_program.value forKey:@"VoiceProgramDB"];
    [voicePrefs setDouble:_monitor.value forKey:@"VoiceMonitorDB"];
}
- (void)tick {
    unsigned current=atomic_load(&voicePackets);
    [self updateMeters];
    if (current!=_last) _idleTicks=0;
    else if (_idleTicks<5) _idleTicks++;
    BOOL active=_idleTicks<5;
    _last=current;
    _status.textColor=active ? UIColor.systemTealColor : UIColor.systemOrangeColor;
    if (!active) _status.text=@"入力未検出 · 元の声が届く可能性あり";
    else if (atomic_load(&voiceFault)) {
        _status.text=@"処理エラー · 入力を消音中";
        _status.textColor=UIColor.systemRedColor;
    } else if (_loop.on && !atomic_load(&voiceHeadphones)) _status.text=@"48 kHz · モニターにはイヤホンを接続";
    else _status.text=@"48 kHz · マイク入力を検出";
}
- (void)togglePanel {
    _card.hidden=!_card.hidden;
    _bubble.hidden=!_card.hidden;
    [_timer invalidate];
    _timer=nil;
    if (_card.hidden) [self save];
    else {
        _idleTicks=5;
        _last=atomic_load(&voicePackets);
        [self selectPage];
        [self tick];
        _timer=[NSTimer timerWithTimeInterval:.1 target:self selector:@selector(timerFired:) userInfo:nil repeats:YES];
        [NSRunLoop.mainRunLoop addTimer:_timer forMode:NSRunLoopCommonModes];
    }
    [self setNeedsLayout];
}
- (void)timerFired:(NSTimer *)timer { [self tick]; }
- (UIView *)hitTest:(CGPoint)point withEvent:(UIEvent *)event {
    UIView *hit=[super hitTest:point withEvent:event];
    return hit==self ? nil : hit;
}
- (CGRect)area { return CGRectInset(UIEdgeInsetsInsetRect(self.bounds,self.safeAreaInsets),6,6); }
- (void)move:(UIPanGestureRecognizer *)pan {
    UIView *target=_card.hidden ? _bubble : _card;
    CGRect area=[self area];
    CGPoint d=[pan translationInView:self];
    [pan setTranslation:CGPointZero inView:self];
    CGFloat w=area.size.width-target.frame.size.width, h=area.size.height-target.frame.size.height;
    if (w>0) _anchor.x=MAX(0,MIN(1,_anchor.x+d.x/w));
    if (h>0) _anchor.y=MAX(0,MIN(1,_anchor.y+d.y/h));
    [self setNeedsLayout];
}
- (void)layoutSubviews {
    [super layoutSubviews];
    CGRect area=[self area];
    CGFloat w=MAX(1,MIN(300,area.size.width)), h=MAX(80,MIN(534,area.size.height));
    _card.frame=CGRectMake(area.origin.x+(area.size.width-w)*_anchor.x,area.origin.y+(area.size.height-h)*_anchor.y,w,h);
    _scroll.frame=_diagnostics.frame=_sessionPage.frame=CGRectMake(0,98,w,MAX(1,h-98));
    _bubble.frame=CGRectMake(area.origin.x+(area.size.width-48)*_anchor.x,area.origin.y+(area.size.height-48)*_anchor.y,48,48);
}
@end

static void voiceObserveWindows(void) {
    static LCVoicePanel *panel;
    NSNotificationCenter *center=NSNotificationCenter.defaultCenter;
    void (^attach)(UIWindow *)=^(UIWindow *window) {
        if (window.windowLevel!=UIWindowLevelNormal || !window.rootViewController) return;
        if (!panel) panel=[[LCVoicePanel alloc] initWithFrame:window.bounds];
        panel.frame=window.bounds;
        if (panel.superview!=window) [window addSubview:panel];
        else [window bringSubviewToFront:panel];
    };
    [center addObserverForName:UIWindowDidBecomeKeyNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *note){
        UIWindow *window=note.object;
        // Wait until the guest has installed its root view before placing controls.
        dispatch_async(dispatch_get_main_queue(),^{ if (window.isKeyWindow) attach(window); });
    }];
    [center addObserverForName:UIApplicationDidBecomeActiveNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *note){
        UIApplication *app=note.object;
        for (UIScene *scene in app.connectedScenes) {
            if (![scene isKindOfClass:UIWindowScene.class] || scene.activationState!=UISceneActivationStateForegroundActive) continue;
            UIWindow *window=((UIWindowScene *)scene).keyWindow;
            if (window) { attach(window); break; }
        }
    }];
    [center addObserverForName:UIApplicationWillResignActiveNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *note){
        [panel save];
    }];
}

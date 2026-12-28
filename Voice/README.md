# AudioRouter for LiveContainer

MacでiPhone用の未署名IPAを作るには、LiveContainerの隣に
[koe](https://github.com/gw31415/koe) と AudioRouter の作業ツリーを置きます。
別の配置なら KOE_DIR と AUDIOROUTER_DIR に絶対パスを指定できます。
Xcode、Blood（確認版 0.0.23）、AudioRouterの開発中の
src/denoise.c と vendor/libspecbleach が必要です。
LiveContainerの通常ビルドは、依存ファイルを準備するまで音声機能を含みません。

```sh
git submodule update --init --recursive
bash Voice/prepare.sh macosx    # 実際のDSPを使ったホストテスト
bash Voice/package.sh           # .build/LiveContainer-AudioRouter.ipa
```

設定 → AudioRouter で有効にしてから、ゲストを終了して起動します。
画面端の波形をタップすると通話中でもパネルを開けます。波形または見出しをドラッグして移動し、×で折り畳みます。
PitchとFormantを個別にオンにしてツマミを上下に動かします。ダブルタップで0に戻ります。
ドラッグ中は64フレームごとに最新の目標値を読み、時定数8 msで追従します。
これはDSP内部の更新間隔で、通話やデバイスの遅延を含みません。
変更は操作が止まると保存されます。通常起動のゲストに共通の設定です。SideStoreは除外します。
直接AudioUnitRenderで入力バス1を読むRemoteIO / VoiceProcessingIOを対象とし、
同一ユニットの再生コールバック（バス0）でモニターします。
48 kHzのFloat32・符号付きInt16、モノまたはステレオに対応します。
ステレオの加工時は平均してモノにし、左右に同じ結果を返します。
非対応経路（システム内部で完結する録音など）では元の声がそのまま届くことがあります。
匿名化には使用できません。DSP初期化または処理失敗時は対象入力を無音にします。

入力 → AudioRouterのノイズ軽減（128フレーム、9 dB）→ ゲート（約−48 dBFS）
→ Koe（Pitch、Formant各±12半音）→ ゲスト入力。モニターには加工音を分岐し、
アプリの再生音と合成します。相手の声はマイクに混ぜません。
USBやBluetoothでは接続機器がスピーカーの場合もあるため、ヘッドホンで確認してください。

実機確認は短いテスト録音で行います。まず全機能をオフにして基準を録音し、
PitchとFormantを片方ずつ有効にして録音を比較します。次にノイズ軽減とゲートを
確認し、最後に通話テストでイヤホンを接続してループバックを有効にします。
再生音量の変更が送信に影響しないこと、イヤホンを抜くと内蔵スピーカーで
モニターされないこと、通話を再開しても古い音声が残らないことを確認します。

## 通話中の診断

波形 → 診断で、約100 msごとのピーク値をdBFSで確認できます。音声ファイルは保存しません。
入力はiOSがアプリに渡した時点のモノ信号、軽減後はゲートの手前、Koe後はゲストに戻す段階です。
ゲスト内部の音声検出、圧縮、ネットワーク伝送後の音量は測れません。
複数の入力が同時に動作すると各段の最大値を表示します。
不足はループバック有効時にサンプルが足りなかった再生要求の回数と不足時間の合計です。
開始直後やマイク停止中の無音も含み得るため、話し始めてからリセットしてください。

iOSの音声処理とAGCは初期状態ではゲストの設定を使います。
まずAGCだけをOFFにし、症状が続く場合はイヤホンを使ってバイパスをONにします。
VoiceProcessingIOのプロパティを読み戻し、指定と違う場合は未反映と表示します。
RemoteIOでは切り替えられません。声を分離・ワイドスペクトルはバイパスより優先されるため、
比較時にはコントロールセンターのマイクモードを標準にしてください。

## Bluetoothと通話モード

設定 → AudioRouter または通話中の波形 → 接続で「対象モード」と「差し替え先」を選びます。
初期状態ではアプリ設定を維持します。通常起動のゲスト共通で、PlayAndRecordの指定だけが対象です。
たとえば対象をVoiceChat、差し替え先をMeasurementにすると、VideoChatはそのままです。
対象を「すべて」にするとPlayAndRecordの全モードに適用されます。
GameChatはGameKit専用なので差し替え元だけに表示します。
アプリがAVAudioSessionを設定し直すたびに条件を確認します。
「アプリ設定」に戻すと最後に記録したゲストのモードとオプションを再適用します。

iOS 26以降でBluetooth高音質録音をオンにすると差し替え先がDefaultになります。
Default以外を選ぶと高音質要求はオフになります。機器非対応時はHFPを許可し、
iOSが差し替えを拒否したときはアプリの元の呼び出しを試します。
「接続」には選択中の入出力、アプリが指定したモード、実モード、現在の入力での対応状況と有効状態、
AVAudioSessionのサンプルレート、I/Oバッファ長、入出力遅延を表示します。
遅延はiOSの報告値で、通信を含む総遅延ではありません。
通話中の変更は音切れや経路変更を伴います。高音質録音は遅延が大きくなる場合があります。
システムの暗黙のモード変更は対象外で、VoiceProcessingIOのバイパスは別の設定です。
音声変換の対象は従来どおり48 kHzの対応Audio Unitです。

Macでモード変換のテストを実行するには次を使います。

```sh
mkdir -p .build
xcrun clang -fobjc-arc -fblocks -framework Foundation Voice/SessionTest.m -o .build/sessiontest
.build/sessiontest
```

### Device changes and monitoring

On iOS 26+, the first launch enables the Bluetooth HQ request for Follow
and Default modes. Later opt-outs and custom modes are preserved. The OS
selects the actual route. RemoteIO requests a 5 ms buffer for monitored
duplex audio when the current interval is longer. This cannot remove the
input/output latency of a wireless device. See 接続 for negotiated values.

Guest overrides apply to direct Apple I/O component creation calls in guest
images. Restart the guest after changes. A failed replacement creation falls
back to the requested component. Framework-internal creation, incompatible
guest property writes and OS routing can prevent the requested result.
Check 接続 for the last requested and last successfully started input AU.
診断 shows pre-trim and post-chain block RMS and hardware gain where writable.

Route changes flush pre-switch monitor samples and check active guest I/O
units after 650 ms. A changed client format, stopped unit or stalled stream
can trigger a bounded restart. The check is canceled after a newer route,
interruption or guest lifecycle event. Bluetooth HQ is retried on a newly
selected compatible input without forcing a particular microphone. Audio
routing, actual latency and recovery still require on-device verification.

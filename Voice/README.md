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

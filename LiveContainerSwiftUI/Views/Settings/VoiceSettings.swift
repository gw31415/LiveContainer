import SwiftUI

private struct VoiceLab: UIViewControllerRepresentable {
    func makeUIViewController(context: Context) -> UIViewController {
        guard let type = NSClassFromString("LCVoiceLabController") else { return UIViewController() }
        let factory = type as AnyObject
        return factory.perform(NSSelectorFromString("controller"))?.takeUnretainedValue() as? UIViewController ?? UIViewController()
    }
    func updateUIViewController(_ controller: UIViewController, context: Context) {}
}

struct VoiceSettings: View {
    @AppStorage("VoiceUnitMode") private var unitMode = 0
    @AppStorage("VoiceInputDB") private var inputDB = 0.0
    @State private var lab = false
    @AppStorage("VoiceEnabled") private var enabled = false
    @AppStorage("VoiceGate") private var gate = false
    @AppStorage("VoiceReduce") private var reduce = false
    @AppStorage("VoicePitchOn") private var shift = false
    @AppStorage("VoicePitch") private var pitch = 0.0
    @AppStorage("VoiceFormantOn") private var shape = false
    @AppStorage("VoiceFormant") private var formant = 0.0
    @AppStorage("VoiceMonitor") private var listen = false
    @AppStorage("VoiceMonitorDB") private var monitor = -12.0
    @AppStorage("VoiceProgramDB") private var program = 0.0

    @AppStorage("VoiceBypassMode") private var bypass = 0
    @AppStorage("VoiceAGCMode") private var agc = 0

    @AppStorage("VoiceSessionMode") private var sessionMode = 0
    @AppStorage("VoiceSessionMatch") private var sessionMatch = 0
    @AppStorage("VoiceBluetoothHQ") private var bluetoothHQ = false

    private var sessionControls: some View {
        Section {
            Picker("対象モード", selection: $sessionMatch) {
                Text("すべて").tag(0)
                Text("Default").tag(1)
                Text("VoiceChat").tag(2)
                Text("VideoChat").tag(3)
                Text("Measurement").tag(4)
                Text("VideoRecording").tag(5)
                Text("GameChat").tag(6)
            }
            Picker("差し替え先", selection: Binding(get: { sessionMode }, set: { value in
                sessionMode = value
                if value != 1 { bluetoothHQ = false }
            })) {
                Text("アプリ設定").tag(0)
                Text("Default").tag(1)
                Text("VoiceChat").tag(2)
                Text("VideoChat").tag(3)
                Text("Measurement").tag(4)
                Text("VideoRecording").tag(5)
            }
            if #available(iOS 26, *) {
                Toggle("Bluetooth 高音質録音", isOn: Binding(get: { bluetoothHQ && sessionMode == 1 }, set: { on in
                    if on { sessionMode = 1 }
                    bluetoothHQ = on
                }))
            }
        } header: {
            Text("オーディオセッション")
        } footer: {
            Text("高音質録音はiOS 26以降の対応機器でDefaultを使用します。入力遅延が増える場合があります。通話中は波形ボタンの「接続」で変更・確認できます。")
        }
    }

    private func mode(_ title: String, _ selection: Binding<Int>) -> some View {
        VStack(alignment: .leading) {
            Text(title)
            Picker(title, selection: selection) {
                Text("アプリ設定").tag(0)
                Text("OFF").tag(1)
                Text("ON").tag(2)
            }.pickerStyle(.segmented)
        }
    }

    var body: some View {
        Form {
            Section {
                Toggle("ボイスチェンジャー", isOn: $enabled)
            } footer: {
                Text("有効にしてゲストアプリを開き、画面端の波形ボタンをタップすると通話中も調整できます。48 kHzの対応アプリでのみ動作します。非対応のアプリでは元の声が送信されます。")
            }
            Section {
                Button("録音比較・ノイズ測定") { lab = true }
                    .sheet(isPresented: $lab) { VoiceLab() }
                Picker("Audio Unit", selection: $unitMode) {
                    Text("アプリ設定").tag(0)
                    Text("RemoteIO").tag(1)
                    Text("VoiceProcessingIO").tag(2)
                }
                Text("入力ゲイン  \(inputDB, specifier: "%+.1f") dB")
                Slider(value: $inputDB, in: -36...12, step: 0.5)
                Button("入力を 0 dB に戻す") { inputDB = 0 }
            } footer: {
                Text("Audio Unit の変更後はゲストを再起動してください。通話できない場合はアプリ設定に戻してください。入力ゲインは送信とモニターの両方に作用します。")
            }
            if enabled {
                sessionControls
                Section("マイク入力") {
                    Toggle("ノイズ軽減（libspecbleach）", isOn: $reduce)
                    Toggle("ノイズゲート", isOn: $gate)
                }
                Section {
                    mode("音声処理のバイパス", $bypass)
                    mode("自動ゲイン調整（AGC）", $agc)
                } header: {
                    Text("iOS · VoiceProcessingIO")
                } footer: {
                    Text("通話中は波形ボタンの「診断」で変更できます。バイパスをオンにするとエコー除去も止まります。イヤホンを使用してください。")
                }
                Section("Koe") {
                    Toggle("Pitch", isOn: $shift)
                    level("音程", $pitch, -12...12, "st").disabled(!shift)
                    Toggle("Formant", isOn: $shape)
                    level("フォルマント", $formant, -12...12, "st").disabled(!shape)
                }
                Section {
                    Toggle("ループバック", isOn: $listen)
                    if listen {
                        level("アプリ音量", $program, -60...0, "dB")
                        level("自分の声", $monitor, -60...12, "dB")
                    }
                } header: {
                    Text("モニター")
                } footer: {
                    Text("加工後の声をアプリの再生音に重ねます。送信音量は変わりません。イヤホンまたはUSBオーディオを使い、小さい音量から調整してください。")
                }
            }
        }
        .navigationTitle("AudioRouter")
    }

    private func level(_ title: String, _ value: Binding<Double>,
                       _ range: ClosedRange<Double>, _ unit: String) -> some View {
        VStack(alignment: .leading) {
            HStack {
                Text(title)
                Spacer()
                Text(String(format: "%+.1f %@", value.wrappedValue, unit))
                    .monospacedDigit().foregroundColor(.secondary)
            }
            Slider(value: value, in: range, step: unit == "st" ? 0.1 : 0.5)
                .accessibilityLabel(Text(title))
                .accessibilityValue(Text(String(format: "%+.1f %@", value.wrappedValue, unit)))
        }
    }
}

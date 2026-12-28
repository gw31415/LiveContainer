import SwiftUI

struct VoiceSettings: View {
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
            if enabled {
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

import SwiftUI

@main
struct PluginRackApp: App {
    @State private var showAbout = false
    @NSApplicationDelegateAdaptor(AppDelegate.self) var delegate
    @StateObject private var model = RackModel()

    var body: some Scene {
        WindowGroup(rackProductName) {
            ContentView()
                .environmentObject(model)
                .frame(minWidth: 560, minHeight: 420)
                .onAppear { delegate.model = model }
                .sheet(isPresented: $showAbout) {
                    VStack(spacing: 10) {
                        Text(rackProductName).font(.title2.weight(.semibold))
                        if let version = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String {
                            Text("버전 \(version)").foregroundStyle(.secondary)
                        }
                        Text("제작 · Producer dk")
                        Text("오디오 리뷰와 음악 제작 이야기").foregroundStyle(.secondary)
                        Link("Producer dk YouTube", destination: URL(string: "https://www.youtube.com/@Producerdk")!)
                        Button("닫기") { showAbout = false }.keyboardShortcut(.cancelAction)
                    }
                    .padding(28)
                    .frame(width: 360)
                }
        }
        .commands {
            CommandGroup(replacing: .appInfo) {
                Button("\(rackProductName) 정보") { showAbout = true }
            }
        }
    }
}

final class AppDelegate: NSObject, NSApplicationDelegate {
    weak var model: RackModel?
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
    func applicationWillFinishLaunching(_ notification: Notification) {
        // Two instances would each capture the other's output (feedback). Hand over to the running one.
        let me = ProcessInfo.processInfo.processIdentifier
        if let other = NSRunningApplication.runningApplications(withBundleIdentifier: Bundle.main.bundleIdentifier ?? "")
            .first(where: { $0.processIdentifier != me }) {
            other.activate()
            exit(0)
        }
    }
    func applicationWillTerminate(_ notification: Notification) {
        MainActor.assumeIsolated { model?.shutdown() }
        // Plugins are gone now; skip C++ static destructors of plugin libraries (JUCE timer threads etc.).
        UserDefaults.standard.synchronize()
        _exit(0)
    }
}

struct ContentView: View {
    @EnvironmentObject var model: RackModel
    @State private var showBrowser = false

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            // Transport
            HStack(spacing: 10) {
                Button(action: model.toggleBypass) {
                    Text("BYPASS")
                        .font(.system(.body, design: .monospaced).weight(.bold))
                        .frame(width: 80)
                }
                .keyboardShortcut(.space, modifiers: [])
                .controlSize(.large)
                .buttonStyle(.borderedProminent)
                .tint(model.bypassAll ? .orange : Color.gray.opacity(0.35))
                .help("켜면 플러그인을 거치지 않고 원음이 그대로 나갑니다 (Space)")

                if !model.running {
                    Button("다시 연결") { model.start() }
                }

                Picker("출력", selection: Binding(get: { model.outputUID }, set: { model.selectOutput($0) })) {
                    ForEach(model.devices) { Text($0.name).tag($0.uid) }
                }
                .frame(maxWidth: 280)
                .help("macOS 시스템 출력과 연동됩니다")

                Button { model.refreshDevices() } label: { Image(systemName: "arrow.clockwise") }
                    .help("출력 장치 목록 새로고침")
                Spacer()
            }

            HStack {
                Circle().fill(!model.running ? .red : (model.bypassAll ? .orange : .green)).frame(width: 8, height: 8)
                Text(model.status).font(.callout).foregroundStyle(.secondary)
            }

            // Meters + gain
            VStack(spacing: 6) {
                LevelMeter(title: "IN") { model.inMeter = $0 }.frame(height: 14)
                LevelMeter(title: "OUT") { model.outMeter = $0 }.frame(height: 14)
                HStack {
                    Text("Gain").font(.caption.monospaced()).frame(width: 34, alignment: .leading)
                    Slider(value: $model.masterGainDB, in: -24...12)
                    Text(String(format: "%+.1f dB", model.masterGainDB))
                        .font(.caption.monospacedDigit()).frame(width: 60, alignment: .trailing)
                }
            }

            if let err = model.errorMessage {
                HStack {
                    Image(systemName: "exclamationmark.triangle.fill").foregroundStyle(.orange)
                    Text(err).font(.callout).textSelection(.enabled)
                    Spacer()
                    Button("닫기") { model.errorMessage = nil }.buttonStyle(.borderless)
                }
                .padding(8)
                .background(.orange.opacity(0.12), in: RoundedRectangle(cornerRadius: 6))
            }

            // Chain
            HStack {
                Text("플러그인 체인").font(.headline)
                Text("시스템 오디오 → 위에서부터 순서대로 → 출력").font(.caption).foregroundStyle(.secondary)
                Spacer()
                Button { showBrowser = true } label: { Label("플러그인 추가", systemImage: "plus") }
            }

            if model.slots.isEmpty {
                ContentUnavailableView("플러그인 없음", systemImage: "slider.horizontal.3",
                                       description: Text("‘플러그인 추가’로 AU 이펙트를 넣으세요. 비어 있으면 소리가 그대로 통과합니다."))
                    .frame(maxHeight: .infinity)
            } else {
                List {
                    ForEach(Array(model.slots.enumerated()), id: \.element.id) { i, slot in
                        SlotRow(index: i, slot: slot, count: model.slots.count)
                    }
                    .onMove { from, to in model.moveSlots(from: from, to: to) } // drag & drop reordering
                }
                .listStyle(.bordered)
            }
        }
        .padding(16)
        .sheet(isPresented: $showBrowser) { PluginBrowser(isPresented: $showBrowser) }
    }
}

struct SlotRow: View {
    @EnvironmentObject var model: RackModel
    let index: Int
    let slot: PluginSlot
    let count: Int

    var body: some View {
        HStack(spacing: 10) {
            Image(systemName: "line.3.horizontal")
                .foregroundStyle(.tertiary)
                .help("드래그해서 순서 변경")
            Text("\(index + 1)").font(.callout.monospacedDigit()).foregroundStyle(.secondary).frame(width: 20)
            VStack(alignment: .leading, spacing: 1) {
                Text(slot.name).fontWeight(.medium).opacity(slot.bypassed ? 0.45 : 1)
                HStack(spacing: 4) {
                    FormatBadge(format: slot.format)
                    Text(slot.manufacturer).font(.caption).foregroundStyle(.secondary)
                }
            }
            Spacer()
            SlotStatus(slot: slot, running: model.running && !model.bypassAll)
            Toggle("켜짐", isOn: Binding(get: { !slot.bypassed }, set: { model.setBypass(slot, !$0) }))
                .toggleStyle(.switch).controlSize(.small).labelsHidden()
                .help("바이패스")
            Button("편집") { model.openEditor(slot) }
            Button { model.move(slot, by: -1) } label: { Image(systemName: "chevron.up") }
                .disabled(index == 0).buttonStyle(.borderless)
            Button { model.move(slot, by: 1) } label: { Image(systemName: "chevron.down") }
                .disabled(index == count - 1).buttonStyle(.borderless)
            Button(role: .destructive) { model.remove(slot) } label: { Image(systemName: "trash") }
                .buttonStyle(.borderless)
        }
        .padding(.vertical, 3)
        .contentShape(Rectangle())
        .onTapGesture(count: 2) { model.openEditor(slot) }
    }
}

/// Shows whether the plugin is really rendering (green), failing (red, with OSStatus), or idle.
struct SlotStatus: View {
    let slot: PluginSlot
    let running: Bool
    var body: some View {
        let (color, text): (Color, String) = {
            if slot.bypassed { return (.secondary, "바이패스") }
            if !running { return (.secondary, "대기") }
            if slot.lastStatus != noErr { return (.red, "에러 \(slot.lastStatus)") }
            if slot.renderCount > 0 { return (.green, "처리 중") }
            return (.secondary, "대기")
        }()
        HStack(spacing: 4) {
            Circle().fill(color).frame(width: 7, height: 7)
            Text(text).font(.caption.monospacedDigit()).foregroundStyle(color == .secondary ? .secondary : color)
        }
        .frame(width: 90, alignment: .leading)
        .help("렌더 \(slot.renderCount)회 · 에러 \(slot.errorCount)회")
    }
}

struct FormatBadge: View {
    let format: String
    var body: some View {
        Text(format)
            .font(.system(size: 9, weight: .semibold, design: .monospaced))
            .padding(.horizontal, 4).padding(.vertical, 1)
            .foregroundStyle(format == "VST3" ? Color.purple : Color.blue)
            .background((format == "VST3" ? Color.purple : Color.blue).opacity(0.12), in: RoundedRectangle(cornerRadius: 3))
    }
}

struct PluginBrowser: View {
    @EnvironmentObject var model: RackModel
    @Binding var isPresented: Bool
    @State private var query = ""
    @State private var selection: AvailablePlugin.ID?
    @AppStorage("browserFormat") private var formatFilter = "전체"

    var filtered: [AvailablePlugin] {
        let q = query.trimmingCharacters(in: .whitespaces).lowercased()
        return model.available.filter { p in
            (formatFilter == "전체" || p.format == formatFilter) &&
            (q.isEmpty || "\(p.manufacturer) \(p.name)".lowercased().contains(q))
        }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text("이펙트").font(.headline)
                Picker("", selection: $formatFilter) {
                    Text("전체").tag("전체")
                    Text("AU (\(model.auPlugins.count))").tag("AU")
                    if RackModel.vst3Supported { Text("VST3 (\(model.vst3Plugins.count))").tag("VST3") }
                }
                .pickerStyle(.segmented).labelsHidden().frame(width: 260)
                Spacer()
                TextField("검색", text: $query).textFieldStyle(.roundedBorder).frame(width: 220)
            }
            List(filtered, selection: $selection) { p in
                HStack {
                    FormatBadge(format: p.format)
                    Text(p.name)
                    Spacer()
                    Text(p.manufacturer).foregroundStyle(.secondary)
                }
                .tag(p.id)
                .contentShape(Rectangle())
                .onTapGesture(count: 2) { add(p) }
                .onTapGesture { selection = p.id }
            }
            HStack {
                if let s = model.vst3ScanStatus {
                    ProgressView().controlSize(.small)
                    Text(s).font(.caption).foregroundStyle(.secondary)
                } else {
                    Text("더블클릭해도 추가됩니다.").font(.caption).foregroundStyle(.secondary)
                }
                if RackModel.vst3Supported {
                    Button("VST3 다시 스캔") { Task { await model.scanVST3(force: true) } }
                        .buttonStyle(.link).font(.caption)
                        .disabled(model.vst3ScanStatus?.hasPrefix("VST3 스캔 중") == true)
                }
                Spacer()
                Button("취소") { isPresented = false }.keyboardShortcut(.cancelAction)
                Button("추가") {
                    if let p = model.available.first(where: { $0.id == selection }) { add(p) }
                }
                .keyboardShortcut(.defaultAction)
                .disabled(selection == nil)
            }
        }
        .padding(16)
        .frame(width: 680, height: 560)
    }

    private func add(_ p: AvailablePlugin) {
        model.add(p)
        isPresented = false
    }
}

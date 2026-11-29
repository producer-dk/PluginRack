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
                .frame(minWidth: 820, minHeight: 560)
                .preferredColorScheme(.dark)
                .onAppear { delegate.model = model }
                .sheet(isPresented: $showAbout) {
                    VStack(spacing: 10) {
                        Text(rackProductName).font(.title2.weight(.semibold))
                        if let version = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String {
                            Text(tr("Version \(version)", "버전 \(version)")).foregroundStyle(.secondary)
                        }
                        Text(tr("Made by Producer dk", "만든 사람: Producer dk"))
                        Text(tr("Audio reviews and music production", "오디오 리뷰와 음악 제작")).foregroundStyle(.secondary)
                        Link("Producer dk YouTube", destination: URL(string: "https://www.youtube.com/@Producerdk")!)
                        Button(tr("Close", "닫기")) { showAbout = false }.keyboardShortcut(.cancelAction)
                    }
                    .padding(28)
                    .frame(width: 360)
                }
        }
        .defaultSize(width: 960, height: 640)
        .commands {
            CommandGroup(replacing: .appInfo) {
                Button("About \(rackProductName)") { showAbout = true }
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
    func applicationDidFinishLaunching(_ notification: Notification) {
        #if !APP_STORE
        if ProcessInfo.processInfo.environment["PR_NO_AUDIO"] == nil || ProcessInfo.processInfo.environment["PR_UPDATE_FEED"] != nil {
            MainActor.assumeIsolated { Updater.shared.start() }
        }
        #endif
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
        VStack(spacing: 0) {
            topBar
            if let err = model.errorMessage {
                HStack(spacing: 8) {
                    Image(systemName: "exclamationmark.triangle.fill").foregroundStyle(Rack.ledWarn)
                    Text(err).font(.callout).foregroundStyle(Rack.ink).textSelection(.enabled)
                    Spacer()
                    Button { model.errorMessage = nil } label: { Image(systemName: "xmark") }
                        .buttonStyle(RackIconButtonStyle()).help("Dismiss").accessibilityLabel("Dismiss")
                }
                .padding(.horizontal, 12).padding(.vertical, 8)
                .background(RoundedRectangle(cornerRadius: 8).fill(Rack.hex(0x3a2a10, 0.75))
                    .overlay(RoundedRectangle(cornerRadius: 8).strokeBorder(Rack.brass.opacity(0.6), lineWidth: 1)))
                .padding(.horizontal, 22).padding(.top, 12)
            }
            HStack(alignment: .top, spacing: 14) {
                chainModule
                outputModule.frame(width: 210)
            }
            .padding(.horizontal, 22).padding(.vertical, 16)
            RackFooter()
        }
        .foregroundStyle(Rack.ink)
        .background(RackFace())
        .sheet(isPresented: $showBrowser) { PluginBrowser(isPresented: $showBrowser) }
    }

    private var topBar: some View {
        HStack(spacing: 12) {
            Button(action: model.toggleBypass) {
                Text("BYPASS").tracking(0.5).frame(width: 86)
            }
            .buttonStyle(RackButtonStyle(lit: true, filled: model.bypassAll, height: 32))
            .keyboardShortcut(.space, modifiers: [])
            .help(tr("Plays the original sound without the plug-ins (Space)", "플러그인 없이 원래 소리를 들려줘요 (Space)"))

            Text("OUTPUT").font(.system(size: 11, weight: .bold)).tracking(0.9).foregroundStyle(Rack.brass)
                .padding(.leading, 8)
            Menu {
                Picker("Output", selection: Binding(get: { model.outputUID }, set: { model.selectOutput($0) })) {
                    ForEach(model.devices) { Text($0.name).tag($0.uid) } // inline picker: checkmark on the current device
                }
                .pickerStyle(.inline).labelsHidden()
            } label: {
                HStack {
                    Text(model.devices.first(where: { $0.uid == model.outputUID })?.name ?? "No output device")
                        .font(.system(size: 14)).foregroundStyle(Rack.ink).lineLimit(1)
                    Spacer()
                    Image(systemName: "chevron.down").font(.system(size: 11, weight: .bold)).foregroundStyle(Rack.brass)
                        .accessibilityHidden(true)
                }
                .padding(.horizontal, 12).frame(height: 32)
                .contentShape(Rectangle())
            }
            .menuStyle(.button).buttonStyle(.plain).menuIndicator(.hidden)
            .frame(maxWidth: 300)
            .modifier(RackWell())
            .help(tr("Follows the macOS sound output", "macOS 소리 출력 설정을 따라가요"))

            Button { model.refreshDevices() } label: { Image(systemName: "arrow.clockwise") }.accessibilityLabel("Refresh devices")
                .buttonStyle(RackButtonStyle(height: 32))
                .help("Refresh devices")
            if !model.running {
                Button("RECONNECT") { model.start() }.buttonStyle(RackButtonStyle(lit: true, height: 32))
            }
            Spacer(minLength: 8)
            LED(color: !model.running ? Rack.ledError : (model.bypassAll ? Rack.ledWarn : Rack.ledOn))
            Text(model.status).font(.system(size: 12)).foregroundStyle(Rack.inkDim).lineLimit(1)
        }
        .padding(.horizontal, 22).frame(height: 62)
        .overlay(alignment: .bottom) { Rectangle().fill(.black.opacity(0.35)).frame(height: 1) }
    }

    private var chainModule: some View {
        RackModule {
            VStack(spacing: 12) {
                Plaque(title: "Plug-in Chain") {
                    Text("System audio → top to bottom → Output").font(.system(size: 11)).foregroundStyle(Rack.inkDim)
                }
                ScrollView {
                    VStack(spacing: 8) {
                        ForEach(Array(model.slots.enumerated()), id: \.element.id) { i, slot in
                            SlotRow(index: i, slot: slot, count: model.slots.count)
                        }
                        Button { showBrowser = true } label: {
                            HStack(spacing: 8) {
                                Image(systemName: "plus").font(.system(size: 14, weight: .bold)).foregroundStyle(Rack.brass)
                                Text("Add Plug-in").font(.system(size: 13, weight: .semibold)).foregroundStyle(Rack.inkDim)
                            }
                            .frame(maxWidth: .infinity).frame(height: 44)
                            .background(RoundedRectangle(cornerRadius: 8)
                                .strokeBorder(Rack.inkDim.opacity(0.4), style: StrokeStyle(lineWidth: 1, dash: [4, 3])))
                            .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        if model.slots.isEmpty {
                            Text(tr("Add an effect to start. An empty chain passes the sound through unchanged.", "이펙트를 추가해 시작하세요. 체인이 비어 있으면 소리가 그대로 통과해요."))
                                .font(.system(size: 12)).foregroundStyle(Rack.inkDim).padding(.top, 6)
                        }
                    }
                    .padding(.horizontal, 2).padding(.bottom, 2)
                }
                .scrollIndicators(.automatic)
            }
        }
    }

    private var outputModule: some View {
        RackModule {
            VStack(spacing: 0) {
                Plaque(title: "Output", centered: true).padding(.top, 14)
                Text("Gain").font(.system(size: 13, weight: .bold)).padding(.top, 14).padding(.bottom, 8)
                BrassKnob(value: $model.masterGainDB, range: -24...12)
                Text(String(format: "%+.1f dB", model.masterGainDB)).font(.system(size: 13).monospacedDigit())
                    .padding(.top, 8)
                HStack(alignment: .top, spacing: 6) {
                    LevelMeter(title: "IN") { model.inMeter = $0 }.frame(width: 24)
                    LevelMeter(title: "OUT") { model.outMeter = $0 }.frame(width: 28)
                    MeterScale()
                }
                .padding(.horizontal, 12).padding(.vertical, 10)
                .frame(maxHeight: 260)
                .modifier(RackWell())
                .padding(.top, 18)
                Spacer(minLength: 0)
            }
        }
    }
}

struct SlotRow: View {
    @EnvironmentObject var model: RackModel
    let index: Int
    let slot: PluginSlot
    let count: Int
    @State private var dropTarget = false

    var body: some View {
        HStack(spacing: 10) {
            Image(systemName: "line.3.horizontal").font(.system(size: 13)).foregroundStyle(Rack.inkDim.opacity(0.7))
                .help("Drag to reorder")
            BrassBadge(text: "\(index + 1)", dim: slot.bypassed)
            VStack(alignment: .leading, spacing: 2) {
                Text(slot.name).font(.system(size: 15, weight: .semibold)).lineLimit(1)
                HStack(spacing: 6) {
                    FormatBadge(format: slot.format)
                    Text(slot.manufacturer).font(.system(size: 11.5)).foregroundStyle(Rack.inkDim).lineLimit(1)
                }
            }
            .opacity(slot.bypassed ? 0.5 : 1)
            Spacer(minLength: 8)
            SlotStatus(slot: slot, running: model.running && !model.bypassAll)
            Button("IN") { model.setBypass(slot, !slot.bypassed) }
                .buttonStyle(RackButtonStyle(lit: !slot.bypassed)).frame(width: 52)
                .help(slot.bypassed ? tr("Off — click to turn on", "꺼짐 — 눌러서 켜기") : tr("On — click to bypass this plug-in", "켜짐 — 눌러서 이 플러그인 바이패스"))
            Button("EDIT") { model.openEditor(slot) }.buttonStyle(RackButtonStyle())
            Button { model.move(slot, by: -1) } label: { Image(systemName: "chevron.up") }.accessibilityLabel("Move up")
                .buttonStyle(RackIconButtonStyle()).disabled(index == 0).opacity(index == 0 ? 0.35 : 1)
            Button { model.move(slot, by: 1) } label: { Image(systemName: "chevron.down") }.accessibilityLabel("Move down")
                .buttonStyle(RackIconButtonStyle()).disabled(index == count - 1).opacity(index == count - 1 ? 0.35 : 1)
            Button { model.remove(slot) } label: { Image(systemName: "xmark") }
                .buttonStyle(RackIconButtonStyle()).help("Remove from chain").accessibilityLabel("Remove from chain")
        }
        .padding(.horizontal, 12)
        .frame(height: 56)
        .background(
            RoundedRectangle(cornerRadius: 8)
                .fill(LinearGradient(colors: [Rack.rowTop, Rack.rowBottom], startPoint: .top, endPoint: .bottom))
                .overlay(RoundedRectangle(cornerRadius: 8).strokeBorder(dropTarget ? Rack.brass : Rack.edge, lineWidth: dropTarget ? 1.5 : 1))
                .overlay(RoundedRectangle(cornerRadius: 8).inset(by: 1).stroke(.white.opacity(0.14), lineWidth: 0.5)
                    .mask(LinearGradient(colors: [.white, .clear], startPoint: .top, endPoint: .center)))
                .shadow(color: .black.opacity(0.45), radius: 1, y: 1)
        )
        .contentShape(Rectangle())
        .onTapGesture(count: 2) { model.openEditor(slot) }
        .draggable(slot.id.uuidString) // drag & drop reordering
        .dropDestination(for: String.self) { items, _ in
            guard let id = items.first, let from = model.slots.firstIndex(where: { $0.id.uuidString == id }), from != index
            else { return false }
            model.moveSlots(from: IndexSet(integer: from), to: index > from ? index + 1 : index)
            return true
        } isTargeted: { dropTarget = $0 }
    }
}

/// Shows whether the plugin is really rendering (green), failing (red, with OSStatus), or idle.
struct SlotStatus: View {
    let slot: PluginSlot
    let running: Bool
    var body: some View {
        let (color, text, lit): (Color, String, Bool) = {
            if slot.bypassed { return (Rack.ledIdle, "Off", false) }
            if !running { return (Rack.ledIdle, "Idle", false) }
            if slot.lastStatus != noErr { return (Rack.ledError, "Error \(slot.lastStatus)", true) }
            if slot.renderCount > 0 { return (Rack.ledOn, "Active", true) }
            return (Rack.ledIdle, "Idle", false)
        }()
        HStack(spacing: 6) {
            LED(color: color, lit: lit).scaleEffect(0.9)
            Text(text).font(.system(size: 12).monospacedDigit()).foregroundStyle(Rack.inkDim)
        }
        .frame(width: 84, alignment: .leading)
        .help("Renders \(slot.renderCount) · Errors \(slot.errorCount)")
    }
}

struct FormatBadge: View {
    let format: String
    var body: some View {
        Text(format)
            .font(.system(size: 10, weight: .bold))
            .padding(.horizontal, 5).padding(.vertical, 1)
            .foregroundStyle(Rack.brass)
            .overlay(RoundedRectangle(cornerRadius: 3).strokeBorder(Rack.brass, lineWidth: 1))
    }
}

struct PluginBrowser: View {
    @EnvironmentObject var model: RackModel
    @Binding var isPresented: Bool
    @State private var query = ""
    @State private var selection: AvailablePlugin.ID?
    @AppStorage("browserFormat") private var formatFilter = "All"

    var filtered: [AvailablePlugin] {
        let q = query.trimmingCharacters(in: .whitespaces).lowercased()
        return model.available.filter { p in
            !["AU", "VST3"].contains(formatFilter) || p.format == formatFilter &&
            (q.isEmpty || "\(p.manufacturer) \(p.name)".lowercased().contains(q))
        }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text("Effects").font(.headline)
                Picker("", selection: $formatFilter) {
                    Text("All").tag("All")
                    Text("AU (\(model.auPlugins.count))").tag("AU")
                    if RackModel.vst3Supported { Text("VST3 (\(model.vst3Plugins.count))").tag("VST3") }
                }
                .pickerStyle(.segmented).labelsHidden().frame(width: 260)
                Spacer()
                TextField("Search", text: $query).textFieldStyle(.roundedBorder).frame(width: 220)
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
                    Text(tr("Double-click to add.", "두 번 클릭하면 추가돼요.")).font(.caption).foregroundStyle(.secondary)
                }
                if RackModel.vst3Supported {
                    Button("Rescan VST3") { Task { await model.scanVST3(force: true) } }
                        .buttonStyle(.link).font(.caption)
                        .disabled(model.vst3ScanStatus?.hasPrefix("Scanning VST3") == true)
                }
                Spacer()
                Button("Cancel") { isPresented = false }.keyboardShortcut(.cancelAction)
                Button("Add") {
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

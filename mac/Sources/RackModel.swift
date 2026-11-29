import AVFoundation
import AppKit
import CoreAudioKit
import SwiftUI

struct AvailablePlugin: Identifiable, Hashable {
    let id: String
    let name: String
    let manufacturer: String
    let format: String            // "AU" or "VST3"
    let desc: AudioComponentDescription?
    let vst3Path: String?
    let vst3CID: String?

    static func == (a: Self, b: Self) -> Bool { a.id == b.id }
    func hash(into h: inout Hasher) { h.combine(id) }
}

/// Keeps a VST3 editor window and its plugin view in sync.
final class VST3EditorHost: NSObject {
    weak var window: NSWindow?
    var applyingPluginSize = false
}

@MainActor
final class RackModel: ObservableObject {
    @Published var devices: [OutputDevice] = []
    @Published var outputUID: String = ""
    @Published var running = false
    @Published var status = "Audio not connected"
    @Published var errorMessage: String?
    @Published var slots: [PluginSlot] = []
    @Published var auPlugins: [AvailablePlugin] = []
    @Published var vst3Plugins: [AvailablePlugin] = []
    @Published var vst3ScanStatus: String?
    weak var inMeter: LevelMeterNSView?
    weak var outMeter: LevelMeterNSView?
    private var inLevel: Float = 0, outLevel: Float = 0
    private var lastStatusKey = ""
    @Published var bypassAll = false {
        didSet { engine.bypassAll = bypassAll; updateStatus() }
    }
    @Published var masterGainDB: Double = 0 {
        didSet { engine.masterGain = Float(pow(10, masterGainDB / 20)) }
    }

    var available: [AvailablePlugin] {
        (auPlugins + vst3Plugins).sorted { ($0.manufacturer.lowercased(), $0.name.lowercased(), $0.format) < ($1.manufacturer.lowercased(), $1.name.lowercased(), $1.format) }
    }

    let engine = SystemAudioEngine()
    private var windows: [UUID: NSWindow] = [:]
    private var editorHosts: [UUID: VST3EditorHost] = [:]
    private var meterTimer: Timer?
    private let chainKey = "savedChain.v2"
    private let deviceKey = "outputUID"

    init() {
        refreshDevices()
        observeSystemOutput()
        scanAU()
        if Self.vst3Supported { loadVST3Cache() }
        // 60 Hz host idle (VST3 parameter feedback + any messages not yet delivered), 30 Hz meters,
        // ~4 Hz plugin status rows. Added in .common mode so it keeps running while a menu or window drag is tracking.
        let timer = Timer(timeInterval: 1.0 / 60, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.tick() }
        }
        RunLoop.main.add(timer, forMode: .common)
        meterTimer = timer
        // processing is on from launch; BYPASS turns it off. PR_NO_AUDIO=1 (test hook): UI only, no system audio tap,
        // so a screenshot copy can run next to the real app without the two capturing each other.
        if ProcessInfo.processInfo.environment["PR_NO_AUDIO"] == nil { start() }
        restoreChain()
        if let spec = ProcessInfo.processInfo.environment["PR_ADD_VST3"] { // test hook: "<bundle path>|<cid>"
            let parts = spec.split(separator: "|").map(String.init)
            if parts.count == 2 {
                DispatchQueue.main.asyncAfter(deadline: .now() + 2) { [weak self] in
                    self?.add(AvailablePlugin(id: "vst3:\(parts[1])", name: "test", manufacturer: "", format: "VST3",
                                              desc: nil, vst3Path: parts[0], vst3CID: parts[1]))
                }
            }
        }
        if var dir = ProcessInfo.processInfo.environment["PR_SNAPSHOT_DIR"] { // test hook: PNG of each window after 20 s
            if dir == "tmp" { dir = NSTemporaryDirectory() } // sandboxed builds can only write into their container
            if let size = ProcessInfo.processInfo.environment["PR_SNAPSHOT_SIZE"]?.split(separator: "x").compactMap({ Double($0) }),
               size.count == 2 { // e.g. "1040x700": main window content size for the shot
                DispatchQueue.main.asyncAfter(deadline: .now() + 15) {
                    NSApp.windows.first { $0.isVisible && $0.styleMask.contains(.titled) }?.setContentSize(NSSize(width: size[0], height: size[1]))
                }
            }
            DispatchQueue.main.asyncAfter(deadline: .now() + 20) { [weak self] in
                guard let self else { return }
                FileHandle.standardError.write("[snap] slots=\(self.slots.count) windows=\(self.windows.count)\n".data(using: .utf8)!)
                func snap(_ v: NSView, _ name: String) {
                    // Always 2x (App Store screenshots), whatever the display's scale.
                    guard let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: Int(v.bounds.width * 2),
                                                     pixelsHigh: Int(v.bounds.height * 2), bitsPerSample: 8, samplesPerPixel: 4,
                                                     hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB,
                                                     bytesPerRow: 0, bitsPerPixel: 0) else { return }
                    rep.size = v.bounds.size
                    v.cacheDisplay(in: v.bounds, to: rep)
                    let url = URL(fileURLWithPath: dir).appendingPathComponent(name.replacingOccurrences(of: " ", with: "_") + ".png")
                    try? rep.representation(using: .png, properties: [:])?.write(to: url)
                    FileHandle.standardError.write("[snap] \(url.path) \(Int(v.bounds.width))x\(Int(v.bounds.height))\n".data(using: .utf8)!)
                }
                for s in self.slots {
                    if let v = self.windows[s.id]?.contentView { snap(v, s.name) }
                }
                let editors = Set(self.windows.values.map { ObjectIdentifier($0) })
                for w in NSApp.windows where w.isVisible && !editors.contains(ObjectIdentifier(w)) {
                    if let v = w.contentView?.superview ?? w.contentView { snap(v, "main-window") } // superview: include the title bar
                }
            }
        }
        if let which = ProcessInfo.processInfo.environment["PR_OPEN_EDITORS"] { // test hook ("1" = all, else name filter)
            DispatchQueue.main.asyncAfter(deadline: .now() + 10) { [weak self] in
                self?.slots.filter { which == "1" || $0.name.contains(which) }.forEach { self?.openEditor($0) }
            }
        }
        if Self.vst3Supported { Task { await scanVST3() } }
    }

    private func decay(_ old: Float, _ new: Float) -> Float { max(new, old * 0.72) }

    private var tickCount = 0
    private let noMeters = ProcessInfo.processInfo.environment["PR_NO_METERS"] != nil // A/B test hook
    private let debug = ProcessInfo.processInfo.environment["PR_VST3_DEBUG"] != nil
    private var lastCallbacks = 0
    private var lastDraws: [Int: UInt64] = [:]
    private var lastTick = CACurrentMediaTime(), maxGap = 0.0, statsStart = CACurrentMediaTime(), statTicks = 0

    private let noTick = ProcessInfo.processInfo.environment["PR_NO_TICK"] != nil // A/B test hook

    private func tick() {
        tickCount += 1
        if noTick && tickCount > 60 * 12 {
            // Test: after setup, stop all host UI work and hide the main window; log stats from a cheap 5 s timer.
            meterTimer?.invalidate()
            NSApp.windows.first { $0.title == rackProductName }?.orderOut(nil)
            Timer.scheduledTimer(withTimeInterval: 5, repeats: true) { [weak self] _ in
                MainActor.assumeIsolated { self?.debugStatsNow() }
            }
            return
        }
        for s in slots { if let v = s.vst { vst3_idle(v) } }
        if tickCount % 2 == 0 {
            inLevel = decay(inLevel, engine.inPeak)
            outLevel = decay(outLevel, engine.outPeak)
            if !noMeters {
                inMeter?.level = inLevel
                outMeter?.level = outLevel
            }
        }
        if tickCount % 15 == 0 { // per-plugin status rows: only re-render SwiftUI when something visible changed
            let key = slots.map { "\($0.bypassed)\($0.lastStatus)\($0.renderCount > 0)" }.joined(separator: ",")
            if key != lastStatusKey { lastStatusKey = key; objectWillChange.send() }
        }
        if debug { debugStats() }
    }

    /// With PR_VST3_DEBUG: every 5 s, print host tick rate / worst main-thread stall and each VST3's message rates.
    private func debugStatsNow() { statTicks = 0; maxGap = 0; lastTick = CACurrentMediaTime(); forceStats = true; debugStats() }
    private var forceStats = false

    private func debugStats() {
        let now = CACurrentMediaTime()
        maxGap = max(maxGap, now - lastTick)
        lastTick = now
        statTicks += 1
        let elapsed = now - statsStart
        guard elapsed >= 5 || forceStats else { return }
        forceStats = false
        let cb = engine.callbackCount
        let bufFrames = (try? getScalar(engine.aggregateDeviceID, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, UInt32(0))) ?? 0
        var out = "[app] status: \(status)\n" + String(format: "[app] input peak %.1f dBFS | ", 20 * log10(max(engine.inPeak, 1e-6))) + String(format: "host idle %.1f ticks/s, worst gap %.1f ms | audio %.1f callbacks/s, %d frames/callback (device buffer %u) @ %.0f Hz\n",
                         Double(statTicks) / elapsed, maxGap * 1000, Double(cb - lastCallbacks) / elapsed, engine.lastFrames, bufFrames, engine.sampleRate)
        lastCallbacks = cb
        let hb = engine.intervalBuckets
        out += "  audio callback intervals (ms) <2:\(hb[0]) 2-5:\(hb[1]) 5-9:\(hb[2]) 9-13:\(hb[3]) 13-20:\(hb[4]) 20-40:\(hb[5]) >=40:\(hb[6])  max \(String(format: "%.1f", engine.maxIntervalMs))\n"
        engine.intervalBuckets = [Int](repeating: 0, count: 7)
        engine.maxIntervalMs = 0
        for s in slots {
            guard let w = windows[s.id] else { continue }
            let d = pr_window_draws(w.windowNumber)
            let prev = lastDraws[w.windowNumber] ?? 0
            lastDraws[w.windowNumber] = d
            var area = 0.0, gap = 0.0
            let frames = pr_window_frames(w.windowNumber, &area, &gap)
            out += String(format: "  %-28@ frames %5.1f/s  drawRect calls %5.1f/s  avg dirty area %3.0f%%  worst frame gap %4.0f ms  (%@, %@)\n",
                          s.name as NSString, Double(frames) / elapsed, Double(d - prev) / elapsed, area * 100, gap,
                          w.isOnActiveSpace && w.occlusionState.contains(.visible) ? "visible" : "occluded" as NSString,
                          NSApp.isActive ? "app active" : "app inactive" as NSString)
        }
        for s in slots {
            guard let v = s.vst else { continue }
            var buf = [CChar](repeating: 0, count: 8192)
            _ = vst3_debug_stats(v, elapsed, &buf, 8192)
            out += "  \(s.name):\n" + String(cString: buf)
        }
        FileHandle.standardError.write(out.data(using: .utf8)!)
        statsStart = now; statTicks = 0; maxGap = 0
    }

    // MARK: Devices / engine

    /// Output follows the macOS default output device, both ways:
    /// - the system default changes (Sound menu, System Settings, headphones plugged/unplugged) -> PluginRack follows;
    /// - the user picks a device in PluginRack -> it becomes the system default too.
    func refreshDevices() {
        devices = CA.outputDevices()
        outputUID = systemDefaultUID() ?? devices.first?.uid ?? ""
    }

    private func systemDefaultUID() -> String? {
        guard let def = try? CA.defaultOutputDevice() else { return nil }
        return devices.first(where: { $0.id == def })?.uid ?? getString(def, kAudioDevicePropertyDeviceUID)
    }

    private func observeSystemOutput() {
        CA.observeSystem(kAudioHardwarePropertyDefaultOutputDevice) { [weak self] in
            MainActor.assumeIsolated { self?.systemDefaultChanged() }
        }
        CA.observeSystem(kAudioHardwarePropertyDevices) { [weak self] in
            MainActor.assumeIsolated {
                guard let self else { return }
                self.devices = CA.outputDevices()
                // If our device disappeared, macOS also moves the default; systemDefaultChanged handles that.
            }
        }
    }

    private func systemDefaultChanged() {
        devices = CA.outputDevices()
        guard let uid = systemDefaultUID(), uid != outputUID else { return }
        outputUID = uid
        start()
    }

    /// Called from the output picker.
    func selectOutput(_ uid: String) {
        guard uid != outputUID, let dev = devices.first(where: { $0.uid == uid }) else { return }
        outputUID = uid
        do { try CA.setDefaultOutputDevice(dev.id) } // listener then sees it already matches
        catch { errorMessage = tr("Couldn't change the system output: ", "시스템 출력을 바꾸지 못했어요: ") + "\(error)" }
        start()
    }

    func toggleBypass() { bypassAll.toggle() }

    /// Orderly teardown before the process exits: plugins (notably JUCE ones) must be disposed while the app is
    /// still intact, otherwise their background timer threads crash during exit.
    func shutdown() {
        saveChain()
        meterTimer?.invalidate()
        engine.stop()
        engine.setChain([])
        for (_, w) in windows { w.close() }
        windows.removeAll()
        editorHosts.removeAll()
        slots.removeAll() // PluginSlot.deinit uninitializes / unloads each plugin
        RunLoop.main.run(until: Date().addingTimeInterval(0.2)) // let plugins finish main-thread cleanup
    }

    private func updateStatus() {
        guard running else { status = "Audio not connected"; return }
        let name = devices.first { $0.uid == outputUID }?.name ?? "?"
        status = "\(bypassAll ? "Bypassed" : "Active") · \(name) · \(Int(engine.sampleRate)) Hz"
    }

    func start() {
        guard !outputUID.isEmpty else { errorMessage = tr("No output device", "출력 장치가 없어요"); return }
        do {
            engine.setChain(slots)
            try engine.start(outputUID: outputUID)
            running = true
            updateStatus()
            errorMessage = engine.prepareErrors.isEmpty ? nil : engine.prepareErrors.joined(separator: "\n")
        } catch {
            running = false
            updateStatus()
            errorMessage = tr("Couldn't connect audio: ", "오디오를 연결하지 못했어요: ") + "\(error)"
        }
    }

    func stop() {
        engine.stop()
        running = false
        updateStatus()
    }


    // MARK: AU scan

    func scanAU() {
        let mgr = AVAudioUnitComponentManager.shared()
        var list: [AvailablePlugin] = []
        for type in [kAudioUnitType_Effect, kAudioUnitType_MusicEffect] {
            var d = AudioComponentDescription()
            d.componentType = type
            for c in mgr.components(matching: d) {
                let cd = c.audioComponentDescription
                let id = "au:\(cd.componentType)-\(cd.componentSubType)-\(cd.componentManufacturer)"
                list.append(AvailablePlugin(id: id, name: c.name, manufacturer: c.manufacturerName, format: "AU",
                                            desc: cd, vst3Path: nil, vst3CID: nil))
            }
        }
        var seen = Set<String>()
        auPlugins = list.filter { seen.insert($0.id).inserted }
    }

    // MARK: VST3 scan (out-of-process, cached by bundle mtime)

    private struct CachedClass: Codable { let cid, name, vendor, subCategories: String }
    private struct CacheEntry: Codable { let mtime: Double; let classes: [CachedClass]; let error: String? }
    private var vst3Cache: [String: CacheEntry] = [:]

    private var cacheURL: URL {
        let dir = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("PluginRack", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir.appendingPathComponent("vst3cache.json")
    }

    private func loadVST3Cache() {
        if let data = try? Data(contentsOf: cacheURL),
           let c = try? JSONDecoder().decode([String: CacheEntry].self, from: data) {
            vst3Cache = c
        }
        rebuildVST3List()
    }

    private func saveVST3Cache() {
        if let data = try? JSONEncoder().encode(vst3Cache) { try? data.write(to: cacheURL) }
    }

    nonisolated private static func findBundles() -> [String] {
        let roots = ["/Library/Audio/Plug-Ins/VST3",
                     (realHomeDirectory as NSString).appendingPathComponent("Library/Audio/Plug-Ins/VST3")]
        var out: [String] = []
        for root in roots {
            guard let e = FileManager.default.enumerator(atPath: root) else { continue }
            while let rel = e.nextObject() as? String {
                if rel.hasSuffix(".vst3") {
                    out.append((root as NSString).appendingPathComponent(rel))
                    e.skipDescendants()
                }
            }
        }
        return out
    }

    /// Running in the App Sandbox (Mac App Store build). AUs are then loaded out of process (as in GarageBand),
    /// which keeps copy-protected (iLok/PACE) plugins working; VST3 bundles would have to load inside the sandbox,
    /// where those plugins fail, so the store build offers AU only.
    nonisolated static let sandboxed = ProcessInfo.processInfo.environment["APP_SANDBOX_CONTAINER_ID"] != nil
    nonisolated static var vst3Supported: Bool { !sandboxed }

    /// The user's real home folder. Inside the App Sandbox NSHomeDirectory() is the app's container.
    nonisolated static var realHomeDirectory: String {
        if let pw = getpwuid(getuid()), let dir = pw.pointee.pw_dir { return String(cString: dir) }
        return NSHomeDirectory()
    }

    nonisolated private static func mtime(_ path: String) -> Double {
        let attrs = try? FileManager.default.attributesOfItem(atPath: path)
        return (attrs?[.modificationDate] as? Date)?.timeIntervalSince1970 ?? 0
    }

    /// Runs `vst3scan <bundle>` with a timeout; a crashing or hanging plugin only fails its own entry.
    nonisolated private static func runScanner(_ bundle: String) -> CacheEntry {
        let m = mtime(bundle)
        let scanner = Bundle.main.executableURL!.deletingLastPathComponent().appendingPathComponent("vst3scan")
        let proc = Process()
        proc.executableURL = scanner
        proc.arguments = [bundle]
        let out = Pipe(), err = Pipe()
        proc.standardOutput = out
        proc.standardError = err
        do { try proc.run() } catch { return CacheEntry(mtime: m, classes: [], error: "scanner: \(error)") }
        // Read stdout while waiting, so a big class list can't fill the pipe and stall the scanner.
        let collected = NSMutableData()
        let lock = NSLock()
        out.fileHandleForReading.readabilityHandler = { h in
            let chunk = h.availableData
            lock.lock(); collected.append(chunk); lock.unlock()
        }
        let deadline = Date().addingTimeInterval(120)
        while proc.isRunning && Date() < deadline { usleep(20_000) }
        out.fileHandleForReading.readabilityHandler = nil
        // mtime 0 = not trusted, so a timed-out bundle is retried on the next launch.
        if proc.isRunning { proc.terminate(); return CacheEntry(mtime: 0, classes: [], error: "timeout") }
        let rest = out.fileHandleForReading.readDataToEndOfFile()
        lock.lock(); collected.append(rest); lock.unlock()
        let data = collected as Data
        if proc.terminationStatus != 0 {
            let e = String(data: err.fileHandleForReading.readDataToEndOfFile(), encoding: .utf8) ?? ""
            let line = e.split(separator: "\n").last(where: { $0.hasPrefix("error:") }).map(String.init)
            return CacheEntry(mtime: m, classes: [], error: line ?? "exit \(proc.terminationStatus)")
        }
        let classes = (try? JSONDecoder().decode([CachedClass].self, from: data)) ?? []
        return CacheEntry(mtime: m, classes: classes, error: nil)
    }

    func scanVST3(force: Bool = false) async {
        guard Self.vst3Supported else { return }
        let bundles = await Task.detached { Self.findBundles() }.value
        let todo = bundles.filter { force || vst3Cache[$0]?.mtime != Self.mtime($0) }
        // Forget bundles that were uninstalled.
        vst3Cache = vst3Cache.filter { bundles.contains($0.key) }
        guard !todo.isEmpty else { rebuildVST3List(); vst3ScanStatus = nil; return }

        var done = 0
        vst3ScanStatus = "Scanning VST3 0/\(todo.count)"
        await withTaskGroup(of: (String, CacheEntry).self) { group in
            var it = todo.makeIterator()
            for _ in 0..<4 { if let b = it.next() { group.addTask { (b, Self.runScanner(b)) } } }
            for await (b, entry) in group {
                vst3Cache[b] = entry
                done += 1
                vst3ScanStatus = "Scanning VST3 \(done)/\(todo.count)"
                if done % 10 == 0 { rebuildVST3List() }
                if let n = it.next() { group.addTask { (n, Self.runScanner(n)) } }
            }
        }
        saveVST3Cache()
        rebuildVST3List()
        let failed = vst3Cache.values.filter { $0.error != nil }.count
        vst3ScanStatus = failed > 0 ? "VST3 scan done · \(failed) bundle(s) failed to load" : nil
    }

    private func rebuildVST3List() {
        // The same class ID can live in several bundles (e.g. multiple WaveShell versions): keep the newest bundle.
        var byCID: [String: AvailablePlugin] = [:]
        for (path, entry) in vst3Cache {
            for c in entry.classes {
                let p = AvailablePlugin(id: "vst3:\(c.cid)", name: c.name, manufacturer: c.vendor, format: "VST3",
                                        desc: nil, vst3Path: path, vst3CID: c.cid)
                if let old = byCID[c.cid], old.vst3Path!.compare(path, options: .numeric) == .orderedDescending { continue }
                byCID[c.cid] = p
            }
        }
        vst3Plugins = Array(byCID.values)
    }

    // MARK: Chain editing

    func add(_ p: AvailablePlugin, state: Data? = nil, bypassed: Bool = false, done: (() -> Void)? = nil) {
        if p.format == "VST3" {
            guard Self.vst3Supported else { done?(); return }
            addVST3(p, state: state, bypassed: bypassed)
            done?()
            return
        }
        guard let desc = p.desc else { return }
        AVAudioUnit.instantiate(with: desc, options: Self.sandboxed ? .loadOutOfProcess : []) { [weak self] unit, err in
            DispatchQueue.main.async {
                defer { done?() }
                guard let self else { return }
                guard let unit else {
                    self.errorMessage = "\(p.name)" + tr(" failed to load: ", " 불러오기 실패: ") + (err?.localizedDescription ?? "unknown")
                    return
                }
                if let state,
                   let st = try? PropertyListSerialization.propertyList(from: state, format: nil) as? [String: Any] {
                    unit.auAudioUnit.fullState = st
                }
                let slot = PluginSlot(name: p.name, manufacturer: p.manufacturer, component: desc, avUnit: unit)
                self.insert(slot, bypassed: bypassed)
            }
        }
    }

    private func addVST3(_ p: AvailablePlugin, state: Data?, bypassed: Bool) {
        guard let path = p.vst3Path, let cid = p.vst3CID else { return }
        var err = [CChar](repeating: 0, count: 512)
        guard let h = vst3_load(path, cid, &err, Int32(err.count)) else {
            errorMessage = "\(p.name)" + tr(" failed to load: ", " 불러오기 실패: ") + String(cString: err)
            return
        }
        if let state {
            state.withUnsafeBytes { _ = vst3_set_state(h, $0.baseAddress, Int32(state.count)) }
        }
        let slot = PluginSlot(name: p.name, manufacturer: p.manufacturer, vst3Path: path, cid: cid, handle: h)
        insert(slot, bypassed: bypassed)
    }

    private func insert(_ slot: PluginSlot, bypassed: Bool) {
        slot.bypassed = bypassed
        do {
            try slot.prepare(sampleRate: engine.sampleRate, maxFrames: engine.blockSize)
        } catch {
            errorMessage = error.localizedDescription
            return
        }
        slots.append(slot)
        commit()
    }

    func remove(_ slot: PluginSlot) {
        windows[slot.id]?.close()
        windows[slot.id] = nil
        slots.removeAll { $0.id == slot.id }
        commit()
    }

    /// Drag & drop reordering from the list.
    func moveSlots(from offsets: IndexSet, to destination: Int) {
        slots.move(fromOffsets: offsets, toOffset: destination)
        commit()
    }

    func move(_ slot: PluginSlot, by delta: Int) {
        guard let i = slots.firstIndex(where: { $0.id == slot.id }) else { return }
        let j = i + delta
        guard slots.indices.contains(j) else { return }
        slots.swapAt(i, j)
        commit()
    }

    func setBypass(_ slot: PluginSlot, _ on: Bool) {
        slot.bypassed = on
        objectWillChange.send()
        saveChain()
    }

    private func commit() {
        engine.setChain(slots)
        saveChain()
    }

    // MARK: Plugin UI

    func openEditor(_ slot: PluginSlot) {
        if let w = windows[slot.id] { w.makeKeyAndOrderFront(nil); return }
        if slot.vst != nil { openVST3Editor(slot); return }
        guard let au = slot.au, let avUnit = slot.avUnit else { return }
        // AUv2 plugins: create the view from the plugin's Cocoa UI factory. AUAudioUnit.requestViewController hands
        // out a view only once per instance for v2 plugins, so a reopened editor came back as the generic view.
        // Sandboxed (Mac App Store) builds run AUs out of process; their views come through requestViewController.
        if !Self.sandboxed, let view = auCocoaView(avUnit.audioUnit) {
            let c = NSViewController()
            c.view = view
            presentAUEditor(slot, controller: c)
            return
        }
        au.requestViewController { [weak self] vc in
            DispatchQueue.main.async {
                guard let self else { return }
                let controller: NSViewController
                if let vc {
                    controller = vc
                } else {
                    let generic = AUGenericView(audioUnit: avUnit.audioUnit)
                    generic.showsExpertParameters = true
                    let c = NSViewController()
                    c.view = generic
                    controller = c
                }
                self.presentAUEditor(slot, controller: controller)
            }
        }
    }

    private func presentAUEditor(_ slot: PluginSlot, controller: NSViewController) {
        if let w = windows[slot.id] { w.makeKeyAndOrderFront(nil); return }
        var size = controller.preferredContentSize
        if size.width < 10 || size.height < 10 { size = controller.view.frame.size }
        if size.width < 10 || size.height < 10 { size = NSSize(width: 600, height: 400) }
        let w = makeWindow(for: slot, size: size, resizable: true)
        w.contentViewController = controller
        w.setContentSize(size)
        w.center()
        w.makeKeyAndOrderFront(nil)
        if debug {
            DispatchQueue.main.asyncAfter(deadline: .now() + 1) { // let the plugin build its view tree
                pr_install_draw_counter(Unmanaged.passUnretained(controller.view).toOpaque())
            }
        }
    }

    /// The editor view of an AUv2 plugin, made by its Cocoa UI factory (kAudioUnitProperty_CocoaUI). nil for
    /// plugins without one (AUv3 extensions, or AUv2 with only a generic interface).
    private func auCocoaView(_ unit: AudioUnit) -> NSView? {
        var size: UInt32 = 0
        var writable: DarwinBoolean = false
        guard AudioUnitGetPropertyInfo(unit, kAudioUnitProperty_CocoaUI, kAudioUnitScope_Global, 0, &size, &writable) == noErr,
              size >= UInt32(MemoryLayout<AudioUnitCocoaViewInfo>.size) else { return nil }
        let raw = UnsafeMutableRawPointer.allocate(byteCount: Int(size), alignment: 16)
        defer { raw.deallocate() }
        guard AudioUnitGetProperty(unit, kAudioUnitProperty_CocoaUI, kAudioUnitScope_Global, 0, raw, &size) == noErr else { return nil }
        let info = raw.assumingMemoryBound(to: AudioUnitCocoaViewInfo.self).pointee
        let url = info.mCocoaAUViewBundleLocation.takeRetainedValue() as URL
        let className = info.mCocoaAUViewClass.takeRetainedValue() as String
        // further class names (rare) are owned by us too
        let extra = (Int(size) - MemoryLayout<AudioUnitCocoaViewInfo>.size) / MemoryLayout<Unmanaged<CFString>>.size
        if extra > 0 {
            let names = (raw + MemoryLayout<AudioUnitCocoaViewInfo>.size).assumingMemoryBound(to: Unmanaged<CFString>.self)
            for i in 0..<extra { names[i].release() }
        }
        guard let bundle = Bundle(url: url), bundle.load(),
              let factoryClass = bundle.classNamed(className) as? NSObject.Type else { return nil }
        let factory = factoryClass.init()
        let sel = NSSelectorFromString("uiViewForAudioUnit:withSize:")
        guard factory.responds(to: sel) else { return nil }
        typealias Make = @convention(c) (AnyObject, Selector, AudioUnit, NSSize) -> Unmanaged<NSView>?
        let make = unsafeBitCast(factory.method(for: sel), to: Make.self)
        return make(factory, sel, unit, NSSize(width: 800, height: 600))?.takeUnretainedValue()
    }

    private func makeWindow(for slot: PluginSlot, size: NSSize, resizable: Bool) -> NSWindow {
        var style: NSWindow.StyleMask = [.titled, .closable, .miniaturizable]
        if resizable { style.insert(.resizable) }
        let w = NSWindow(contentRect: NSRect(origin: .zero, size: size), styleMask: style, backing: .buffered, defer: false)
        if ProcessInfo.processInfo.environment["PR_FLOAT_EDITORS"] != nil { w.level = .floating } // test hook: visible while inactive
        w.title = "\(slot.name) — \(slot.manufacturer) [\(slot.format)]"
        w.isReleasedWhenClosed = false
        windows[slot.id] = w
        NotificationCenter.default.addObserver(forName: NSWindow.willCloseNotification, object: w, queue: .main) { [weak self] _ in
            MainActor.assumeIsolated {
                if let v = slot.vst { vst3_editor_close(v) }
                self?.windows[slot.id] = nil
                self?.editorHosts[slot.id] = nil
                self?.saveChain()
            }
        }
        return w
    }

    private func openVST3Editor(_ slot: PluginSlot) {
        guard let v = slot.vst else { return }
        let host = VST3EditorHost()
        var w = 0.0, h = 0.0
        var resizable: Int32 = 0
        let ctx = Unmanaged.passUnretained(host).toOpaque()
        let st = vst3_editor_create(v, &w, &h, &resizable, { ctx, w, h in
            guard let ctx else { return }
            let host = Unmanaged<VST3EditorHost>.fromOpaque(ctx).takeUnretainedValue()
            host.applyingPluginSize = true
            host.window?.setContentSize(NSSize(width: w, height: h))
            host.applyingPluginSize = false
        }, ctx)
        guard st == 0 else {
            errorMessage = "\(slot.name)" + tr(" has no editor", "에는 편집 화면이 없어요") + " (\(st))"
            return
        }
        let size = NSSize(width: w, height: h)
        let win = makeWindow(for: slot, size: size, resizable: resizable != 0)
        let view = NSView(frame: NSRect(origin: .zero, size: size))
        win.contentView = view
        host.window = win
        editorHosts[slot.id] = host
        win.center()
        win.makeKeyAndOrderFront(nil)
        if vst3_editor_attach(v, Unmanaged.passUnretained(view).toOpaque()) != 0 {
            errorMessage = "\(slot.name)" + tr(": couldn't open the editor", ": 편집 화면을 열지 못했어요")
            win.close()
            return
        }
        if debug {
            DispatchQueue.main.asyncAfter(deadline: .now() + 1) {
                pr_install_draw_counter(Unmanaged.passUnretained(view).toOpaque())
            }
        }
        if resizable != 0 {
            NotificationCenter.default.addObserver(forName: NSWindow.didResizeNotification, object: win, queue: .main) { _ in
                MainActor.assumeIsolated {
                    guard !host.applyingPluginSize, let s = win.contentView?.frame.size else { return }
                    vst3_editor_set_size(v, s.width, s.height)
                }
            }
        }
    }

    // MARK: Persistence (plugin list + full plugin state)

    private func stateData(_ s: PluginSlot) -> Data? {
        if let v = s.vst {
            var ptr: UnsafeMutableRawPointer?
            var len: Int32 = 0
            guard vst3_get_state(v, &ptr, &len) == 0, let ptr else { return nil }
            defer { free(ptr) }
            return Data(bytes: ptr, count: Int(len))
        }
        guard let st = s.au?.fullState else { return nil }
        return try? PropertyListSerialization.data(fromPropertyList: st, format: .binary, options: 0)
    }

    /// True while the saved chain is being loaded at launch. Saving then would overwrite the stored chain
    /// with only the plugins loaded so far (this is how a quick quit used to drop plugins).
    private var restoring = false
    /// Saved entries that couldn't be loaded this session (plugin missing or failed). Kept so they aren't lost.
    private var unrestored: [[String: Any]] = []

    func saveChain() {
        guard !restoring else { return }
        let items: [[String: Any]] = slots.map { s in
            var d: [String: Any] = ["format": s.format, "bypassed": s.bypassed]
            if let c = s.component {
                d["type"] = c.componentType
                d["subtype"] = c.componentSubType
                d["manu"] = c.componentManufacturer
            }
            if let p = s.vst3Path, let cid = s.vst3CID {
                d["path"] = p
                d["cid"] = cid
                d["name"] = s.name
                d["vendor"] = s.manufacturer
            }
            if let st = stateData(s) { d["state"] = st }
            return d
        }
        UserDefaults.standard.set(items + unrestored, forKey: chainKey)
    }

    private func restoreChain() {
        var items = UserDefaults.standard.array(forKey: chainKey) as? [[String: Any]]
        if items == nil, let old = UserDefaults.standard.array(forKey: "savedChain.v1") as? [[String: Any]] {
            items = old // v1 was AU-only
        }
        guard let items, !items.isEmpty else { return }
        restoring = true
        var queue: [(AvailablePlugin, Data?, Bool, [String: Any])] = []
        for item in items {
            if let (p, state, byp) = resolve(item) { queue.append((p, state, byp, item)) } else { unrestored.append(item) }
        }
        // Load one at a time so the order is preserved.
        func next() {
            guard !queue.isEmpty else {
                restoring = false
                if !unrestored.isEmpty {
                    errorMessage = tr("Couldn't load \(unrestored.count) saved plug-in(s); they stay in the saved chain", "저장된 플러그인 \(unrestored.count)개를 불러오지 못했어요. 저장된 체인에는 그대로 남아 있어요")
                }
                saveChain()
                return
            }
            let (p, state, byp, raw) = queue.removeFirst()
            let before = slots.count
            add(p, state: state, bypassed: byp) { [weak self] in
                guard let self else { return }
                if self.slots.count == before { self.unrestored.append(raw) }
                next()
            }
        }
        next()
    }

    private func resolve(_ item: [String: Any]) -> (AvailablePlugin, Data?, Bool)? {
        do {
            let byp = item["bypassed"] as? Bool ?? false
            let state = item["state"] as? Data
            if (item["format"] as? String) == "VST3" {
                guard let path = item["path"] as? String, let cid = item["cid"] as? String else { return nil }
                let p = AvailablePlugin(id: "vst3:\(cid)", name: item["name"] as? String ?? "VST3",
                                        manufacturer: item["vendor"] as? String ?? "", format: "VST3",
                                        desc: nil, vst3Path: path, vst3CID: cid)
                return (p, state, byp)
            }
            guard let t = item["type"] as? UInt32, let st = item["subtype"] as? UInt32, let m = item["manu"] as? UInt32,
                  let p = auPlugins.first(where: { $0.desc?.componentType == t && $0.desc?.componentSubType == st && $0.desc?.componentManufacturer == m })
            else { return nil }
            return (p, state, byp)
        }
    }
}

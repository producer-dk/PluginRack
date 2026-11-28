// Offline check: does each AU actually change the signal through the app's own render path?
// Usage: chaintest [type subtype manu]...   (four-char codes; defaults to a few built-ins)
//        chaintest vst3 <bundle.vst3> <cid> [<bundle> <cid>]...
import AVFoundation
import AppKit
import CoreAudioKit
import Foundation

func fourCC(_ s: String) -> UInt32 { s.utf8.reduce(0) { ($0 << 8) | UInt32($1) } }

var specs: [(String, String, String)] = []
let args = Array(CommandLine.arguments.dropFirst())
if args.count >= 3 {
    for i in stride(from: 0, to: args.count - 2, by: 3) { specs.append((args[i], args[i + 1], args[i + 2])) }
} else {
    specs = [("aufx", "lpas", "appl"), ("aufx", "dist", "appl"), ("aufx", "dcmp", "appl")]
}

let sr = 48000.0
/// Max block size given to plugins (the app uses the device buffer size); CHAINTEST_MAXBLOCK overrides.
let testMaxBlock = AUAudioFrameCount(ProcessInfo.processInfo.environment["CHAINTEST_MAXBLOCK"] ?? "512") ?? 512
let block = 512
let blocks = 40
var failures = 0

/// Feeds white noise through the slot via the app's chain code and reports how much the signal changed.
func measure(_ slot: PluginSlot, _ name: String) {
    let engine = SystemAudioEngine()
    engine.setChain([slot])
    var sumIn = 0.0, sumOut = 0.0, sumDiff = 0.0
    var rng = SystemRandomNumberGenerator()
    for b in 0..<blocks {
        var l = (0..<block).map { _ in Float.random(in: -0.3...0.3, using: &rng) }
        var r = (0..<block).map { _ in Float.random(in: -0.3...0.3, using: &rng) }
        let l0 = l, r0 = r
        engine.processOffline(left: &l, right: &r)
        if b < blocks / 2 { continue } // skip warm-up / latency
        for i in 0..<block {
            sumIn += Double(l0[i] * l0[i] + r0[i] * r0[i])
            sumOut += Double(l[i] * l[i] + r[i] * r[i])
            sumDiff += Double((l[i] - l0[i]) * (l[i] - l0[i]) + (r[i] - r0[i]) * (r[i] - r0[i]))
        }
    }
    let db = { (x: Double) in 10 * log10(max(x, 1e-12)) }
    let diffRel = db(sumDiff) - db(sumIn)
    let ok = slot.errorCount == 0 && slot.renderCount > 0 && diffRel > -60
    if !ok { failures += 1 }
    print(String(format: "%@ [%@] %@: renders=%d errors=%d lastStatus=%d  in=%.1fdB out=%.1fdB  diff=%.1fdB rel",
                 ok ? "✓" : "✗", slot.format, name, slot.renderCount, slot.errorCount, slot.lastStatus,
                 db(sumIn), db(sumOut), diffRel))
}

if args.first == "vst3" {
    let rest = Array(args.dropFirst())
    for i in stride(from: 0, to: rest.count - 1, by: 2) {
        let (path, cid) = (rest[i], rest[i + 1])
        let name = ((path as NSString).lastPathComponent as NSString).deletingPathExtension
        var err = [CChar](repeating: 0, count: 512)
        guard let h = vst3_load(path, cid, &err, Int32(err.count)) else {
            print("✗ [VST3] \(name): load failed: \(String(cString: err))"); failures += 1; continue
        }
        let slot = PluginSlot(name: name, manufacturer: "", vst3Path: path, cid: cid, handle: h)
        do { try slot.prepare(sampleRate: sr, maxFrames: testMaxBlock) }
        catch { print("✗ [VST3] \(name): prepare: \(error.localizedDescription)"); failures += 1; continue }
        if ProcessInfo.processInfo.environment["CHAINTEST_SWEEP_EDITOR"] != nil {
            let app = NSApplication.shared
            app.setActivationPolicy(.accessory)
            var w = 0.0, hh = 0.0; var rs: Int32 = 0
            guard vst3_editor_create(h, &w, &hh, &rs, nil, nil) == 0 else { print("  no editor"); continue }
            let win = NSWindow(contentRect: NSRect(x: 80, y: 120, width: w, height: hh), styleMask: [.titled], backing: .buffered, defer: false)
            win.title = "PluginRack meter test — \(name) (VST3)"
            win.level = .floating
            let v = NSView(frame: NSRect(x: 0, y: 0, width: w, height: hh))
            win.contentView = v
            win.orderFrontRegardless()
            _ = vst3_editor_attach(h, Unmanaged.passUnretained(v).toOpaque())
            let engine = SystemAudioEngine()
            engine.setChain([slot])
            let stop = UnsafeMutablePointer<Bool>.allocate(capacity: 1); stop.pointee = false
            let thread = Thread {
                var l = [Float](repeating: 0, count: 512), r = l
                var n = 0
                while !stop.pointee {
                    for i in 0..<512 {
                        let t = Double(n + i) / sr
                        let tri = 1 - abs(2 * (t - floor(t)) - 1)
                        let amp = pow(10, (-50 + 50 * tri) / 20)
                        let x = Float(amp * sin(2 * .pi * 1000 * t))
                        l[i] = x; r[i] = x * 0.7
                    }
                    n += 512
                    engine.processOffline(left: &l, right: &r)
                    usleep(10_600)
                }
            }
            thread.start()
            let pumpUntil = { (d: Date) in while Date() < d { vst3_idle(h); RunLoop.current.run(until: Date().addingTimeInterval(1.0 / 60)) } }
            pumpUntil(Date().addingTimeInterval(2))
            pr_install_draw_counter(Unmanaged.passUnretained(v).toOpaque())
            var a = 0.0, g = 0.0
            _ = pr_window_frames(win.windowNumber, &a, &g)
            pumpUntil(Date().addingTimeInterval(6))
            let f = pr_window_frames(win.windowNumber, &a, &g)
            var sb = [CChar](repeating: 0, count: 8192)
            _ = vst3_debug_stats(h, 6, &sb, 8192)
            print(String(format: "  [VST3] %@ with sweeping test signal: %.1f frames/s, worst gap %.0f ms", name, Double(f) / 6, g))
            print(String(cString: sb), terminator: "")
            stop.pointee = true
            usleep(50_000)
            vst3_editor_close(h)
            win.orderOut(nil)
            continue
        }
        // State round-trip
        var ptr: UnsafeMutableRawPointer?; var len: Int32 = 0
        let gs = vst3_get_state(h, &ptr, &len)
        let ss = ptr.map { vst3_set_state(h, $0, len) } ?? -9
        free(ptr)
        print("  state get=\(gs) set=\(ss) bytes=\(len)")
        if ProcessInfo.processInfo.environment["CHAINTEST_THREADED"] != nil {
            // Like the app: audio on a background thread, vst3_idle on the main thread, for 3 seconds.
            let engine = SystemAudioEngine()
            engine.setChain([slot])
            let stopFlag = UnsafeMutablePointer<Bool>.allocate(capacity: 1); stopFlag.pointee = false
            let t = Thread {
                var l = [Float](repeating: 0, count: 512), r = l
                while !stopFlag.pointee {
                    for i in 0..<512 { l[i] = Float.random(in: -0.3...0.3); r[i] = l[i] }
                    engine.processOffline(left: &l, right: &r)
                    usleep(10_000) // ~ real time at 48 kHz
                }
            }
            var editorWindow: NSWindow?
            if ProcessInfo.processInfo.environment["CHAINTEST_EDITOR"] != nil {
                _ = NSApplication.shared
                var w = 0.0, hh = 0.0; var rs: Int32 = 0
                let st = vst3_editor_create(h, &w, &hh, &rs, nil, nil)
                let win = NSWindow(contentRect: NSRect(x: -5000, y: -5000, width: w, height: hh), styleMask: [.borderless], backing: .buffered, defer: false)
                let v = NSView(frame: NSRect(x: 0, y: 0, width: w, height: hh))
                win.contentView = v
                win.orderFrontRegardless()
                let at = vst3_editor_attach(h, Unmanaged.passUnretained(v).toOpaque())
                print("  editor create=\(st) attach=\(at) size=\(Int(w))x\(Int(hh))")
                editorWindow = win
            }
            t.start()
            // Warm up 1 s, then measure 5 s. The 60 Hz idle mimics the app's UI timer.
            var warm = Date().addingTimeInterval(1)
            while Date() < warm { vst3_idle(h); RunLoop.current.run(until: Date().addingTimeInterval(1.0 / 60)) }
            var sb = [CChar](repeating: 0, count: 8192)
            _ = vst3_debug_stats(h, 1, &sb, 8192)
            warm = Date()
            let end = Date().addingTimeInterval(5)
            while Date() < end { vst3_idle(h); RunLoop.current.run(until: Date().addingTimeInterval(1.0 / 60)) }
            _ = vst3_debug_stats(h, Date().timeIntervalSince(warm), &sb, 8192)
            print("  message rates:\n" + String(cString: sb), terminator: "")
            stopFlag.pointee = true
            usleep(50_000)
            if editorWindow != nil { vst3_editor_close(h); editorWindow?.close() }
            print("  threaded: renders=\(slot.renderCount) errors=\(slot.errorCount) dxBlocks=\(vst3_dx_blocks_received(h)) queuedMsgs=\(vst3_queued_messages_delivered(h))")
        }
        measure(slot, name)
        // Optional: CHAINTEST_PARAM="<param name>=<normalized>" edits a parameter the way an editor does, then re-measures.
        if let spec = ProcessInfo.processInfo.environment["CHAINTEST_PARAM"], let eq = spec.lastIndex(of: "=") {
            let pname = String(spec[..<eq]), val = Double(spec[spec.index(after: eq)...]) ?? 0
            var found = false
            for i in 0..<vst3_param_count(h) {
                var pid: UInt32 = 0
                var buf = [CChar](repeating: 0, count: 128)
                if vst3_param_info(h, Int32(i), &pid, &buf, 128) == 0, String(cString: buf) == pname {
                    vst3_param_edit(h, pid, val)
                    print("  edited '\(pname)' (id \(pid)) -> \(val)")
                    found = true
                    measure(slot, name + " after edit")
                    break
                }
            }
            if !found { print("  param '\(pname)' not found") }
        }
    }
    exit(failures == 0 ? 0 : 1)
}

for (t, st, m) in specs {
    var d = AudioComponentDescription(componentType: fourCC(t), componentSubType: fourCC(st),
                                      componentManufacturer: fourCC(m), componentFlags: 0, componentFlagsMask: 0)
    let comps = AVAudioUnitComponentManager.shared().components(matching: d)
    let name = comps.first.map { "\($0.manufacturerName): \($0.name)" } ?? "\(t) \(st) \(m)"
    guard !comps.isEmpty else { print("✗ \(name): not installed"); failures += 1; continue }
    d = comps[0].audioComponentDescription

    var unit: AVAudioUnit?
    var loadErr: Error?
    let sem = DispatchSemaphore(value: 0)
    // CHAINTEST_OOP: load out of process, as the sandboxed (Mac App Store) app does.
    let opts: AudioComponentInstantiationOptions = ProcessInfo.processInfo.environment["CHAINTEST_OOP"] != nil ? .loadOutOfProcess : []
    AVAudioUnit.instantiate(with: d, options: opts) { u, e in unit = u; loadErr = e; sem.signal() }
    while sem.wait(timeout: .now()) == .timedOut { RunLoop.current.run(until: Date().addingTimeInterval(0.01)) }
    guard let unit else { print("✗ \(name): load failed \(String(describing: loadErr))"); failures += 1; continue }

    let slot = PluginSlot(name: name, manufacturer: "", component: d, avUnit: unit)
    // CHAINTEST_REPREPARE: prepare at 44.1 kHz first, then again at the test rate (like an output device change).
    if ProcessInfo.processInfo.environment["CHAINTEST_REPREPARE"] != nil { try? slot.prepare(sampleRate: 44100, maxFrames: 256) }
    do { try slot.prepare(sampleRate: sr, maxFrames: testMaxBlock) }
    catch { print("✗ \(name): prepare: \(error.localizedDescription)"); failures += 1; continue }
    if ProcessInfo.processInfo.environment["CHAINTEST_AVENGINE"] != nil {
        // Same meter test, but the AU is driven by AVAudioEngine (manual real-time rendering, nothing reaches speakers).
        let app = NSApplication.shared
        app.setActivationPolicy(.accessory)
        let fresh: AVAudioUnit? = {
            var u: AVAudioUnit?; let sem = DispatchSemaphore(value: 0)
            AVAudioUnit.instantiate(with: d, options: []) { x, _ in u = x; sem.signal() }
            while sem.wait(timeout: .now()) == .timedOut { RunLoop.current.run(until: Date().addingTimeInterval(0.01)) }
            return u
        }()
        guard let au = fresh else { print("  load failed"); continue }
        let engine = AVAudioEngine()
        let fmt = AVAudioFormat(standardFormatWithSampleRate: sr, channels: 2)!
        try! engine.enableManualRenderingMode(.realtime, format: fmt, maximumFrameCount: 512)
        var n = 0
        let src = AVAudioSourceNode(format: fmt) { _, _, frames, abl in
            let b = UnsafeMutableAudioBufferListPointer(abl)
            for i in 0..<Int(frames) {
                let t = Double(n + i) / sr
                let tri = 1 - abs(2 * (t - floor(t)) - 1)
                let x = Float(pow(10, (-50 + 50 * tri) / 20) * sin(2 * .pi * 1000 * t))
                b[0].mData!.assumingMemoryBound(to: Float.self)[i] = x
                b[1].mData!.assumingMemoryBound(to: Float.self)[i] = x * 0.7
            }
            n += Int(frames)
            return noErr
        }
        let env = ProcessInfo.processInfo.environment
        if env["AVE_HOSTCB"] != nil { installAUHostCallbacks(au.audioUnit); print("    + PluginRack host callbacks") }
        if env["AVE_MAXFRAMES"] != nil {
            var mf: UInt32 = SystemAudioEngine.maxFrames
            AudioUnitSetProperty(au.audioUnit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &mf, 4)
            print("    + MaximumFramesPerSlice \(mf)")
        }
        engine.attach(src); engine.attach(au)
        engine.connect(src, to: au, format: fmt)
        engine.connect(au, to: engine.mainMixerNode, format: fmt)
        try! engine.start()
        var vc: NSViewController?
        au.auAudioUnit.requestViewController { vc = $0 }
        let until = Date().addingTimeInterval(5)
        while vc == nil && Date() < until { RunLoop.current.run(until: Date().addingTimeInterval(0.02)) }
        guard let vc else { print("  no editor"); continue }
        let win = NSWindow(contentViewController: vc)
        win.title = "PluginRack meter test (AVAudioEngine) — \(name)"
        win.level = .floating
        win.setFrameOrigin(NSPoint(x: 80, y: 120))
        win.orderFrontRegardless()
        let rb = engine.manualRenderingBlock
        let outBuf = AVAudioPCMBuffer(pcmFormat: fmt, frameCapacity: 512)!
        outBuf.frameLength = 512
        let stop = UnsafeMutablePointer<Bool>.allocate(capacity: 1); stop.pointee = false
        nonisolated(unsafe) var renders = 0, badStatus = 0, lastErr: OSStatus = 0, outPeak: Float = 0
        let thread = Thread {
            while !stop.pointee {
                var err: OSStatus = 0
                let st = rb(512, outBuf.mutableAudioBufferList, &err)
                renders += 1
                if st != .success { badStatus = Int(st.rawValue); lastErr = err }
                if let p = outBuf.floatChannelData?[0] { var m: Float = 0; for i in 0..<512 { m = max(m, abs(p[i])) }; outPeak = max(outPeak, m) }
                usleep(10_600)
            }
        }
        thread.start()
        RunLoop.current.run(until: Date().addingTimeInterval(2))
        pr_install_draw_counter(Unmanaged.passUnretained(vc.view).toOpaque())
        var a = 0.0, g = 0.0
        _ = pr_window_frames(win.windowNumber, &a, &g)
        RunLoop.current.run(until: Date().addingTimeInterval(6))
        let f = pr_window_frames(win.windowNumber, &a, &g)
        print(String(format: "  [AVAudioEngine] %@ with sweeping test signal: %.1f frames/s, worst gap %.0f ms", name, Double(f) / 6, g))
        print("    renders=\(renders) badStatus=\(badStatus) err=\(lastErr) outPeak=\(outPeak) occlusion-visible=\(win.occlusionState.contains(.visible)) isVisible=\(win.isVisible)")
        stop.pointee = true
        usleep(50_000)
        engine.stop()
        win.orderOut(nil)
        continue
    }
    var extraInstance: AVAudioUnit?
    if ProcessInfo.processInfo.environment["EXTRA_INSTANCE"] != nil { // experiment: a second, idle instance of the same AU
        let sem = DispatchSemaphore(value: 0)
        AVAudioUnit.instantiate(with: d, options: []) { x, _ in extraInstance = x; sem.signal() }
        while sem.wait(timeout: .now()) == .timedOut { RunLoop.current.run(until: Date().addingTimeInterval(0.01)) }
        print("    + extra idle instance")
    }
    _ = extraInstance
    if ProcessInfo.processInfo.environment["CHAINTEST_AU_EDITOR"] != nil {
        // Visible editor + real-time processing of a test signal whose level sweeps -50..0 dB (1 Hz triangle),
        // so level meters must change constantly. Counts how often each region of the editor redraws.
        let app = NSApplication.shared
        app.setActivationPolicy(.accessory)
        var vc: NSViewController?
        unit.auAudioUnit.requestViewController { vc = $0 }
        let until = Date().addingTimeInterval(5)
        while vc == nil && Date() < until { RunLoop.current.run(until: Date().addingTimeInterval(0.02)) }
        guard let vc else { print("  no editor"); continue }
        let win = NSWindow(contentViewController: vc)
        win.title = "PluginRack meter test — \(name)"
        win.level = .floating
        win.setFrameOrigin(NSPoint(x: 80, y: 120))
        win.orderFrontRegardless()
        let engine = SystemAudioEngine()
        engine.setChain([slot])
        let stop = UnsafeMutablePointer<Bool>.allocate(capacity: 1); stop.pointee = false
        let thread = Thread {
            var l = [Float](repeating: 0, count: 512), r = l
            var n = 0
            while !stop.pointee {
                for i in 0..<512 {
                    let t = Double(n + i) / sr
                    let tri = 1 - abs(2 * (t - floor(t)) - 1)          // 0..1..0 every second
                    let amp = pow(10, (-50 + 50 * tri) / 20)
                    let v = Float(amp * sin(2 * .pi * 1000 * t))
                    l[i] = v; r[i] = v * 0.7
                }
                n += 512
                engine.processOffline(left: &l, right: &r)
                usleep(10_600)
            }
        }
        thread.start()
        RunLoop.current.run(until: Date().addingTimeInterval(2))
        pr_install_draw_counter(Unmanaged.passUnretained(vc.view).toOpaque())
        var a = 0.0, g = 0.0
        _ = pr_window_frames(win.windowNumber, &a, &g)
        RunLoop.current.run(until: Date().addingTimeInterval(6))
        let f = pr_window_frames(win.windowNumber, &a, &g)
        print(String(format: "  %@ with sweeping test signal: %.1f frames/s, worst gap %.0f ms (occlusion-visible=%@ isVisible=%@)", name, Double(f) / 6, g,
                     win.occlusionState.contains(.visible) ? "yes" : "no", win.isVisible ? "yes" : "no"))
        stop.pointee = true
        usleep(50_000)
        win.orderOut(nil)
        continue
    }
    measure(slot, name)
}
exit(failures == 0 ? 0 : 1)

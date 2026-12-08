import AVFoundation
import AudioToolbox
import CoreAudio
import os

struct ObjCException: Error {}

/// Swift can't catch Objective-C exceptions (e.g. AVAudioEngine.connect with an unsupported format).
func ObjCCatch(_ body: @escaping () -> Void) throws {
    if pr_objc_try(body) != 0 { throw ObjCException() }
}

// MARK: - Host transport (what a DAW tells plugins: tempo, playing, position)

/// Written by the render thread, read by AU host callbacks (which plugins call from their render or UI threads).
nonisolated(unsafe) var gHostSampleTime: Double = 0
nonisolated(unsafe) var gHostSampleRate: Double = 48000
let gHostTempo: Double = 120
let gTransportEnabled = ProcessInfo.processInfo.environment["PR_NO_TRANSPORT"] == nil

private func hostBeat() -> Double { gHostSampleTime / gHostSampleRate * gHostTempo / 60 }

/// Installs DAW-style host callbacks (always "playing" at 120 BPM, 4/4, timeline = samples processed).
func installAUHostCallbacks(_ unit: AudioUnit) {
    guard gTransportEnabled else { return }
    var info = HostCallbackInfo()
    info.hostUserData = nil
    info.beatAndTempoProc = { _, beat, tempo in
        beat?.pointee = hostBeat()
        tempo?.pointee = gHostTempo
        return noErr
    }
    info.musicalTimeLocationProc = { _, deltaToNextBeat, num, den, downBeat in
        let b = hostBeat()
        let spb = gHostSampleRate * 60 / gHostTempo
        deltaToNextBeat?.pointee = UInt32((ceil(b) - b) * spb)
        num?.pointee = 4
        den?.pointee = 4
        downBeat?.pointee = floor(b / 4) * 4
        return noErr
    }
    info.transportStateProc2 = { _, playing, recording, changed, sample, cycling, cs, ce in
        playing?.pointee = true
        recording?.pointee = false
        changed?.pointee = false
        sample?.pointee = gHostSampleTime
        cycling?.pointee = false
        cs?.pointee = 0
        ce?.pointee = 0
        return noErr
    }
    info.transportStateProc = { _, playing, changed, sample, cycling, cs, ce in
        playing?.pointee = true
        changed?.pointee = false
        sample?.pointee = gHostSampleTime
        cycling?.pointee = false
        cs?.pointee = 0
        ce?.pointee = 0
        return noErr
    }
    AudioUnitSetProperty(unit, kAudioUnitProperty_HostCallbacks, kAudioUnitScope_Global, 0,
                         &info, UInt32(MemoryLayout<HostCallbackInfo>.size))
}

/// One loaded plugin (AU or VST3) in the chain, with everything it needs preallocated for the render thread.
final class PluginSlot: Identifiable {
    let id = UUID()
    let name: String
    let manufacturer: String
    // AU
    let component: AudioComponentDescription?
    let avUnit: AVAudioUnit?
    var au: AUAudioUnit? { avUnit?.auAudioUnit }
    // VST3
    let vst: OpaquePointer?
    let vst3Path: String?
    let vst3CID: String?
    var format: String { vst != nil ? "VST3" : "AU" }

    // Accessed from the render thread.
    var bypassed = false
    var lastStatus: OSStatus = 0
    var renderCount = 0
    var errorCount = 0
    var outPeak: Float = 0
    fileprivate var ready = false
    fileprivate let pull = PullContext()
    fileprivate let outList = AudioBufferList.allocate(maximumBuffers: 2)
    fileprivate var engine: AVAudioEngine?
    fileprivate var sourceNode: AVAudioSourceNode?
    fileprivate var renderBlock: AVAudioEngineManualRenderingBlock?
    /// Largest block this slot was prepared for. Plugins get the device's real buffer size here (like a DAW);
    /// larger callbacks are split. Over-reporting it (we used to say 8192) made e.g. SSL meters update ~4x/s.
    fileprivate(set) var maxBlock = 512

    init(name: String, manufacturer: String, component: AudioComponentDescription, avUnit: AVAudioUnit) {
        self.name = name
        self.manufacturer = manufacturer
        self.component = component
        self.avUnit = avUnit
        self.vst = nil
        self.vst3Path = nil
        self.vst3CID = nil
    }

    init(name: String, manufacturer: String, vst3Path: String, cid: String, handle: OpaquePointer) {
        self.name = name
        self.manufacturer = manufacturer
        self.component = nil
        self.avUnit = nil
        self.vst = handle
        self.vst3Path = vst3Path
        self.vst3CID = cid
    }

    deinit {
        if let vst { vst3_unload(vst) }
        engine?.stop()
        free(outList.unsafeMutablePointer)
    }

    private func fail(_ code: Int, _ msg: String) -> NSError {
        NSError(domain: "PluginRack", code: code, userInfo: [NSLocalizedDescriptionKey: "\(name): \(msg)"])
    }

    /// (Re)configure the unit for stereo, non-interleaved Float32 at `sampleRate`.
    func prepare(sampleRate: Double, maxFrames: AUAudioFrameCount) throws {
        ready = false
        maxBlock = Int(maxFrames)
        if let vst {
            var err = [CChar](repeating: 0, count: 512)
            let st = vst3_prepare(vst, sampleRate, Int32(maxFrames), &err, Int32(err.count))
            if st != 0 { throw fail(5, String(cString: err)) }
            errorCount = 0
            renderCount = 0
            lastStatus = noErr
            ready = true
            return
        }
        try prepareAU(sampleRate: sampleRate, maxFrames: maxFrames)
        errorCount = 0
        renderCount = 0
        lastStatus = noErr
        ready = true
    }

    /// AUs are driven through a private AVAudioEngine in manual real-time rendering mode (source node -> AU ->
    /// mixer), i.e. the same way Apple's own hosts drive them. Calling AudioUnitRender directly worked for audio
    /// but some plugins then updated their editors far less often (SSL Fusion meters: ~4 vs ~40 updates/s).
    private func prepareAU(sampleRate: Double, maxFrames: AUAudioFrameCount) throws {
        guard let avUnit else { return }
        let fmt = AVAudioFormat(standardFormatWithSampleRate: sampleRate, channels: 2)!
        // Re-preparing keeps the engine and its nodes and only changes the format: detaching the unit and attaching
        // it to a new engine silently stopped out-of-process AUs (Mac App Store build) from rendering.
        // The source node's format is fixed at creation, so it is replaced on every prepare.
        let pull = self.pull
        let source = AVAudioSourceNode(format: fmt) { _, _, frames, abl in
            let b = UnsafeMutableAudioBufferListPointer(abl)
            let bytes = Int(frames) * MemoryLayout<Float>.size
            for i in 0..<b.count {
                let src = i == 0 ? pull.left : pull.right
                if let dst = b[i].mData { memcpy(dst, src, bytes) } else { b[i].mData = UnsafeMutableRawPointer(src) }
                b[i].mDataByteSize = UInt32(bytes)
            }
            return noErr
        }
        let e: AVAudioEngine
        if let old = engine {
            old.stop()
            renderBlock = nil
            if let oldSource = sourceNode { old.detach(oldSource) }
            e = old
        } else {
            e = AVAudioEngine()
            installAUHostCallbacks(avUnit.audioUnit)
        }
        do {
            try e.enableManualRenderingMode(.realtime, format: fmt, maximumFrameCount: maxFrames)
        } catch { throw fail(6, "manual rendering setup failed [\(error.localizedDescription)]") }
        e.attach(source)
        if engine == nil { e.attach(avUnit) }
        // Connecting with a stereo format fails for mono-only plugins.
        guard (try? ObjCCatch { e.connect(source, to: avUnit, format: fmt); e.connect(avUnit, to: e.mainMixerNode, format: fmt) }) != nil else {
            e.stop(); e.detach(source); e.detach(avUnit)
            engine = nil; sourceNode = nil
            throw fail(2, "stereo \(Int(sampleRate)) Hz not supported (mono-only plugin?)")
        }
        do { try e.start() } catch {
            e.detach(source); e.detach(avUnit)
            engine = nil; sourceNode = nil
            throw fail(4, "start failed [\(error.localizedDescription)]")
        }
        engine = e
        sourceNode = source
        renderBlock = e.manualRenderingBlock
    }
}

fileprivate final class PullContext {
    var left: UnsafeMutablePointer<Float>
    var right: UnsafeMutablePointer<Float>
    init() {
        left = .allocate(capacity: 1)
        right = left
    }
}

/// System audio (process tap, all processes except us, original muted) -> AU chain -> chosen output device.
final class SystemAudioEngine {
    static let maxFrames: AUAudioFrameCount = 8192

    private(set) var isRunning = false
    private(set) var sampleRate: Double = 48000
    private(set) var prepareErrors: [String] = []
    /// The output device's IO buffer size; plugins are prepared with this as their maximum block size.
    private(set) var blockSize: AUAudioFrameCount = 512

    // Meters (written on render thread, read by UI; races are harmless here).
    var inPeak: Float = 0
    // Diagnostics (render thread writes, UI reads)
    var callbackCount = 0
    var lastFrames = 0
    /// Callback interval histogram in ms buckets: <2, 2-5, 5-9, 9-13, 13-20, 20-40, >=40
    var intervalBuckets = [Int](repeating: 0, count: 7)
    var maxIntervalMs: Double = 0
    private var lastCallbackHostTime: UInt64 = 0
    private let ticksToMs: Double = {
        var tb = mach_timebase_info_data_t(); mach_timebase_info(&tb)
        return Double(tb.numer) / Double(tb.denom) / 1e6
    }()
    var outPeak: Float = 0
    var masterGain: Float = 1
    /// Global bypass: system audio passes straight through (no plugins, no gain).
    var bypassAll = false

    private var tapID = AudioObjectID(kAudioObjectUnknown)
    private var aggregateID = AudioObjectID(kAudioObjectUnknown)
    var aggregateDeviceID: AudioObjectID { aggregateID }
    private var procID: AudioDeviceIOProcID?
    /// Input channels of the aggregate that come before the tap. An output device that also has inputs (an audio
    /// interface such as Black Lion Revolution 2x2) puts its own inputs first; reading those gave silence.
    private var tapChannelOffset = 0

    // Render-thread chain, swapped under a lock.
    private var lock = os_unfair_lock()
    private var rtSlots: [PluginSlot] = []

    private let bufA = (UnsafeMutablePointer<Float>.allocate(capacity: Int(maxFrames)),
                        UnsafeMutablePointer<Float>.allocate(capacity: Int(maxFrames)))
    private let bufB = (UnsafeMutablePointer<Float>.allocate(capacity: Int(maxFrames)),
                        UnsafeMutablePointer<Float>.allocate(capacity: Int(maxFrames)))
    private let flags = UnsafeMutablePointer<AudioUnitRenderActionFlags>.allocate(capacity: 1)
    private let timestamp = UnsafeMutablePointer<AudioTimeStamp>.allocate(capacity: 1)
    private var sampleTime: Double = 0
    fileprivate var currentHostTime: UInt64 = 0
    private static let hostTicksToNs: Double = {
        var tb = mach_timebase_info_data_t(); mach_timebase_info(&tb)
        return Double(tb.numer) / Double(tb.denom)
    }()

    func setChain(_ slots: [PluginSlot]) {
        os_unfair_lock_lock(&lock)
        rtSlots = slots
        os_unfair_lock_unlock(&lock)
    }

    func start(outputUID: String) throws {
        stop()
        do {
            try startInternal(outputUID: outputUID)
        } catch {
            stop()
            throw error
        }
    }

    private func startInternal(outputUID: String) throws {
        // 1. Global stereo tap of every process except this app; the original audio is muted while we read it.
        let me = try CA.ownProcessObject()
        let desc = CATapDescription(stereoGlobalTapButExcludeProcesses: [me])
        desc.name = "\(rackProductName) Tap"
        desc.isPrivate = true
        desc.muteBehavior = .mutedWhenTapped
        try check(AudioHardwareCreateProcessTap(desc, &tapID), "AudioHardwareCreateProcessTap")
        let tapUID = desc.uuid.uuidString

        // 2. Private aggregate device: output device (clock master) + the tap as input.
        let aggUID = "com.pluginrack.aggregate." + UUID().uuidString
        let dict: [String: Any] = [
            kAudioAggregateDeviceNameKey: rackProductName,
            kAudioAggregateDeviceUIDKey: aggUID,
            kAudioAggregateDeviceMainSubDeviceKey: outputUID,
            kAudioAggregateDeviceIsPrivateKey: true,
            kAudioAggregateDeviceIsStackedKey: false,
            kAudioAggregateDeviceTapAutoStartKey: true,
            kAudioAggregateDeviceSubDeviceListKey: [[kAudioSubDeviceUIDKey: outputUID]],
            kAudioAggregateDeviceTapListKey: [[kAudioSubTapDriftCompensationKey: true,
                                               kAudioSubTapUIDKey: tapUID]],
        ]
        try check(AudioHardwareCreateAggregateDevice(dict as CFDictionary, &aggregateID),
                  "AudioHardwareCreateAggregateDevice")

        // The stereo tap's channels follow the output device's own input channels, if it has any.
        let aggregateInputs = CA.inputChannelCount(aggregateID)
        tapChannelOffset = max(0, aggregateInputs - 2)

        sampleRate = (try? getScalar(aggregateID, kAudioDevicePropertyNominalSampleRate,
                                     kAudioObjectPropertyScopeGlobal, Float64(48000))) ?? 48000
        gHostSampleRate = sampleRate

        // Optional smaller IO buffer (like a DAW's 128/256-sample setting): lower latency, more callbacks.
        if let want = UInt32(ProcessInfo.processInfo.environment["PR_BUFFER"] ?? UserDefaults.standard.string(forKey: "bufferFrames") ?? "") {
            var a = addr(kAudioDevicePropertyBufferFrameSize)
            var v = want
            let st = AudioObjectSetPropertyData(aggregateID, &a, 0, nil, UInt32(MemoryLayout<UInt32>.size), &v)
            if st != noErr { prepareErrors.append("buffer size \(want) not accepted (\(st))") }
        }

        // 3. Prepare plugins for this sample rate.
        os_unfair_lock_lock(&lock)
        let slots = rtSlots
        os_unfair_lock_unlock(&lock)
        prepareErrors = []
        let buf = (try? getScalar(aggregateID, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, UInt32(512))) ?? 512
        blockSize = max(32, min(buf, Self.maxFrames))
        for s in slots {
            do { try s.prepare(sampleRate: sampleRate, maxFrames: blockSize) }
            catch { prepareErrors.append(error.localizedDescription) }
        }

        // 4. IO proc: tap in -> chain -> device out.
        try check(AudioDeviceCreateIOProcIDWithBlock(&procID, aggregateID, nil) { [unowned self] _, inData, _, outData, outTime in
            // Host time at which this output buffer will be played: DAWs pass it to plugins, and some
            // plugins (e.g. SSL's meters) need it to update their displays smoothly.
            self.currentHostTime = outTime.pointee.mFlags.contains(.hostTimeValid) ? outTime.pointee.mHostTime : mach_absolute_time()
            self.render(input: inData, output: outData)
        }, "AudioDeviceCreateIOProcIDWithBlock")
        try check(AudioDeviceStart(aggregateID, procID), "AudioDeviceStart")
        isRunning = true
    }

    func stop() {
        if aggregateID != kAudioObjectUnknown {
            if let procID {
                AudioDeviceStop(aggregateID, procID)
                AudioDeviceDestroyIOProcID(aggregateID, procID)
            }
            AudioHardwareDestroyAggregateDevice(aggregateID)
        }
        if tapID != kAudioObjectUnknown { AudioHardwareDestroyProcessTap(tapID) }
        procID = nil
        aggregateID = AudioObjectID(kAudioObjectUnknown)
        tapChannelOffset = 0
        tapID = AudioObjectID(kAudioObjectUnknown)
        isRunning = false
        inPeak = 0
        outPeak = 0
    }

    // MARK: - Render thread

    private func render(input: UnsafePointer<AudioBufferList>, output: UnsafeMutablePointer<AudioBufferList>) {
        let outABL = UnsafeMutableAudioBufferListPointer(output)
        guard let first = outABL.first, first.mNumberChannels > 0 else { return }
        let frames = Int(first.mDataByteSize) / (MemoryLayout<Float>.size * Int(first.mNumberChannels))
        callbackCount &+= 1
        lastFrames = frames
        let nowT = mach_absolute_time()
        if lastCallbackHostTime != 0 {
            let ms = Double(nowT - lastCallbackHostTime) * ticksToMs
            let b = ms < 2 ? 0 : ms < 5 ? 1 : ms < 9 ? 2 : ms < 13 ? 3 : ms < 20 ? 4 : ms < 40 ? 5 : 6
            intervalBuckets[b] &+= 1
            if ms > maxIntervalMs { maxIntervalMs = ms }
        }
        lastCallbackHostTime = nowT
        guard frames > 0, frames <= Int(Self.maxFrames) else {
            for b in outABL { if let d = b.mData { memset(d, 0, Int(b.mDataByteSize)) } }
            return
        }

        // Deinterleave tap input (any layout, after the output device's own inputs) into bufA L/R.
        var src = bufA, dst = bufB
        memset(src.0, 0, frames * 4)
        memset(src.1, 0, frames * 4)
        var ch = -tapChannelOffset
        for b in UnsafeMutableAudioBufferListPointer(UnsafeMutablePointer(mutating: input)) {
            guard let d = b.mData?.assumingMemoryBound(to: Float.self) else { ch += Int(b.mNumberChannels); continue }
            let n = Int(b.mNumberChannels)
            for c in 0..<n where ch + c >= 0 && ch + c < 2 {
                let target = (ch + c == 0) ? src.0 : src.1
                for i in 0..<frames { target[i] = d[i * n + c] }
            }
            ch += n
        }
        if ch == 1 { memcpy(src.1, src.0, frames * 4) }
        inPeak = max(peak(src.0, frames), peak(src.1, frames))

        // Run the chain (skip it entirely if bypassed, or if the UI is editing it right now).
        let bypassed = bypassAll
        if !bypassed, os_unfair_lock_trylock(&lock) {
            runChain(&src, &dst, frames)
            os_unfair_lock_unlock(&lock)
        }

        // Master gain + write into device output (first two channels, rest silent).
        let g = bypassed ? 1 : masterGain
        if g != 1 { for i in 0..<frames { src.0[i] *= g; src.1[i] *= g } }
        outPeak = max(peak(src.0, frames), peak(src.1, frames))
        ch = 0
        for b in outABL {
            guard let d = b.mData?.assumingMemoryBound(to: Float.self) else { ch += Int(b.mNumberChannels); continue }
            let n = Int(b.mNumberChannels)
            memset(d, 0, Int(b.mDataByteSize))
            for c in 0..<n where ch + c < 2 {
                let s = (ch + c == 0) ? src.0 : src.1
                for i in 0..<frames { d[i * n + c] = s[i] }
            }
            ch += n
        }
    }

    typealias Stereo = (UnsafeMutablePointer<Float>, UnsafeMutablePointer<Float>)

    /// Runs every non-bypassed slot over `src`. The processed signal ends up in `src` (buffers swap as needed).
    /// Caller must hold `lock`.
    private func runChain(_ src: inout Stereo, _ dst: inout Stereo, _ frames: Int) {
        timestamp.pointee = AudioTimeStamp()
        timestamp.pointee.mSampleTime = sampleTime
        timestamp.pointee.mHostTime = currentHostTime
        timestamp.pointee.mRateScalar = 1
        timestamp.pointee.mFlags = [.sampleTimeValid, .hostTimeValid, .rateScalarValid]
        let hostNs = UInt64(Double(currentHostTime) * Self.hostTicksToNs)
        sampleTime += Double(frames)
        gHostSampleTime = sampleTime
        for slot in rtSlots where !slot.bypassed {
            guard slot.ready else { slot.lastStatus = -1; continue }
            if let vst = slot.vst {
                var err: Int32 = 0
                var done = 0
                while done < frames && err == 0 { // split callbacks larger than the prepared block size
                    let n = min(frames - done, slot.maxBlock)
                    err = vst3_process(vst, src.0 + done, src.1 + done, dst.0 + done, dst.1 + done, Int32(n), hostNs)
                    done += n
                }
                slot.lastStatus = OSStatus(err)
                if err != 0 { slot.errorCount &+= 1; continue }
                slot.renderCount &+= 1
                slot.outPeak = max(peak(dst.0, frames), peak(dst.1, frames))
                swap(&src, &dst)
                continue
            }
            guard let rb = slot.renderBlock else { slot.lastStatus = -1; continue }
            var ok = true
            var done = 0
            while done < frames { // split callbacks larger than the prepared block size
                let n = min(frames - done, slot.maxBlock)
                slot.pull.left = src.0 + done
                slot.pull.right = src.1 + done
                let ol = slot.outList
                ol.count = 2
                ol[0] = AudioBuffer(mNumberChannels: 1, mDataByteSize: UInt32(n * 4), mData: dst.0 + done)
                ol[1] = AudioBuffer(mNumberChannels: 1, mDataByteSize: UInt32(n * 4), mData: dst.1 + done)
                var err: OSStatus = noErr
                let st = rb(AVAudioFrameCount(n), ol.unsafeMutablePointer, &err)
                if st != .success { slot.lastStatus = err != noErr ? err : OSStatus(st.rawValue); ok = false; break }
                if let p = ol[0].mData, p != UnsafeMutableRawPointer(dst.0 + done) { memcpy(dst.0 + done, p, n * 4) }
                if let p = ol[1].mData, p != UnsafeMutableRawPointer(dst.1 + done) { memcpy(dst.1 + done, p, n * 4) }
                done += n
            }
            if !ok { slot.errorCount &+= 1; continue } // keep src as-is on failure
            slot.lastStatus = noErr
            slot.renderCount &+= 1
            slot.outPeak = max(peak(dst.0, frames), peak(dst.1, frames))
            swap(&src, &dst)
        }
    }

    /// Test hook: run the chain offline over the given stereo block, in place.
    func processOffline(left: inout [Float], right: inout [Float]) {
        currentHostTime = mach_absolute_time()
        let frames = min(left.count, Int(Self.maxFrames))
        var src = bufA, dst = bufB
        left.withUnsafeBufferPointer { _ = memcpy(src.0, $0.baseAddress!, frames * 4) }
        right.withUnsafeBufferPointer { _ = memcpy(src.1, $0.baseAddress!, frames * 4) }
        os_unfair_lock_lock(&lock)
        runChain(&src, &dst, frames)
        os_unfair_lock_unlock(&lock)
        for i in 0..<frames { left[i] = src.0[i]; right[i] = src.1[i] }
    }

    @inline(__always)
    private func peak(_ p: UnsafeMutablePointer<Float>, _ n: Int) -> Float {
        var m: Float = 0
        for i in 0..<n { m = max(m, abs(p[i])) }
        return m
    }
}

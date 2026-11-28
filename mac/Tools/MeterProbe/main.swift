// MeterProbe: measures how often regions of one on-screen window actually change, using ScreenCaptureKit.
// Usage: MeterProbe <app-name-substring> <window-title-substring|-> <seconds> <output.txt> [WxH]
// Records numbers only (no images are saved).
import AppKit
import CoreMedia
import ScreenCaptureKit

let args = CommandLine.arguments
let outPath = args.count > 4 ? args[4] : "/dev/stdout"
func emit(_ s: String) {
    if let h = FileHandle(forWritingAtPath: outPath) ?? { FileManager.default.createFile(atPath: outPath, contents: nil); return FileHandle(forWritingAtPath: outPath) }() {
        h.seekToEndOfFile(); h.write((s + "\n").data(using: .utf8)!); try? h.close()
    }
}

let cols = 16, rows = 8

final class Probe: NSObject, SCStreamOutput {
    let name: String
    var last: [UInt64] = []
    var changes = [Int](repeating: 0, count: cols * rows)
    var frames = 0
    var lastChange = [Double](repeating: 0, count: cols * rows)
    var maxGap = [Double](repeating: 0, count: cols * rows)
    init(name: String) { self.name = name }

    func stream(_ stream: SCStream, didOutputSampleBuffer sb: CMSampleBuffer, of type: SCStreamOutputType) {
        guard type == .screen,
              let infos = CMSampleBufferGetSampleAttachmentsArray(sb, createIfNecessary: false) as? [[SCStreamFrameInfo: Any]],
              let raw = infos.first?[.status] as? Int, SCFrameStatus(rawValue: raw) == .complete,
              let pb = CMSampleBufferGetImageBuffer(sb) else { return }
        frames += 1
        CVPixelBufferLockBaseAddress(pb, .readOnly)
        defer { CVPixelBufferUnlockBaseAddress(pb, .readOnly) }
        let w = CVPixelBufferGetWidth(pb), h = CVPixelBufferGetHeight(pb), bpr = CVPixelBufferGetBytesPerRow(pb)
        guard let base = CVPixelBufferGetBaseAddress(pb)?.assumingMemoryBound(to: UInt8.self) else { return }
        var cur = [UInt64](repeating: 0, count: cols * rows)
        // Hash every 2nd pixel of each cell.
        for y in stride(from: 0, to: h, by: 2) {
            let r = min(rows - 1, y * rows / h)
            let row = base + y * bpr
            for x in stride(from: 0, to: w, by: 2) {
                let c = min(cols - 1, x * cols / w)
                let p = row + x * 4
                let v = UInt64(p[0]) | UInt64(p[1]) << 8 | UInt64(p[2]) << 16
                cur[r * cols + c] = cur[r * cols + c] &* 31 &+ v
            }
        }
        let now = CACurrentMediaTime()
        if !last.isEmpty {
            for i in 0..<cur.count where cur[i] != last[i] {
                changes[i] += 1
                if lastChange[i] > 0 { maxGap[i] = max(maxGap[i], now - lastChange[i]) }
                lastChange[i] = now
            }
        }
        last = cur
    }
}

@MainActor
func run() async {
    guard args.count >= 4 else { emit("usage: MeterProbe <app> <title|-> <seconds> [out]"); exit(2) }
    let appSub = args[1].lowercased(), titleSub = args[2] == "-" ? "" : args[2].lowercased()
    let seconds = Double(args[3]) ?? 8
    let sizeFilter = args.count > 5 ? args[5] : ""
    let content: SCShareableContent
    do { content = try await SCShareableContent.excludingDesktopWindows(true, onScreenWindowsOnly: true) }
    catch { emit("ERROR no screen recording permission? \(error.localizedDescription)"); exit(1) }
    let wins = content.windows.filter {
        ($0.owningApplication?.applicationName.lowercased().contains(appSub) ?? false) &&
        (titleSub.isEmpty || ($0.title ?? "").lowercased().contains(titleSub)) && $0.frame.width > 200 &&
        (sizeFilter.isEmpty || "\(Int($0.frame.width))x\(Int($0.frame.height))" == sizeFilter)
    }
    if wins.isEmpty {
        emit("ERROR no window matched. On-screen windows:")
        for w in content.windows where w.frame.width > 200 { emit("  \(w.owningApplication?.applicationName ?? "?") | \(w.title ?? "") | \(Int(w.frame.width))x\(Int(w.frame.height))") }
        exit(1)
    }
    var streams: [(SCStream, Probe, SCWindow)] = []
    for w in wins.prefix(4) {
        // Capture the display that holds the window, limited to that window, cropped to its rect.
        guard let display = content.displays.first(where: { $0.frame.intersects(w.frame) }) else { emit("ERROR window not on a display"); continue }
        let cfg = SCStreamConfiguration()
        cfg.sourceRect = CGRect(x: w.frame.minX - display.frame.minX, y: w.frame.minY - display.frame.minY,
                                width: w.frame.width, height: w.frame.height)
        cfg.width = Int(w.frame.width); cfg.height = Int(w.frame.height)
        cfg.minimumFrameInterval = CMTime(value: 1, timescale: 240)
        cfg.pixelFormat = kCVPixelFormatType_32BGRA
        cfg.showsCursor = false
        cfg.queueDepth = 8
        let probe = Probe(name: "\(w.owningApplication?.applicationName ?? "?") | \(w.title ?? "")")
        let s = SCStream(filter: SCContentFilter(display: display, including: [w]), configuration: cfg, delegate: nil)
        try? s.addStreamOutput(probe, type: .screen, sampleHandlerQueue: DispatchQueue(label: "probe"))
        do { try await s.startCapture() } catch { emit("ERROR capture: \(error.localizedDescription)"); continue }
        streams.append((s, probe, w))
    }
    try? await Task.sleep(nanoseconds: UInt64(seconds * 1e9))
    for (s, p, w) in streams {
        try? await s.stopCapture()
        emit("== \(p.name)  (\(Int(w.frame.width))x\(Int(w.frame.height)) pt)  window updates: \(String(format: "%.1f", Double(p.frames) / seconds))/s")
        emit("   changes per second, \(cols)x\(rows) grid (top row first):")
        for r in 0..<rows {
            emit("   " + (0..<cols).map { String(format: "%5.1f", Double(p.changes[r * cols + $0]) / seconds) }.joined())
        }
    }
    exit(0)
}

Task { await run() }
RunLoop.main.run()

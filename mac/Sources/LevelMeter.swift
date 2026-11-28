import AppKit
import SwiftUI

/// Vertical peak meter drawn with plain CALayers and updated directly by the host timer, so level changes never
/// trigger a SwiftUI layout pass (which used to re-measure the whole window 30x/s and starve plugin editors).
/// Scale: -48 dBFS (bottom) to 0 dBFS (top), cyan rising to brass and red near full scale.
final class LevelMeterNSView: NSView {
    static let floorDB: Float = -48
    private let label = CATextLayer()
    private let track = CALayer()
    private let fill = CAGradientLayer() // full height; `mask` reveals the part below the level
    private let reveal = CALayer()
    private var shownDB: Float = -.infinity

    var level: Float = 0 {
        didSet { refresh() }
    }

    init(title: String) {
        super.init(frame: .zero)
        wantsLayer = true
        layer = CALayer()
        label.string = title
        label.font = NSFont.systemFont(ofSize: 10.5, weight: .medium)
        label.fontSize = 10.5
        label.alignmentMode = .center
        label.foregroundColor = NSColor(Rack.inkDim).cgColor
        label.contentsScale = NSScreen.main?.backingScaleFactor ?? 2
        track.backgroundColor = NSColor(Rack.hex(0x0c1e3d)).cgColor
        track.cornerRadius = 3
        track.masksToBounds = true
        fill.colors = [NSColor(Rack.hex(0x3fd0ff)), NSColor(Rack.hex(0x7fe3ff)), NSColor(Rack.brassHi), NSColor(Rack.hex(0xff7a6a))]
            .map(\.cgColor)
        fill.locations = [0, 0.7, 0.88, 1]
        fill.startPoint = CGPoint(x: 0.5, y: 1) // flipped view: y grows downward, so start at the bottom
        fill.endPoint = CGPoint(x: 0.5, y: 0)
        reveal.backgroundColor = NSColor.black.cgColor
        fill.mask = reveal
        track.addSublayer(fill)
        [track, label].forEach { layer!.addSublayer($0) }
    }

    required init?(coder: NSCoder) { fatalError() }

    override var isFlipped: Bool { true }

    override func layout() {
        super.layout()
        CATransaction.begin(); CATransaction.setDisableActions(true)
        let labelH: CGFloat = 14
        let w: CGFloat = 12
        track.frame = CGRect(x: (bounds.width - w) / 2, y: 0, width: w, height: max(0, bounds.height - labelH - 4))
        fill.frame = track.bounds
        label.frame = CGRect(x: 0, y: bounds.height - labelH, width: bounds.width, height: labelH)
        CATransaction.commit()
        shownDB = .nan
        refresh()
    }

    private func refresh() {
        let db = 20 * log10(max(level, 1e-6))
        let rounded = (db * 4).rounded() / 4
        if rounded == shownDB { return } // nothing visible changed
        shownDB = rounded
        CATransaction.begin(); CATransaction.setDisableActions(true)
        let frac = CGFloat(max(0, min(1, (db - Self.floorDB) / -Self.floorDB)))
        let h = fill.bounds.height * frac
        reveal.frame = CGRect(x: 0, y: fill.bounds.height - h, width: fill.bounds.width, height: h)
        CATransaction.commit()
    }
}

/// SwiftUI wrapper. The view registers itself with the model, which pushes levels into it.
struct LevelMeter: NSViewRepresentable {
    let title: String
    let register: (LevelMeterNSView) -> Void
    func makeNSView(context: Context) -> LevelMeterNSView {
        let v = LevelMeterNSView(title: title)
        register(v)
        return v
    }
    func updateNSView(_ nsView: LevelMeterNSView, context: Context) {}
}

/// dBFS marks next to the meters, matching LevelMeterNSView.floorDB.
struct MeterScale: View {
    var body: some View {
        VStack(alignment: .leading) {
            ForEach([0, -12, -24, -36, -48], id: \.self) { db in
                if db != 0 { Spacer(minLength: 0) }
                Text(db == 0 ? "0" : "−\(-db)").font(.system(size: 10).monospacedDigit()).foregroundStyle(Rack.inkDim)
                    .frame(height: 12)
            }
        }
        .padding(.bottom, 12) // label row under the bars
        .padding(.top, -6)
    }
}

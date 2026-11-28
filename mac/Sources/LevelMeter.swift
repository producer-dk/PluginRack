import AppKit
import SwiftUI

/// Peak meter drawn with plain CALayers and updated directly by the host timer, so level changes never
/// trigger a SwiftUI layout pass (which used to re-measure the whole window 30x/s and starve plugin editors).
final class LevelMeterNSView: NSView {
    private let label = CATextLayer()
    let trackLayer = CALayer()
    private var track: CALayer { trackLayer }
    private let bar = CALayer()
    private let value = CATextLayer()
    private var shownDB: Float = -.infinity
    private var shownColor: NSColor = .clear

    var level: Float = 0 {
        didSet { refresh() }
    }

    init(title: String) {
        super.init(frame: .zero)
        wantsLayer = true
        layer = CALayer()
        for t in [label, value] {
            t.font = NSFont.monospacedSystemFont(ofSize: 11, weight: .regular)
            t.fontSize = 11
            t.foregroundColor = NSColor.secondaryLabelColor.cgColor
            t.contentsScale = NSScreen.main?.backingScaleFactor ?? 2
        }
        label.string = title
        value.alignmentMode = .right
        track.cornerRadius = 3
        bar.cornerRadius = 3
        [label, track, bar, value].forEach { layer!.addSublayer($0) }
    }

    required init?(coder: NSCoder) { fatalError() }

    override var intrinsicContentSize: NSSize { NSSize(width: NSView.noIntrinsicMetric, height: 14) }
    override var isFlipped: Bool { true }

    override func layout() {
        super.layout()
        CATransaction.begin(); CATransaction.setDisableActions(true)
        let h = bounds.height
        label.frame = CGRect(x: 0, y: (h - 14) / 2, width: 34, height: 14)
        value.frame = CGRect(x: bounds.width - 60, y: (h - 14) / 2, width: 60, height: 14)
        track.frame = CGRect(x: 42, y: (h - 8) / 2, width: max(0, bounds.width - 42 - 68), height: 8)
        CATransaction.commit()
        shownDB = .nan
        refresh()
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        effectiveAppearance.performAsCurrentDrawingAppearance {
            track.backgroundColor = NSColor.quaternaryLabelColor.cgColor
            label.foregroundColor = NSColor.secondaryLabelColor.cgColor
            value.foregroundColor = NSColor.secondaryLabelColor.cgColor
        }
    }

    private func refresh() {
        let db = 20 * log10(max(level, 1e-6))
        let rounded = (db * 10).rounded() / 10
        if rounded == shownDB { return } // nothing visible changed
        shownDB = rounded
        CATransaction.begin(); CATransaction.setDisableActions(true)
        let frac = CGFloat(max(0, min(1, (db + 60) / 60)))
        var f = track.frame
        f.size.width *= frac
        bar.frame = f
        let color: NSColor = level >= 1 ? .systemRed : (db > -6 ? .systemYellow : .systemGreen)
        if color != shownColor { bar.backgroundColor = color.cgColor; shownColor = color }
        value.string = level > 1e-6 ? String(format: "%.1f", db) : "-∞"
        CATransaction.commit()
    }
}

/// SwiftUI wrapper. The view registers itself with the model, which pushes levels into it.
struct LevelMeter: NSViewRepresentable {
    let title: String
    let register: (LevelMeterNSView) -> Void
    func makeNSView(context: Context) -> LevelMeterNSView {
        let v = LevelMeterNSView(title: title)
        v.trackLayer.backgroundColor = NSColor.quaternaryLabelColor.cgColor
        register(v)
        return v
    }
    func updateNSView(_ nsView: LevelMeterNSView, context: Context) {}
}

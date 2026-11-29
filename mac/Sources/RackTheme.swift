import SwiftUI

/// dk hardware look (same family as dk MASTER): brushed blue anodised face, darker modules with screws,
/// raised name plaques, brass accents. Windows draws the same palette (windows/src/theme.h).
enum Rack {
    static func hex(_ v: UInt32, _ a: Double = 1) -> Color {
        Color(.sRGB, red: Double((v >> 16) & 0xff) / 255, green: Double((v >> 8) & 0xff) / 255,
              blue: Double(v & 0xff) / 255, opacity: a)
    }
    static let face = [hex(0x2a69b8), hex(0x1a4c92), hex(0x10346b), hex(0x0a2350)]
    static let edge = hex(0x061a3d)
    static let module = hex(0x061634, 0.55)
    static let moduleEdge = hex(0x8cbeff, 0.28)
    static let plaqueTop = hex(0x4f86c8), plaqueBottom = hex(0x1d4580)
    static let rowTop = hex(0x1a3e74, 0.9), rowBottom = hex(0x0d244a, 0.9)
    static let buttonTop = hex(0x2c4d7c), buttonBottom = hex(0x142a4c)
    static let well = hex(0x071630)
    static let ink = hex(0xf4ead6), inkDim = hex(0xb9c9e2)
    static let brass = hex(0xe3b46c), brassHi = hex(0xffe7b8), brassLo = hex(0x8a5a2a)
    static let logoBlue = hex(0x7cc8f8)
    static let ledOn = hex(0x6dff9b), ledWarn = hex(0xffb347), ledError = hex(0xff5a4f), ledIdle = hex(0x6b7d99)
}

/// The whole window face: diagonal anodised gradient, fine vertical brushing, soft top-left sheen.
struct RackFace: View {
    var body: some View {
        ZStack {
            LinearGradient(stops: [.init(color: Rack.face[0], location: 0), .init(color: Rack.face[1], location: 0.3),
                                   .init(color: Rack.face[2], location: 0.68), .init(color: Rack.face[3], location: 1)],
                           startPoint: UnitPoint(x: 0, y: 0.2), endPoint: UnitPoint(x: 1, y: 0.8))
            Canvas { ctx, size in // brushing: 1 px light / 2 px dark stripes
                var x: CGFloat = 0
                while x < size.width {
                    ctx.fill(Path(CGRect(x: x, y: 0, width: 1, height: size.height)), with: .color(.white.opacity(0.025)))
                    ctx.fill(Path(CGRect(x: x + 1, y: 0, width: 2, height: size.height)), with: .color(.black.opacity(0.03)))
                    x += 3
                }
            }
            RadialGradient(colors: [.white.opacity(0.16), .clear], center: UnitPoint(x: 0.2, y: 0),
                           startRadius: 0, endRadius: 700)
        }
        .drawingGroup()
        .ignoresSafeArea()
    }
}

/// A recessed module (Plug-in Chain, Output) with a screw in each top corner.
struct RackModule<Content: View>: View {
    @ViewBuilder var content: Content
    var body: some View {
        content
            .padding(12)
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
            .background(
                RoundedRectangle(cornerRadius: 10).fill(Rack.module)
                    .overlay(RoundedRectangle(cornerRadius: 10).strokeBorder(Rack.moduleEdge, lineWidth: 1))
                    .overlay(alignment: .topLeading) { Screw().padding(9) }
                    .overlay(alignment: .topTrailing) { Screw().padding(9) }
            )
    }
}

struct Screw: View {
    var body: some View {
        Circle()
            .fill(RadialGradient(colors: [Rack.hex(0xdfe9f7), Rack.hex(0x6c7f9c), Rack.hex(0x2b3a55)],
                                 center: UnitPoint(x: 0.35, y: 0.35), startRadius: 0, endRadius: 6))
            .frame(width: 9, height: 9)
            .shadow(color: .black.opacity(0.6), radius: 0.5, y: 1)
    }
}

/// Raised name plate at the top of a module.
struct Plaque<Trailing: View>: View {
    let title: String
    var centered = false
    @ViewBuilder var trailing: Trailing
    var body: some View {
        HStack {
            if centered { Spacer() }
            Text(title).font(.system(size: 15, weight: .bold)).foregroundStyle(Rack.brassHi)
            Spacer()
            trailing
        }
        .padding(.horizontal, 12)
        .frame(height: 32)
        .background(
            RoundedRectangle(cornerRadius: 6)
                .fill(LinearGradient(colors: [Rack.plaqueTop, Rack.plaqueBottom], startPoint: .top, endPoint: .bottom))
                .overlay(RoundedRectangle(cornerRadius: 6).strokeBorder(Rack.edge, lineWidth: 1))
                .overlay(RoundedRectangle(cornerRadius: 6).inset(by: 1).stroke(.white.opacity(0.3), lineWidth: 0.5).mask(
                    LinearGradient(colors: [.white, .clear], startPoint: .top, endPoint: .center)))
                .shadow(color: .black.opacity(0.45), radius: 1, y: 1)
        )
        .padding(.horizontal, 18)
    }
}

extension Plaque where Trailing == EmptyView {
    init(title: String, centered: Bool = false) { self.init(title: title, centered: centered) { EmptyView() } }
}

/// Dark blue hardware button. `lit` draws the brass ring used for active toggles (IN) and BYPASS.
struct RackButtonStyle: ButtonStyle {
    var lit = false
    var filled = false // BYPASS engaged: brass face
    var height: CGFloat = 30
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .font(.system(size: 12, weight: .bold))
            .foregroundStyle(filled ? Rack.hex(0x2a1a06) : (lit ? Rack.brassHi : Rack.ink))
            .padding(.horizontal, 12)
            .frame(minHeight: height)
            .background(
                RoundedRectangle(cornerRadius: 7)
                    .fill(filled ? LinearGradient(colors: [Rack.brassHi, Rack.brass], startPoint: .top, endPoint: .bottom)
                                 : LinearGradient(colors: [Rack.buttonTop, Rack.buttonBottom], startPoint: .top, endPoint: .bottom))
                    .overlay(RoundedRectangle(cornerRadius: 7).strokeBorder(lit && !filled ? Rack.brass : Rack.edge, lineWidth: 1))
                    .overlay(RoundedRectangle(cornerRadius: 7).inset(by: 1).stroke(.white.opacity(0.18), lineWidth: 0.5)
                        .mask(LinearGradient(colors: [.white, .clear], startPoint: .top, endPoint: .center)))
                    .shadow(color: .black.opacity(0.5), radius: 1, y: 1)
            )
            .brightness(configuration.isPressed ? -0.08 : 0)
            .contentShape(Rectangle())
    }
}

/// Borderless icon button in the module ink colour (up / down / remove).
struct RackIconButtonStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .font(.system(size: 13, weight: .semibold))
            .foregroundStyle(Rack.inkDim)
            .frame(width: 24, height: 26)
            .contentShape(Rectangle())
            .opacity(configuration.isPressed ? 0.6 : 1)
    }
}

/// Recessed dark field behind pickers and meters.
struct RackWell: ViewModifier {
    func body(content: Content) -> some View {
        content.background(
            RoundedRectangle(cornerRadius: 7).fill(Rack.well)
                .overlay(RoundedRectangle(cornerRadius: 7).strokeBorder(.black.opacity(0.5), lineWidth: 1))
                .shadow(color: .white.opacity(0.1), radius: 0, y: 1)
        )
    }
}

struct LED: View {
    let color: Color
    var lit = true
    var body: some View {
        Circle().fill(color).frame(width: 9, height: 9)
            .shadow(color: lit ? color : .clear, radius: 4)
    }
}

/// Brass slot number.
struct BrassBadge: View {
    let text: String
    var dim = false
    var body: some View {
        Text(text)
            .font(.system(size: 12, weight: .bold).monospacedDigit())
            .foregroundStyle(Rack.hex(0x2a1a06))
            .frame(width: 26, height: 26)
            .background(Circle().fill(RadialGradient(colors: [Rack.brassHi, Rack.brass, Rack.brassLo],
                                                     center: UnitPoint(x: 0.35, y: 0.3), startRadius: 0, endRadius: 18)))
            .shadow(color: .black.opacity(0.6), radius: 1, y: 1)
            .saturation(dim ? 0.2 : 1)
    }
}

/// Master gain knob: drag up/down (Shift for fine), scroll, double-click resets to 0 dB.
struct BrassKnob: View {
    @Binding var value: Double
    let range: ClosedRange<Double>
    var diameter: CGFloat = 78
    @State private var dragStart: Double?

    /// Pointer angle: 0 dB straight up, the ends of the range at ±135° (each side scaled on its own).
    private var angle: Double {
        if value >= 0 { return range.upperBound > 0 ? 135 * value / range.upperBound : 0 }
        return range.lowerBound < 0 ? -135 * value / range.lowerBound : 0
    }

    var body: some View {
        ZStack {
            Circle().fill(AngularGradient(colors: [Rack.brassHi, Rack.brass, Rack.brassLo, Rack.brass, Rack.brassHi],
                                          center: .center, angle: .degrees(210)))
                .shadow(color: .black.opacity(0.6), radius: 3, y: 3)
            Circle().stroke(Rack.hex(0x040e22, 0.6), lineWidth: 4).padding(-2)
            Circle().fill(RadialGradient(colors: [Rack.hex(0x5a6b86), Rack.hex(0x1b2436)],
                                         center: UnitPoint(x: 0.35, y: 0.3), startRadius: 0, endRadius: diameter * 0.45))
                .padding(diameter * 0.115)
            Capsule().fill(Rack.ink).frame(width: 3, height: diameter * 0.23)
                .offset(y: -diameter * 0.27)
                .rotationEffect(.degrees(angle))
        }
        .frame(width: diameter, height: diameter)
        .contentShape(Circle())
        .gesture(DragGesture(minimumDistance: 1)
            .onChanged { g in
                if dragStart == nil { dragStart = value }
                let fine = NSEvent.modifierFlags.contains(.shift) ? 0.2 : 1
                let span = range.upperBound - range.lowerBound
                let v = (dragStart ?? value) - Double(g.translation.height) / 200 * span * fine
                value = min(range.upperBound, max(range.lowerBound, (v * 10).rounded() / 10))
            }
            .onEnded { _ in dragStart = nil })
        .onTapGesture(count: 2) { value = 0 }
        .help(tr("Drag up or down (Shift: fine, double-click: 0 dB)", "위아래로 드래그 (Shift: 미세 조절, 더블클릭: 0 dB)"))
        .accessibilityElement()
        .accessibilityLabel("Gain")
        .accessibilityValue(String(format: "%+.1f dB", value))
        .accessibilityAdjustableAction { dir in
            value = min(range.upperBound, max(range.lowerBound, value + (dir == .increment ? 0.5 : -0.5)))
        }
    }
}

/// Instagram mark: warm gradient tile with the camera outline.
struct InstagramGlyph: View {
    var body: some View {
        ZStack {
            RoundedRectangle(cornerRadius: 5)
                .fill(LinearGradient(colors: [Rack.hex(0xfeda75), Rack.hex(0xfa7e1e), Rack.hex(0xd62976), Rack.hex(0x962fbf),
                                              Rack.hex(0x4f5bd5)], startPoint: .bottomLeading, endPoint: .topTrailing))
            RoundedRectangle(cornerRadius: 3.5).stroke(.white, lineWidth: 1.5).frame(width: 12, height: 12)
            Circle().stroke(.white, lineWidth: 1.5).frame(width: 5.5, height: 5.5)
            Circle().fill(.white).frame(width: 1.8, height: 1.8).offset(x: 3.4, y: -3.4)
        }
        .frame(width: 19, height: 19)
        .accessibilityLabel("Instagram")
    }
}

/// "dk PLUG-IN-RACK" wordmark + YouTube + Instagram + credit, along the bottom of the face.
struct RackFooter: View {
    var body: some View {
        HStack(spacing: 14) {
            (Text("dk ").foregroundStyle(Rack.ink) + Text("PLUG-IN-RACK").foregroundStyle(Rack.logoBlue))
                .font(.system(size: 22, weight: .heavy))
            Link(destination: URL(string: "https://www.youtube.com/@Producerdk")!) {
                ZStack {
                    RoundedRectangle(cornerRadius: 4).fill(Rack.hex(0xff2a2a)).frame(width: 24, height: 17)
                    Image(systemName: "play.fill").font(.system(size: 8)).foregroundStyle(.white)
                }
            }
            .help("Producer dk YouTube")
            Link(destination: URL(string: "https://www.instagram.com/4delight/")!) { InstagramGlyph() }
                .help("Producer dk Instagram")
            Text("v\(rackVersion)").font(.system(size: 11).monospacedDigit()).foregroundStyle(Rack.inkDim)
                .padding(.leading, 2)
            #if !APP_STORE
            UpdatePill()
            #endif
            Spacer()
            (Text("Produced by ").foregroundStyle(Rack.inkDim) + Text("Producer dk").foregroundStyle(Rack.brassHi).bold())
                .font(.system(size: 13))
        }
        .padding(.horizontal, 22)
        .frame(height: 50)
        .overlay(alignment: .top) { Rectangle().fill(.black.opacity(0.35)).frame(height: 1) }
    }
}

#if !APP_STORE
/// Brass pill after the version when a newer release exists (or while it downloads / installs).
struct UpdatePill: View {
    @ObservedObject private var updater = Updater.shared
    var body: some View {
        if let text = updater.pillText {
            Button { updater.pillClicked() } label: {
                Text(text)
                    .font(.system(size: 11, weight: .semibold).monospacedDigit())
                    .foregroundStyle(Rack.hex(0x2a1a08))
                    .padding(.horizontal, 10)
                    .frame(height: 20)
                    .background(Capsule().fill(LinearGradient(colors: [Rack.brassHi, Rack.hex(0xc58a43)], startPoint: .top, endPoint: .bottom)))
                    .overlay(Capsule().strokeBorder(Rack.hex(0x8a5a2a), lineWidth: 1))
            }
            .buttonStyle(.plain)
            .help(tr("A newer version of \(rackProductName) is available", "\(rackProductName) 새 버전이 나왔어요"))
        }
    }
}
#endif

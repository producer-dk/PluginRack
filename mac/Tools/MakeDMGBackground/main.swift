// Renders the DMG window background (640x400 pt) at the scale given in argv[2] into argv[1].
// Layout must match release.sh: app icon centered at (160,170), Applications at (480,170), Finder coords from top-left.
import AppKit

let out = CommandLine.arguments[1]
let scale = CGFloat(Double(CommandLine.arguments[2]) ?? 1)
let W: CGFloat = 640, H: CGFloat = 400
let cs = CGColorSpace(name: CGColorSpace.sRGB)!
let ctx = CGContext(data: nil, width: Int(W * scale), height: Int(H * scale), bitsPerComponent: 8, bytesPerRow: 0,
                    space: cs, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
ctx.scaleBy(x: scale, y: scale)
// Flip so y grows downward like Finder's icon coordinates.
ctx.translateBy(x: 0, y: H); ctx.scaleBy(x: 1, y: -1)
NSGraphicsContext.current = NSGraphicsContext(cgContext: ctx, flipped: true)

func rgb(_ r: CGFloat, _ g: CGFloat, _ b: CGFloat, _ a: CGFloat = 1) -> CGColor {
    CGColor(srgbRed: r / 255, green: g / 255, blue: b / 255, alpha: a)
}

// Background: soft light gradient with a faint amber glow behind the arrow.
let bg = CGGradient(colorsSpace: cs, colors: [rgb(250, 250, 252), rgb(232, 233, 238)] as CFArray, locations: [0, 1])!
ctx.drawLinearGradient(bg, start: .zero, end: CGPoint(x: 0, y: H), options: [])
let glow = CGGradient(colorsSpace: cs, colors: [rgb(255, 159, 10, 0.10), rgb(255, 159, 10, 0)] as CFArray, locations: [0, 1])!
ctx.drawRadialGradient(glow, startCenter: CGPoint(x: 320, y: 170), startRadius: 0,
                       endCenter: CGPoint(x: 320, y: 170), endRadius: 220, options: [])

// Faint signal line across, echoing the app icon.
let line = CGMutablePath()
line.move(to: CGPoint(x: 0, y: 372)); line.addLine(to: CGPoint(x: 268, y: 372))
for (x, dy) in [(280.0, -8.0), (292, 10), (304, -14), (316, 16), (328, -10), (340, 6)] {
    line.addLine(to: CGPoint(x: x, y: 372 + dy))
}
line.addLine(to: CGPoint(x: 352, y: 372)); line.addLine(to: CGPoint(x: W, y: 372))
ctx.addPath(line); ctx.setStrokeColor(rgb(255, 159, 10, 0.35)); ctx.setLineWidth(2)
ctx.setLineJoin(.round); ctx.setLineCap(.round); ctx.strokePath()

// Arrow between the two icons.
let amber = rgb(255, 149, 0)
let y: CGFloat = 170, x0: CGFloat = 256, x1: CGFloat = 384
ctx.setStrokeColor(amber); ctx.setLineWidth(6)
ctx.move(to: CGPoint(x: x0, y: y)); ctx.addLine(to: CGPoint(x: x1 - 14, y: y)); ctx.strokePath()
ctx.setFillColor(amber)
ctx.move(to: CGPoint(x: x1 + 6, y: y))
ctx.addLine(to: CGPoint(x: x1 - 22, y: y - 18))
ctx.addLine(to: CGPoint(x: x1 - 22, y: y + 18))
ctx.closePath(); ctx.fillPath()

func draw(_ s: String, size: CGFloat, weight: NSFont.Weight, color: NSColor, y: CGFloat) {
    let p = NSMutableParagraphStyle(); p.alignment = .center
    let a: [NSAttributedString.Key: Any] = [.font: NSFont.systemFont(ofSize: size, weight: weight),
                                            .foregroundColor: color, .paragraphStyle: p]
    NSAttributedString(string: s, attributes: a).draw(in: CGRect(x: 0, y: y, width: W, height: size * 1.6))
}

draw("PluginRack 설치", size: 22, weight: .bold, color: NSColor(white: 0.12, alpha: 1), y: 30)
draw("PluginRack 아이콘을 Applications 폴더로 드래그하세요", size: 14, weight: .medium,
     color: NSColor(white: 0.30, alpha: 1), y: 64)
draw("처음 열 때 확인 창이 뜨면, 응용 프로그램 폴더에서 PluginRack을 우클릭 → 열기를 선택하세요.",
     size: 11.5, weight: .regular, color: NSColor(white: 0.45, alpha: 1), y: 300)
draw("macOS 14.4 이상 · Apple Silicon", size: 11, weight: .regular, color: NSColor(white: 0.58, alpha: 1), y: 322)

let rep = NSBitmapImageRep(cgImage: ctx.makeImage()!)
rep.size = NSSize(width: W, height: H)
try! rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: out))

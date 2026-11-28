// Renders the PluginRack "dk" app icon at 1024x1024 into the PNG path given as argv[1].
import AppKit

let S: CGFloat = 1024
let out = CommandLine.arguments[1]
let cs = CGColorSpace(name: CGColorSpace.sRGB)!
let ctx = CGContext(data: nil, width: Int(S), height: Int(S), bitsPerComponent: 8, bytesPerRow: 0,
                    space: cs, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
NSGraphicsContext.current = NSGraphicsContext(cgContext: ctx, flipped: false)

func rgb(_ r: CGFloat, _ g: CGFloat, _ b: CGFloat, _ a: CGFloat = 1) -> CGColor {
    CGColor(srgbRed: r / 255, green: g / 255, blue: b / 255, alpha: a)
}

// macOS icon grid: 824pt body centered, ~185pt corner radius, soft drop shadow.
let body = CGRect(x: 100, y: 100, width: 824, height: 824)
let shape = CGPath(roundedRect: body, cornerWidth: 186, cornerHeight: 186, transform: nil)

ctx.saveGState()
ctx.setShadow(offset: CGSize(width: 0, height: -12), blur: 28, color: rgb(0, 0, 0, 0.35))
ctx.addPath(shape); ctx.setFillColor(rgb(20, 20, 24)); ctx.fillPath()
ctx.restoreGState()

// Body: dark graphite vertical gradient.
ctx.saveGState()
ctx.addPath(shape); ctx.clip()
let bg = CGGradient(colorsSpace: cs, colors: [rgb(46, 47, 54), rgb(16, 16, 20)] as CFArray, locations: [0, 1])!
ctx.drawLinearGradient(bg, start: CGPoint(x: 0, y: body.maxY), end: CGPoint(x: 0, y: body.minY), options: [])

// Signal line across the lower third: flat, then a small waveform, in amber.
let amber = rgb(255, 159, 10)
let y0: CGFloat = 300
let wave = CGMutablePath()
wave.move(to: CGPoint(x: body.minX, y: y0))
wave.addLine(to: CGPoint(x: 330, y: y0))
let pts: [(CGFloat, CGFloat)] = [(370, 60), (410, -80), (450, 110), (490, -130), (530, 90), (570, -50), (610, 25)]
for (x, dy) in pts { wave.addLine(to: CGPoint(x: x, y: y0 + dy)) }
wave.addLine(to: CGPoint(x: 650, y: y0))
wave.addLine(to: CGPoint(x: body.maxX, y: y0))
ctx.setLineJoin(.round); ctx.setLineCap(.round)
ctx.saveGState()
ctx.setShadow(offset: .zero, blur: 30, color: rgb(255, 159, 10, 0.55))
ctx.addPath(wave); ctx.setStrokeColor(amber); ctx.setLineWidth(18); ctx.strokePath()
ctx.restoreGState()

// Top sheen.
let sheen = CGGradient(colorsSpace: cs, colors: [rgb(255, 255, 255, 0.10), rgb(255, 255, 255, 0)] as CFArray, locations: [0, 1])!
ctx.drawLinearGradient(sheen, start: CGPoint(x: 0, y: body.maxY), end: CGPoint(x: 0, y: body.midY), options: [])
ctx.restoreGState()

// Inner hairline border.
ctx.addPath(CGPath(roundedRect: body.insetBy(dx: 2, dy: 2), cornerWidth: 184, cornerHeight: 184, transform: nil))
ctx.setStrokeColor(rgb(255, 255, 255, 0.10)); ctx.setLineWidth(4); ctx.strokePath()

// "dk" wordmark, heavy rounded, white, sitting above the signal line.
var font = NSFont.systemFont(ofSize: 430, weight: .heavy)
if let d = font.fontDescriptor.withDesign(.rounded), let f = NSFont(descriptor: d, size: 430) { font = f }
let para = NSMutableParagraphStyle(); para.alignment = .center
let attrs: [NSAttributedString.Key: Any] = [
    .font: font, .foregroundColor: NSColor.white, .kern: -18, .paragraphStyle: para,
]
let text = NSAttributedString(string: "dk", attributes: attrs)
let size = text.size()
ctx.saveGState()
ctx.setShadow(offset: CGSize(width: 0, height: -6), blur: 16, color: rgb(0, 0, 0, 0.45))
text.draw(at: CGPoint(x: (S - size.width) / 2, y: 430 - font.descender * 0.0))
ctx.restoreGState()

let img = ctx.makeImage()!
let rep = NSBitmapImageRep(cgImage: img)
try! rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: out))
print("wrote \(out)")

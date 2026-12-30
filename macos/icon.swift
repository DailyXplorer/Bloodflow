import AppKit

let out = CommandLine.arguments[1]
let side = 1024
let space = CGColorSpace(name: CGColorSpace.sRGB)!
let ctx = CGContext(data: nil, width: side, height: side, bitsPerComponent: 8, bytesPerRow: 0, space: space, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!

func rgb(_ hex: Int, _ alpha: CGFloat = 1) -> CGColor {
    CGColor(srgbRed: CGFloat(hex >> 16 & 255) / 255, green: CGFloat(hex >> 8 & 255) / 255, blue: CGFloat(hex & 255) / 255, alpha: alpha)
}

func fade(_ from: CGColor, _ to: CGColor) -> CGGradient {
    CGGradient(colorsSpace: space, colors: [from, to] as CFArray, locations: [0, 1])!
}

func place(_ x: CGFloat, _ y: CGFloat) -> CGPoint {
    CGPoint(x: 512 + (x - 128) * 2.45, y: 512 - (y - 126) * 2.45)
}

func fill(_ path: CGPath, _ colors: CGGradient) {
    let box = path.boundingBox
    ctx.saveGState()
    ctx.addPath(path)
    ctx.clip()
    ctx.drawLinearGradient(colors, start: CGPoint(x: box.midX, y: box.maxY), end: CGPoint(x: box.midX, y: box.minY), options: [])
    ctx.restoreGState()
}

func cast(_ path: CGPath, y: CGFloat, blur: CGFloat, alpha: CGFloat) {
    ctx.saveGState()
    ctx.setShadow(offset: CGSize(width: 0, height: y), blur: blur, color: rgb(0x000000, alpha))
    ctx.addPath(path)
    ctx.setFillColor(rgb(0x1f1f22))
    ctx.fillPath()
    ctx.restoreGState()
}

let plate = CGPath(roundedRect: CGRect(x: 100, y: 100, width: 824, height: 824), cornerWidth: 186, cornerHeight: 186, transform: nil)
cast(plate, y: -12, blur: 24, alpha: 0.32)
fill(plate, fade(rgb(0x37393f), rgb(0x131316)))

ctx.saveGState()
ctx.addPath(plate)
ctx.clip()
let lamp = CGPoint(x: 330, y: 860)
ctx.drawRadialGradient(fade(rgb(0xffffff, 0.1), rgb(0xffffff, 0)), startCenter: lamp, startRadius: 0, endCenter: lamp, endRadius: 620, options: [])
ctx.addPath(plate)
ctx.setStrokeColor(rgb(0xffffff, 0.1))
ctx.setLineWidth(6)
ctx.strokePath()
ctx.restoreGState()

let drop = CGMutablePath()
drop.move(to: place(120, 21))
drop.addCurve(to: place(136, 21), control1: place(124.5, 16.5), control2: place(131.5, 16.5))
drop.addCurve(to: place(212, 154), control1: place(172, 57), control2: place(212, 100))
drop.addArc(center: place(128, 154), radius: 84 * 2.45, startAngle: 0, endAngle: .pi, clockwise: true)
drop.addCurve(to: place(120, 21), control1: place(44, 100), control2: place(84, 57))
drop.closeSubpath()
cast(drop, y: -10, blur: 28, alpha: 0.35)
fill(drop, fade(rgb(0x3d9efa), rgb(0x0064e0)))

let mark = CGMutablePath()
mark.addLines(between: [place(110, 124), place(110, 184), place(160, 154)])
mark.closeSubpath()
ctx.addPath(mark)
ctx.setLineJoin(.round)
ctx.setLineWidth(14 * 2.45)
ctx.setFillColor(rgb(0xffffff))
ctx.setStrokeColor(rgb(0xffffff))
ctx.drawPath(using: .fillStroke)

let picture = NSBitmapImageRep(cgImage: ctx.makeImage()!)
try! picture.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: out))

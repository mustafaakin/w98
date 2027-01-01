// Draws the w98 app icon: a beige CRT showing a pixel-art "98" over a sunset.
// Usage: swift tools/icon.swift out.png [mac]
// Default is a full-bleed square for iOS; "mac" draws the rounded tile with a margin.
import CoreGraphics
import Foundation
import ImageIO

let args = CommandLine.arguments
guard args.count >= 2 else { print("usage: swift tools/icon.swift out.png [mac]"); exit(2) }
let mac = args.count > 2 && args[2] == "mac"
let S = 1024
let cs = CGColorSpace(name: CGColorSpace.sRGB)!
let c = CGContext(data: nil, width: S, height: S, bitsPerComponent: 8, bytesPerRow: 0, space: cs,
                  bitmapInfo: (mac ? CGImageAlphaInfo.premultipliedLast : CGImageAlphaInfo.noneSkipLast).rawValue)!
c.translateBy(x: 0, y: CGFloat(S)); c.scaleBy(x: 1, y: -1)

func col(_ h: UInt32, _ a: CGFloat = 1) -> CGColor {
    CGColor(colorSpace: cs, components: [CGFloat(h >> 16 & 255) / 255, CGFloat(h >> 8 & 255) / 255, CGFloat(h & 255) / 255, a])!
}
func rr(_ x: CGFloat, _ y: CGFloat, _ w: CGFloat, _ h: CGFloat, _ r: CGFloat) -> CGPath {
    CGPath(roundedRect: CGRect(x: x, y: y, width: w, height: h), cornerWidth: r, cornerHeight: r, transform: nil)
}
func fill(_ p: CGPath, _ k: UInt32, _ a: CGFloat = 1) { c.addPath(p); c.setFillColor(col(k, a)); c.fillPath() }
func rect(_ x: CGFloat, _ y: CGFloat, _ w: CGFloat, _ h: CGFloat, _ k: UInt32, _ a: CGFloat = 1) {
    c.setFillColor(col(k, a)); c.fill(CGRect(x: x, y: y, width: w, height: h))
}
func grad(_ p: CGPath, _ ks: [UInt32]) {
    let b = p.boundingBox
    c.saveGState(); c.addPath(p); c.clip()
    let g = CGGradient(colorsSpace: cs, colors: ks.map { col($0) } as CFArray, locations: nil)!
    c.drawLinearGradient(g, start: CGPoint(x: b.midX, y: b.minY), end: CGPoint(x: b.midX, y: b.maxY), options: [])
    c.restoreGState()
}
func shadowed(_ p: CGPath, _ k: UInt32, _ blur: CGFloat, _ dy: CGFloat, _ a: CGFloat) {
    c.saveGState(); c.setShadow(offset: CGSize(width: 0, height: -dy), blur: blur, color: col(0, a)); fill(p, k); c.restoreGState()
}

// Background.
let full = CGRect(x: 0, y: 0, width: 1024, height: 1024)
if mac {
    let tile = rr(100, 100, 824, 824, 185)
    shadowed(tile, 0x0b4f5c, 24, 12, 0.35)
    c.addPath(tile); c.clip()
    grad(tile, [0x1fb5ad, 0x0b6f80, 0x0a3550])
    c.translateBy(x: 100, y: 100); c.scaleBy(x: 824.0 / 1024, y: 824.0 / 1024)
} else {
    grad(CGPath(rect: full, transform: nil), [0x1fb5ad, 0x0b6f80, 0x0a3550])
}
// Soft glow behind the monitor.
let glow = CGGradient(colorsSpace: cs, colors: [col(0xffffff, 0.18), col(0xffffff, 0)] as CFArray, locations: [0, 1])!
c.drawRadialGradient(glow, startCenter: CGPoint(x: 512, y: 420), startRadius: 0, endCenter: CGPoint(x: 512, y: 420), endRadius: 520, options: [])

// Stand.
grad(rr(430, 740, 164, 90, 12), [0x8f8876, 0xc4bda8])
let foot = rr(300, 812, 424, 78, 30)
shadowed(foot, 0xbdb6a2, 30, 14, 0.4)
grad(foot, [0xeee9d8, 0xb9b19b])

// Case.
let body = rr(140, 150, 744, 620, 76)
shadowed(body, 0xd8d2c0, 50, 24, 0.45)
grad(body, [0xf7f3e6, 0xd9d2bd, 0xc6bea8])
fill(rr(196, 204, 632, 446, 44), 0x8a8472)
let scr = rr(210, 218, 604, 418, 34)
grad(scr, [0x1a1440, 0x3b1d6e, 0x8a2f7d])

c.saveGState(); c.addPath(scr); c.clip()
// Perspective floor.
let horizon: CGFloat = 520
rect(210, horizon, 604, 120, 0x140c33, 0.85)
c.setStrokeColor(col(0x3fe0d0, 0.55)); c.setLineWidth(4)
for i in -8...8 { c.move(to: CGPoint(x: 512 + CGFloat(i) * 34, y: horizon)); c.addLine(to: CGPoint(x: 512 + CGFloat(i) * 110, y: 640)) }
for y in [horizon, 540, 568, 606] as [CGFloat] { c.move(to: CGPoint(x: 200, y: y)); c.addLine(to: CGPoint(x: 824, y: y)) }
c.strokePath()

// Pixel-art "98".
let glyphs: [[String]] = [
    [".###.", "##.##", "##.##", ".####", "...##", "##.##", ".###."],
    [".###.", "##.##", "##.##", ".###.", "##.##", "##.##", ".###."],
]
let p: CGFloat = 34, ox = 512 - 5.5 * p, oy: CGFloat = 262
let rows: [UInt32] = [0xfff3b0, 0xffe08a, 0xffc96b, 0xffb05c, 0xff9a5c, 0xff8466, 0xff7078]
for pass in 0..<2 {
    for (gi, g) in glyphs.enumerated() {
        for (r, row) in g.enumerated() {
            for (k, ch) in row.enumerated() where ch == "#" {
                let x = ox + CGFloat(gi * 6 + k) * p, y = oy + CGFloat(r) * p
                if pass == 0 { rect(x + 12, y + 12, p, p, 0x0a0420, 0.6) }
                else { rect(x, y, p + 0.5, p + 0.5, rows[r]) }
            }
        }
    }
}
for y in stride(from: 218, to: 640, by: 8) { rect(210, CGFloat(y), 604, 3, 0, 0.10) }
// Glass sheen.
let sheen = CGMutablePath()
sheen.addLines(between: [CGPoint(x: 210, y: 218), CGPoint(x: 520, y: 218), CGPoint(x: 210, y: 470)]); sheen.closeSubpath()
fill(sheen, 0xffffff, 0.07)
c.restoreGState()

// Vents and power light.
for i in 0..<5 { fill(rr(222 + CGFloat(i) * 40, 700, 24, 14, 7), 0xa69e88) }
fill(CGPath(ellipseIn: CGRect(x: 744, y: 691, width: 32, height: 32), transform: nil), 0x2fd6a0)

let dest = CGImageDestinationCreateWithURL(URL(fileURLWithPath: args[1]) as CFURL, "public.png" as CFString, 1, nil)!
CGImageDestinationAddImage(dest, c.makeImage()!, nil)
exit(CGImageDestinationFinalize(dest) ? 0 : 1)

import SwiftUI
import UIKit

/// The always-visible way out of a game. It lives above the touch surface, so hiding the controls,
/// raising the keyboard or waiting for the first frame never takes it away.
final class HomeButton: UIControl {
    static let fill = UIColor(red: 0.25, green: 0.85, blue: 0.80, alpha: 1)
    var onOpen: (() -> Void)?
    private let icon = UIImageView(), label = UILabel()
    private var wide = false

    init() {
        super.init(frame: CGRect(x: 0, y: 0, width: 60, height: 64))
        backgroundColor = HomeButton.fill
        layer.cornerCurve = .continuous
        layer.borderColor = UIColor.white.cgColor; layer.borderWidth = 2
        layer.shadowColor = UIColor.black.cgColor; layer.shadowOpacity = 0.8; layer.shadowRadius = 6; layer.shadowOffset = CGSize(width: 0, height: 2)
        icon.tintColor = .black; icon.contentMode = .center
        label.text = "HOME"; label.textColor = .black; label.textAlignment = .center
        for v in [icon, label] { v.isUserInteractionEnabled = false; addSubview(v) }
        isAccessibilityElement = true; accessibilityTraits = .button
        accessibilityIdentifier = "menu"; accessibilityLabel = "Home menu"
        accessibilityHint = "Pauses the game and lets you quit to the library"
        addAction(UIAction { [weak self] _ in self?.onOpen?() }, for: .touchUpInside)
    }
    required init?(coder: NSCoder) { fatalError() }

    var rest: CGFloat = 1 { didSet { if !isHighlighted { alpha = rest } } }
    var onWake: (() -> Void)?
    override var isHighlighted: Bool { didSet { if isHighlighted { onWake?() }; alpha = isHighlighted ? 0.7 : rest } }
    override func point(inside p: CGPoint, with e: UIEvent?) -> Bool { bounds.insetBy(dx: -8, dy: -8).contains(p) }
    override func accessibilityActivate() -> Bool { onOpen?(); return true }

    /// Top right corner: a wide pill when the rail or the top bar has room, otherwise a compact tile.
    /// TouchSurface leaves this space free.
    /// Side inset for corner buttons on a phone, clear of the rounded corners.
    static var phoneEdge: CGFloat = 24
    static func frame(in b: CGRect, image img: CGRect) -> CGRect {
        if Device.phone { return CGRect(x: b.width - phoneEdge - 50, y: 12, width: 50, height: 50) }
        if b.height > b.width * 1.1 { return CGRect(x: b.width - 128, y: 14, width: 116, height: 52) }
        let rail = b.width - img.maxX
        if rail >= 136 { return CGRect(x: b.width - rail / 2 - 62, y: 12, width: 124, height: 52) }
        if rail >= 58 { return CGRect(x: b.width - rail / 2 - 30, y: 12, width: 60, height: 66) }
        return CGRect(x: b.width - 72, y: 12, width: 60, height: 66)
    }

    func place(in b: CGRect, image img: CGRect) {
        let f = HomeButton.frame(in: b, image: img)
        guard f != frame || icon.image == nil else { return }
        frame = f; wide = f.width > 100
        if Device.phone {
            let font = UIFont.systemFont(ofSize: 10, weight: .heavy)
            label.font = font.fontDescriptor.withDesign(.rounded).map { UIFont(descriptor: $0, size: 10) } ?? font
            icon.image = UIImage(systemName: "house.fill", withConfiguration: UIImage.SymbolConfiguration(pointSize: 18, weight: .bold))
            layer.cornerRadius = 13
            icon.frame = CGRect(x: 0, y: 5, width: f.width, height: 26)
            label.frame = CGRect(x: 0, y: 31, width: f.width, height: 13)
            return
        }
        let font = UIFont.systemFont(ofSize: wide ? 17 : 13, weight: .heavy)
        label.font = font.fontDescriptor.withDesign(.rounded).map { UIFont(descriptor: $0, size: font.pointSize) } ?? font
        icon.image = UIImage(systemName: "house.fill", withConfiguration: UIImage.SymbolConfiguration(pointSize: wide ? 20 : 24, weight: .bold))
        layer.cornerRadius = wide ? f.height / 2 : 16
        if wide {
            icon.frame = CGRect(x: 12, y: 0, width: 30, height: f.height)
            label.frame = CGRect(x: 42, y: 0, width: f.width - 54, height: f.height)
        } else {
            icon.frame = CGRect(x: 0, y: 8, width: f.width, height: 32)
            label.frame = CGRect(x: 0, y: 41, width: f.width, height: 16)
        }
    }
}

/// One-time callout beside the Home button. Touches pass through it.
final class HomeHint: UIView {
    private let box = UIView(), arrow = CAShapeLayer()
    private let title = UILabel(), body = UILabel()

    static func key(kids: Bool) -> String { kids ? "homeHintKids" : "homeHint" }
    static func due(kids: Bool) -> Bool {
        if let t = TestEnv.env["W98_HINT"] { return t == "1" }
        if TestEnv.freshSaves || TestEnv.capture || !TestEnv.games.isEmpty { return false }
        return !UserDefaults.standard.bool(forKey: key(kids: kids))
    }

    init(kids: Bool) {
        super.init(frame: .zero)
        isUserInteractionEnabled = false
        UserDefaults.standard.set(true, forKey: HomeHint.key(kids: kids))
        box.backgroundColor = UIColor(white: 0.1, alpha: 0.96); box.layer.cornerRadius = 16
        box.layer.borderColor = HomeButton.fill.cgColor; box.layer.borderWidth = 2
        arrow.fillColor = HomeButton.fill.cgColor
        layer.addSublayer(arrow); addSubview(box)
        title.text = "Leave any game from here"; title.font = .systemFont(ofSize: 18, weight: .bold); title.textColor = .white
        body.text = (kids ? "Tap HOME, then press and hold Quit to library. The hold keeps small hands from quitting by accident.\n\n"
                          : "Tap HOME to pause or quit to the library.\n\n")
            + "Also opens with a swipe down from the top edge, View + Menu (or Home) on a controller, or ⌘P on a keyboard."
        body.font = .systemFont(ofSize: 15); body.textColor = UIColor(white: 1, alpha: 0.85); body.numberOfLines = 0
        box.addSubview(title); box.addSubview(body)
        accessibilityIdentifier = "homeHint"
    }
    required init?(coder: NSCoder) { fatalError() }

    func place(near b: CGRect, in area: CGRect) {
        frame = area
        let w: CGFloat = min(340, area.width - 24)
        let th = body.sizeThatFits(CGSize(width: w - 36, height: 400)).height
        let h = 16 + 24 + 8 + th + 16
        let below = area.height > area.width * 1.1 || Device.phone
        let o = below ? CGPoint(x: area.width - w - (Device.phone ? 60 : 12), y: b.maxY + 16) : CGPoint(x: b.minX - w - 16, y: b.minY)
        box.frame = CGRect(origin: o, size: CGSize(width: w, height: h))
        title.frame = CGRect(x: 18, y: 16, width: w - 36, height: 24)
        body.frame = CGRect(x: 18, y: 48, width: w - 36, height: th)
        let p = UIBezierPath()
        if below {
            p.move(to: CGPoint(x: b.midX, y: b.maxY + 4)); p.addLine(to: CGPoint(x: b.midX + 12, y: o.y + 1)); p.addLine(to: CGPoint(x: b.midX - 12, y: o.y + 1))
        } else {
            let x = box.frame.maxX - 1
            p.move(to: CGPoint(x: b.minX - 4, y: b.midY)); p.addLine(to: CGPoint(x: x, y: b.midY - 12)); p.addLine(to: CGPoint(x: x, y: b.midY + 12))
        }
        p.close(); arrow.path = p.cgPath
    }
}

/// Backup way into the menu: one finger swiping down from the middle of the top edge.
final class HomeSwipe: UIGestureRecognizer {
    var allowed: () -> Bool = { true }
    var onSwipe: (() -> Void)?
    private var start: CGPoint?

    init() {
        super.init(target: nil, action: nil)
        allowedTouchTypes = [NSNumber(value: UITouch.TouchType.direct.rawValue)]
        cancelsTouchesInView = true
    }
    static func accepts(_ p: CGPoint, in b: CGRect) -> Bool { p.y < 28 && p.x > b.width * 0.2 && p.x < b.width * 0.8 }
    static func done(_ d: CGPoint) -> Bool { d.y > 110 && d.y > abs(d.x) * 2 }

    override func touchesBegan(_ ts: Set<UITouch>, with e: UIEvent) {
        guard start == nil, ts.count == 1, let v = view, let t = ts.first, allowed(),
              HomeSwipe.accepts(t.location(in: v), in: v.bounds) else { if state == .possible { state = .failed }; return }
        start = t.location(in: v)
    }
    override func touchesMoved(_ ts: Set<UITouch>, with e: UIEvent) {
        guard state == .possible, let s = start, let v = view, let t = ts.first else { return }
        let p = t.location(in: v), d = CGPoint(x: p.x - s.x, y: p.y - s.y)
        if abs(d.x) > 70 { state = .failed }
        else if HomeSwipe.done(d) { state = .ended; onSwipe?() }
    }
    override func touchesEnded(_ ts: Set<UITouch>, with e: UIEvent) { if state == .possible { state = .failed } }
    override func touchesCancelled(_ ts: Set<UITouch>, with e: UIEvent) { if state == .possible { state = .failed } }
    override func reset() { start = nil }
}

/// Controller shortcuts for the menu: View + Menu together, or holding Menu on pads without a View button.
struct HomeCombo {
    private var since = 0.0
    mutating func check(_ bits: UInt32, pressed: UInt32, hasBack: Bool) -> Bool {
        if bits & 0xC0 == 0xC0 && pressed & 0xC0 != 0 { return true }
        guard !hasBack, bits & 0x80 != 0 else { since = 0; return false }
        let now = CACurrentMediaTime()
        if pressed & 0x80 != 0 { since = now }
        if since > 0 && now - since > 1 { since = 0; return true }
        return false
    }
}

/// Kids' layouts: quitting takes a deliberate press and hold, spelled out on the button.
struct HoldToQuit: View {
    let action: () -> Void
    @State private var progress: CGFloat = 0
    @State private var nudge = false
    private let time = 1.2

    var body: some View {
        HStack(spacing: 12) {
            Image(systemName: "house.fill").font(.title3)
            VStack(alignment: .leading, spacing: 2) {
                Text("Quit to library").font(.headline)
                Text(nudge ? "Keep holding until the bar fills" : "Grown-ups: press and hold").font(.subheadline).opacity(0.9)
            }
            Spacer()
            Image(systemName: "hand.tap.fill").font(.title3)
        }
        .foregroundStyle(.white).padding(.horizontal, 16).frame(minHeight: 62)
        .background(alignment: .leading) {
            GeometryReader { g in
                ZStack(alignment: .leading) {
                    GameMenu.quitColor.opacity(0.75)
                    Color.white.opacity(0.35).frame(width: g.size.width * progress)
                }
            }
        }
        .clipShape(RoundedRectangle(cornerRadius: 14))
        .contentShape(Rectangle())
        .onLongPressGesture(minimumDuration: time, maximumDistance: 60) { action() } onPressingChanged: { down in
            if down { withAnimation(.linear(duration: time)) { progress = 1 } }
            else { withAnimation(.easeOut(duration: 0.2)) { progress = 0 }; nudge = true }
        }
        .accessibilityElement(children: .combine).accessibilityAddTraits(.isButton)
        .accessibilityAction { action() }
        .accessibilityIdentifier("m-quit")
    }
}

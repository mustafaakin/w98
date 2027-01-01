import UIKit

/// One multi-touch surface over the game image: on-screen controls, side rails and mouse emulation.
final class TouchSurface: UIView {
    let layout: ControlLayout
    var input: Input!
    var aspect: CGFloat = 4.0 / 3.0 { didSet { if abs(aspect - oldValue) > 0.01 { relayout() } } }
    var forceTrackpad = false
    /// The runtime could not steer this game's cursor, so direct touches act as a trackpad.
    var relativeMouse = false
    private func fit(_ m: PointerMode) -> PointerMode { relativeMouse && (m == .direct || m == .hold || m == .follow) ? .trackpad : m }
    /// Tells the cursor tracker whether it may look for the game's cursor now.
    var mouseContext: Int {
        if inMenu { return layout.menu == .mouse ? 1 : 0 }
        if !scene.playTouch && (scene.steer != .none || !scene.face.isEmpty) { return 2 }
        return 0
    }
    var steerOverride: Steer?
    var frameOverride: Frame? { didSet { rebuild() } }
    var haptics = true
    var scale: CGFloat = 1 { didSet { relayout() } }
    var opacity: CGFloat = 0.85 { didSet { applyAlpha() } }
    var controlsVisible = true { didSet { if controlsVisible != oldValue { rebuild() } } }
    private(set) var inMenu: Bool
    private(set) var scene: Scene
    private(set) var viewport = CGRect.zero
    var onTouch: (() -> Void)?
    var onPause: (() -> Void)?
    var onMode: ((Bool) -> Void)?
    var onViewport: ((CGRect) -> Void)?
    var onFade: ((CGFloat) -> Void)?
    var fadeChrome = true { didSet { if fadeChrome != oldValue { wake() } } }
    private var faded = false, fadeGen = 0

    private let overlay = UIView(), chrome = UIView(), trayView = UIView()
    private var pads: [Pad] = []
    private var stickBase = UIView(), knob = UIView()
    private var arrows: [(UInt32, UIImageView)] = []
    private var cross: CAShapeLayer?
    private var tiltBar = UIView(), tiltDot = UIView()
    private var home = CGPoint.zero, origin = CGPoint.zero
    private var trayOpen = false
    private var trayGen = 0, holdGen = 0
    private var keypadOpen = false
    private var cruiseOn = false, engaged = false, steerHeld = false
    private var chords: [AnyHashable: Pad] = [:]
    private var looker: AnyHashable?, lookX: CGFloat = 0
    var onHint: ((String) -> Void)?
    private let haptic = UIImpactFeedbackGenerator(style: .light)

    private enum Owner { case pad(Pad), stick, mouse, second, pointer(Int), tap(CGPoint, Double), look, ignored }
    private var owners: [AnyHashable: Owner] = [:]

    private enum M { case idle, pending, dragging, moving, panning, done }
    private var panFrom = CGPoint.zero, panned = false
    private var m = M.idle
    private var mStart = CGPoint.zero, mLast = CGPoint.zero, mBtn = 0, mGen = 0, mAt = 0.0
    private var lastTap = 0.0
    private var mMode = PointerMode.direct

    init(_ l: ControlLayout) {
        layout = l; scene = l.scenes[0]; inMenu = l.startInMenu
        cruiseOn = TouchSurface.savedCruise(l, scene)
        super.init(frame: .zero)
        isMultipleTouchEnabled = true
        for v in [overlay, trayView, chrome] { v.isUserInteractionEnabled = false; addSubview(v) }
        trayView.backgroundColor = UIColor(white: 0.08, alpha: 0.88); trayView.layer.cornerRadius = 18
        trayView.layer.borderColor = UIColor(white: 1, alpha: 0.2).cgColor; trayView.layer.borderWidth = 1
        accessibilityIdentifier = "surface"
        rebuild()
    }
    required init?(coder: NSCoder) { fatalError() }

    // MARK: state

    private var portrait: Bool { !Device.phone && bounds.height > bounds.width * 1.1 }
    private var s: CGFloat {
        if Device.phone { return min(max(scale, 0.8), 1.2) * min(1.1, max(0.85, min(bounds.width, bounds.height) / 440)) }
        return scale * min(1.15, max(0.7, min(bounds.width, bounds.height) / 820))
    }
    var frameMode: Frame { frameOverride ?? scene.frame ?? layout.frame }
    private var docked: Bool { frameMode == .docked && !portrait && controlsVisible && layout.hasControls }
    private var steer: Steer {
        if inMenu || keypadOpen { return .none }
        if let o = steerOverride, scene.genre == .race { return o }
        return scene.steer
    }
    /// True while the game controls are up and the picture behind them is not normally touchable.
    private var playing: Bool { !inMenu && !keypadOpen && !scene.playTouch && controlsVisible && (steer != .none || !scene.face.isEmpty) }
    private var pointer: PointerMode {
        if inMenu { return forceTrackpad ? .trackpad : fit(layout.menuPointer) }
        if playing { return layout.passClicks ? (forceTrackpad ? .trackpad : fit(layout.menuPointer)) : .off }
        if forceTrackpad { return .trackpad }
        return fit(scene.playTouch ? scene.pointer : layout.menuPointer)
    }
    private var radius: CGFloat { Device.phone ? 50 * s * min(max(scene.steerSize, 0.9), 1.1) : (docked ? 62 : scene.genre == .kids ? 70 : 66) * s * (docked ? 1 : scene.steerSize) }

    // MARK: cruise

    private static func cruiseKey(_ l: ControlLayout, _ s: Scene) -> String { "cruise.\(l.id).\(s.id)" }
    private static func savedCruise(_ l: ControlLayout, _ s: Scene) -> Bool {
        if s.cruise.isEmpty { return false }
        if TestEnv.freshSaves { return s.cruiseOn }
        return UserDefaults.standard.object(forKey: cruiseKey(l, s)) as? Bool ?? s.cruiseOn
    }
    private func setCruise(_ on: Bool) {
        let swap = on != cruiseOn && !scene.manual.isEmpty
        cruiseOn = on; engaged = on
        if !TestEnv.freshSaves { UserDefaults.standard.set(on, forKey: TouchSurface.cruiseKey(layout, scene)) }
        if swap { DispatchQueue.main.async { [weak self] in self?.rebuild(); self?.engage() } } else { syncCruise() }
        onHint?("\(scene.cruiseLabel.capitalized) \(on ? "on" : "off")")
    }
    private var manual: Bool { !cruiseOn && !scene.manual.isEmpty && !scene.cruise.isEmpty }
    private var shape: Cluster { manual ? .pedals : scene.shape }
    private func engage() { if cruiseOn && !engaged { engaged = true; syncCruise() } }
    private func syncCruise() {
        guard let input else { return }
        input.cruise = scene.cruise
        input.setCruise(cruiseOn && engaged && !inMenu && !keypadOpen && controlsVisible)
        for p in pads where p.def.actions == [.cruise] {
            p.on = cruiseOn
            p.badge(cruiseOn ? "ON" : "OFF")
        }
    }
    private func holdSteer(_ on: Bool) {
        if on { engage() }
        guard on != steerHeld, let input else { return }
        steerHeld = on
        scene.steerHold.forEach { input.send($0, on) }
    }
    func toggleKeypad() { keypadOpen.toggle(); rebuild() }

    func show(menu: Bool, scene id: String? = nil) {
        let sc = id.flatMap(layout.scene) ?? scene
        let menu = menu && layout.menu != .none
        if menu == inMenu && sc.id == scene.id { return }
        if sc.id != scene.id { cruiseOn = TouchSurface.savedCruise(layout, sc) }
        if menu != inMenu { keypadOpen = false }
        inMenu = menu; scene = sc
        rebuild()
    }

    var imageRect: CGRect {
        let v = viewport, b = v.size
        var w = b.width, h = w / aspect
        if h > b.height { h = b.height; w = h * aspect }
        return CGRect(x: v.minX + (b.width - w) / 2, y: v.minY + (b.height - h) / 2, width: max(w, 1), height: max(h, 1))
    }

    private func computeViewport() -> CGRect {
        let b = bounds
        guard b.width > 0 else { return b }
        if portrait {
            if layout.hasControls || layout.frame != .full { return CGRect(x: 0, y: 80, width: b.width, height: min(b.width / aspect, b.height - 80)) }
            return b
        }
        if Device.phone {
            // The side areas of a wide phone hold the controls; only Docked narrows the picture for them.
            let rail: CGFloat = docked ? min(210, b.width * 0.22) : frameMode == .full ? 0 : 120
            let w = min(b.width - 2 * rail, b.height * aspect), h = w / aspect
            return CGRect(x: (b.width - w) / 2, y: (b.height - h) / 2, width: w, height: h)
        }
        var rail: CGFloat = 0
        switch frameMode {
        case .full: rail = 0
        case .rails: rail = 66
        case .docked: rail = docked ? min(220, b.width * 0.165) : 66
        }
        if rail == 0 { return b }
        // With controls on one side only, give the other side's space back to the picture.
        let lrail = docked && !inMenu && scene.steer == .none && scene.left.isEmpty ? 66 : rail
        let w = min(b.width - lrail - rail, b.height * aspect), h = w / aspect
        let x = lrail == rail ? (b.width - w) / 2 : lrail + (b.width - lrail - rail - w) / 2
        return CGRect(x: x, y: (b.height - h) / 2, width: w, height: h)
    }

    // MARK: building

    @discardableResult
    private func add(_ b: TouchButton, _ role: Pad.Role, _ i: Int = 0, to v: UIView? = nil, cmd: (() -> Void)? = nil) -> Pad {
        let p = Pad(b, role: role, index: i, kids: layout.kids)
        p.cmd = cmd
        pads.append(p); (v ?? (role == .chrome || role == .quick ? chrome : overlay)).addSubview(p)
        return p
    }
    private func sys(_ label: String, _ icon: String, _ cmd: @escaping () -> Void) -> Pad {
        add(TouchButton(label: label, icon: icon), .chrome, cmd: cmd)
    }

    func rebuild() {
        releaseAll()
        pads.forEach { $0.removeFromSuperview() }; pads = []
        overlay.subviews.forEach { $0.removeFromSuperview() }
        arrows = []; cross = nil; trayOpen = false; trayView.isHidden = true
        input?.dirs = scene.dirs; input?.lookKeys = scene.look

        // The Home button that opens the menu is a separate view above this surface (HomeButton.swift).
        if layout.keypad {
            let p = sys("Keypad", "keyboard") { [weak self] in self?.toggleKeypad() }
            p.accessibilityIdentifier = "keypad"; p.caption = "KEYPAD"; p.latched = keypadOpen
        }
        if layout.menu != .none && layout.hasControls && controlsVisible {
            // A wrong guess about menu or play is always one tap to fix.
            if inMenu {
                let p = add(TouchButton(label: "Game controls", icon: "gamecontroller.fill"), .go, layout.hasAuto || layout.menu == .keys ? 1 : 0, to: chrome, cmd: { [weak self] in
                    self?.show(menu: false); self?.onMode?(false)
                })
                p.accessibilityIdentifier = "mode"; p.caption = "PLAY"
            } else {
                let p = sys("Menu controls", layout.menu == .keys ? "list.bullet" : "cursorarrow.click.2") { [weak self] in
                    self?.show(menu: true); self?.onMode?(true)
                }
                p.accessibilityIdentifier = "mode"; p.caption = "MENU"; p.marked = true
            }
        }
        if keypadOpen {
            for p in group(.go) { p.removeFromSuperview() }
            pads.removeAll { $0.role == .go }
            for (i, (n, ic)) in [("Up", "chevron.up"), ("Down", "chevron.down"), ("Left", "chevron.left"), ("Right", "chevron.right")].enumerated() {
                add(TouchButton(label: n, icon: ic, actions: [.key(n.lowercased())]), .key, i)
            }
            for (i, (n, k)) in [("ENTER", "enter"), ("SPACE", "space"), ("⌫ DEL", "backspace"), ("ESC", "esc")].enumerated() {
                add(TouchButton(label: n, actions: [.key(k)]), .key, 4 + i)
            }
            add(TouchButton(label: "TYPE", actions: [.keyboard]), .key, 8).accessibilityLabel = "Full keyboard"
            group(.key)[6].accessibilityLabel = "Backspace"
            add(TouchButton(label: "CLOSE"), .key, 9, cmd: { [weak self] in self?.toggleKeypad() })
            applyAlpha(); relayout(); wake(); return
        }
        if controlsVisible {
            if let back = scene.back {
                let p = add(TouchButton(label: "Back", icon: "arrow.uturn.backward", actions: [back]), .quick)
                p.caption = "BACK"; p.accessibilityIdentifier = "back"
            }
            if inMenu {
                if layout.menu == .keys {
                    for (i, (n, ic)) in [("Up", "chevron.up"), ("Down", "chevron.down"), ("Left", "chevron.left"), ("Right", "chevron.right")].enumerated() {
                        add(TouchButton(label: n, icon: ic), .nav, i)
                    }
                    add(TouchButton(label: "OK", actions: [.key(layout.menuOK)]), .ok)
                    add(TouchButton(label: "BACK", actions: [.key("esc")]), .ok, 1)
                }
                for (i, b) in layout.menuKeys.enumerated() { add(b, .quick, i + 1) }
                if layout.menu == .mouse && !layout.menuKeys.contains(where: { $0.actions == [.keyboard] }) {
                    add(TouchButton(label: "Type", icon: "character.cursor.ibeam", actions: [.keyboard]), .quick, 9)
                }
            } else {
                for (i, b) in (manual ? scene.manual : scene.face).enumerated() { add(b, .face, i) }
                for (i, b) in scene.left.enumerated() { add(b, .left, i) }
                for (i, b) in scene.quick.enumerated() { add(b, .quick, i + 1) }
                for (i, b) in scene.bottom.enumerated() { add(b, .bottom, i) }
                if !scene.cruise.isEmpty && !pads.contains(where: { $0.def.actions == [.cruise] }) && !scene.tray.contains(where: { $0.actions == [.cruise] }) {
                    add(TouchButton(label: scene.cruiseLabel, actions: [.cruise]), .left, 99)
                }
                if layout.menu == .keys && !layout.hasAuto && !scene.quick.contains(where: { $0.actions == [.key(layout.menuOK)] }) {
                    add(TouchButton(label: "OK", icon: "checkmark", actions: [.key(layout.menuOK)]), .quick, 8)
                }
                if !scene.tray.isEmpty {
                    let p = sys("More controls", "ellipsis") { [weak self] in self?.toggleTray() }
                    p.accessibilityIdentifier = "more"; p.caption = "MORE"; p.index = 1
                    for (i, b) in scene.tray.enumerated() { add(b, .tray, i, to: trayView) }
                }
                buildSteer()
            }
        }
        applyAlpha(); relayout(); syncCruise(); wake()
    }

    private func applyAlpha() {
        overlay.alpha = docked || portrait ? max(opacity, 0.95) : opacity
        chrome.alpha = faded ? 0.18 : layout.kids ? 0.7 : max(opacity, 0.8)
    }

    // MARK: fading chrome

    /// Corner buttons that sit over the picture recede after a while.
    private var canFade: Bool {
        guard fadeChrome, !portrait, !keypadOpen, bounds.width > 0, imageRect.minX < 58 else { return false }
        // In mouse games the corner buttons are the main controls.
        return layout.hasControls || scene.quick.isEmpty
    }
    func wake() {
        fadeGen += 1; let g = fadeGen
        if faded { setFaded(false) }
        guard canFade, !TestEnv.capture else { return }
        DispatchQueue.main.asyncAfter(deadline: .now() + (inMenu ? 8 : 4)) { [weak self] in
            guard let self, g == fadeGen, canFade else { return }
            if trayOpen || pads.contains(where: { $0.down && $0.superview === self.chrome }) { wake() } else { setFaded(true) }
        }
    }
    func fadeNow() { if canFade { setFaded(true) } }
    private func setFaded(_ f: Bool) {
        faded = f
        UIView.animate(withDuration: f ? 0.8 : 0.15, delay: 0, options: [.beginFromCurrentState, .allowUserInteraction]) {
            self.applyAlpha(); self.onFade?(f ? 0.3 : 1)
        }
    }
    private func nearChrome(_ p: CGPoint) -> Bool {
        let m: CGFloat = 70
        if HomeButton.frame(in: bounds, image: imageRect).insetBy(dx: -m, dy: -m).contains(p) { return true }
        return pads.contains { $0.superview === chrome && $0.frame.insetBy(dx: -m, dy: -m).contains(p) }
    }

    private func buildSteer() {
        switch steer {
        case .stick, .slider:
            stickBase = Pad.plate(); knob = UIView()
            knob.backgroundColor = UIColor(white: 1, alpha: 0.75)
            knob.layer.borderColor = UIColor(white: 0, alpha: 0.5).cgColor; knob.layer.borderWidth = 2
            let names: [(UInt32, String)] = steer == .slider ? [(4, "chevron.left"), (8, "chevron.right")]
                : [(1, "chevron.up"), (2, "chevron.down"), (4, "chevron.left"), (8, "chevron.right")]
            for (bit, n) in names {
                let a = UIImageView(image: UIImage(systemName: n, withConfiguration: UIImage.SymbolConfiguration(pointSize: 17, weight: .heavy)))
                a.tintColor = .white; a.contentMode = .center; a.alpha = 0.8
                stickBase.addSubview(a); arrows.append((bit, a))
            }
            overlay.addSubview(stickBase); overlay.addSubview(knob)
        case .dpad:
            stickBase = UIView()
            let c = CAShapeLayer(); c.fillColor = (layout.kids ? Pad.kidColors[2].withAlphaComponent(0.85) : UIColor(white: 0.05, alpha: 0.6)).cgColor
            c.strokeColor = UIColor(white: 1, alpha: 0.85).cgColor; c.lineWidth = 2.5; c.lineJoin = .round
            c.shadowColor = UIColor.black.cgColor; c.shadowOpacity = 0.7; c.shadowRadius = 3; c.shadowOffset = .zero
            stickBase.layer.addSublayer(c); cross = c
            for (bit, n) in [(UInt32(1), "arrowtriangle.up.fill"), (2, "arrowtriangle.down.fill"), (4, "arrowtriangle.left.fill"), (8, "arrowtriangle.right.fill")] {
                let a = UIImageView(image: UIImage(systemName: n, withConfiguration: UIImage.SymbolConfiguration(pointSize: 20, weight: .bold)))
                a.tintColor = .white; a.contentMode = .center
                stickBase.addSubview(a); arrows.append((bit, a))
            }
            overlay.addSubview(stickBase)
        case .arrows:
            add(TouchButton(label: "Steer left", icon: "chevron.left"), .steer, 0)
            add(TouchButton(label: "Steer right", icon: "chevron.right"), .steer, 1)
        case .tilt:
            tiltBar = Pad.plate(); tiltDot = UIView(); tiltDot.backgroundColor = Pad.accent
            tiltBar.addSubview(tiltDot); overlay.addSubview(tiltBar)
        case .none: break
        }
    }

    private func toggleTray() {
        trayOpen.toggle(); trayView.isHidden = !trayOpen
        pads.first { $0.accessibilityIdentifier == "more" }?.latched = trayOpen
        if trayOpen { armTray() }
    }
    private func armTray() {
        trayGen += 1; let g = trayGen
        DispatchQueue.main.asyncAfter(deadline: .now() + 6) { [weak self] in
            guard let self, g == trayGen, trayOpen else { return }
            if pads.contains(where: { $0.role == .tray && $0.down }) { armTray() } else { toggleTray() }
        }
    }

    // MARK: layout

    private func relayout() { setNeedsLayout(); if window != nil { layoutIfNeeded() } }
    private func group(_ r: Pad.Role) -> [Pad] { pads.filter { $0.role == r } }

    override func layoutSubviews() {
        super.layoutSubviews()
        let b = bounds.size
        guard b.width > 0 else { return }
        overlay.frame = bounds; chrome.frame = bounds
        let vp = computeViewport()
        if Device.phone { HomeButton.phoneEdge = safeAreaInsets.left > 0 ? 26 : 10 }
        if vp != viewport { viewport = vp; onViewport?(vp); DispatchQueue.main.async { [weak self] in self?.wake() } }
        applyAlpha()
        let s = self.s, img = imageRect
        let rail = portrait ? 0 : img.minX, rrail = portrait ? 0 : b.width - img.maxX
        if Device.phone { layoutPhone(img, s); return }

        // Chrome: right rail top = pause, mode. Left rail = back, quick, more.
        let cw: CGFloat = 58, ch: CGFloat = 60
        let rx = rrail >= cw ? b.width - rrail / 2 - cw / 2 : b.width - cw - 8
        let lx = rail >= cw ? rail / 2 - cw / 2 : 8
        let hb = HomeButton.frame(in: bounds, image: img)  // keep clear of the Home button
        var ry: CGFloat = hb.maxY + 12, ly: CGFloat = 10
        if portrait {
            var x = hb.minX - cw - 12, x2: CGFloat = 10
            for p in group(.chrome) where p.index == 0 { p.place(CGRect(x: x, y: 10, width: cw, height: ch), .chip, s); x -= cw + 8 }
            for p in group(.quick) + group(.chrome).filter({ $0.index == 1 }) { p.place(CGRect(x: x2, y: 10, width: cw, height: ch), .chip, s); x2 += cw + 8 }
        } else {
            for p in group(.chrome) where p.index == 0 { p.place(CGRect(x: rx, y: ry, width: cw, height: ch), .chip, s); ry += ch + 10 }
            let lefts = group(.quick) + group(.chrome).filter { $0.index == 1 }
            // In mouse games the extra buttons sit low, within thumb reach.
            let low = !layout.hasControls && !layout.kids
            for p in lefts where !low || p.index == 0 { p.place(CGRect(x: lx, y: ly, width: cw, height: ch), .chip, s); ly += ch + 10 }
            if low {
                var y = b.height - 150 - ch
                for p in lefts.filter({ $0.index > 0 }).reversed() { p.place(CGRect(x: lx, y: y, width: cw, height: ch), .chip, s); y -= ch + 14 }
            }
        }

        // Tray.
        let tray = group(.tray)
        if !tray.isEmpty {
            let cols = min(tray.count, 4), w: CGFloat = 104, h: CGFloat = 50, g: CGFloat = 8
            let rows = (tray.count + cols - 1) / cols
            let more = group(.chrome).first { $0.index == 1 }?.frame ?? .zero
            trayView.frame = CGRect(x: portrait ? 10 : max(more.maxX, 56) + 10, y: portrait ? 80 : max(10, more.minY - 60),
                                    width: CGFloat(cols) * (w + g) + g + 8, height: CGFloat(rows) * (h + g) + g + 8)
            for (i, p) in tray.enumerated() {
                p.place(CGRect(x: g + 4 + CGFloat(i % cols) * (w + g), y: g + 4 + CGFloat(i / cols) * (h + g), width: w, height: h), .chip, 1)
            }
        }

        let edge: CGFloat = 22
        let bottom = b.height - max(safeAreaInsets.bottom, 14) - 26 * s
        // A modest lift clears low HUD strips. Beyond that, reaching up costs more than slight overlap.
        func lift(_ v: CGFloat) -> CGFloat { docked || portrait ? 0 : min(v, 0.1) * b.height }
        let bl = bottom - lift(scene.liftL), br = bottom - lift(scene.liftR)

        if keypadOpen { layoutKeypad(edge, bottom, s); return }
        if inMenu { layoutMenu(edge, bottom, s); return }
        layoutSteer(edge, bl, s, rail)
        layoutFace(b.width - edge, br, s, rrail)
        layoutBottom(bottom, s)
    }

    // MARK: phone layout

    /// Controls live in the columns beside the 4:3 picture and spill over its edges only when they must.
    private func layoutPhone(_ img: CGRect, _ s: CGFloat) {
        let b = bounds.size, safe = safeAreaInsets
        let corner = HomeButton.phoneEdge
        // The Dynamic Island sits mid-height on one side, so keep the middle band further in.
        let edge = max(12, safe.left - 14)
        let bottom = b.height - max(safe.bottom, 10) - 4
        let lw = max(img.minX - edge - 6, 140), rw = max(b.width - img.maxX - edge - 6, 140)
        let lcx = edge + lw / 2, rcx = b.width - edge - rw / 2

        // Chrome in rows along the top of each column.
        let c: CGFloat = 46, g: CGFloat = 6, top: CGFloat = 14
        let hb = HomeButton.frame(in: bounds, image: img)
        let rcols = max(1, Int((hb.minX - g - img.maxX - 4 + g) / (c + g)))
        for (i, p) in group(.chrome).filter({ $0.index == 0 }).enumerated() {
            let col = CGFloat(i % rcols), row = CGFloat(i / rcols)
            p.place(CGRect(x: hb.minX - g - c - col * (c + g), y: top + row * (c + g), width: c, height: c), .chip, s)
        }
        let rtop = (group(.chrome).filter { $0.index == 0 }.map(\.frame.maxY) + [hb.maxY]).max()! + 10
        let lcols = max(2, Int((img.minX - corner - 4 + g) / (c + g)))
        let lefts = group(.quick) + group(.chrome).filter { $0.index == 1 }
        var ltop = top
        if !layout.hasControls && !layout.kids {
            // Mouse games: main buttons low, within thumb reach.
            let low = lefts.filter { $0.index > 0 }
            for p in lefts where p.index == 0 { p.place(CGRect(x: corner, y: top, width: c, height: c), .chip, s) }
            let n = min(2, max(1, Int((lw + g) / (c + 14 + g)))), w = min(64, (lw - g * CGFloat(n - 1)) / CGFloat(n))
            let rows = (low.count + n - 1) / n
            for (i, p) in low.enumerated() {
                let x = lcx - (CGFloat(n) * (w + g) - g) / 2 + CGFloat(i % n) * (w + g)
                p.place(CGRect(x: x, y: bottom - 30 - CGFloat(rows - i / n) * (c + 14), width: w, height: c + 6), .chip, s)
            }
        } else {
            for (i, p) in lefts.enumerated() {
                p.place(CGRect(x: corner + CGFloat(i % lcols) * (c + g), y: top + CGFloat(i / lcols) * (c + g), width: c, height: c), .chip, s)
                ltop = max(ltop, p.frame.maxY + 10)
            }
        }

        let tray = group(.tray)
        if !tray.isEmpty {
            let h: CGFloat = 44, tg: CGFloat = 6, w: CGFloat = 100
            let maxRows = max(1, Int((b.height - 40) / (h + tg)))
            let cols = min(tray.count, max(4, (tray.count + maxRows - 1) / maxRows)), rows = (tray.count + cols - 1) / cols
            let tw = CGFloat(cols) * (w + tg) + tg + 8, th = CGFloat(rows) * (h + tg) + tg + 8
            trayView.frame = CGRect(x: min(max(img.minX, 80), b.width - tw - 8), y: max(8, (b.height - th) / 2), width: tw, height: th)
            for (i, p) in tray.enumerated() {
                p.place(CGRect(x: tg + 4 + CGFloat(i % cols) * (w + tg), y: tg + 4 + CGFloat(i / cols) * (h + tg), width: w, height: h), .chip, 1)
            }
        }

        func cross(_ ps: [Pad]) {
            let r: CGFloat = 48, d: CGFloat = 46, o = CGPoint(x: max(lcx, edge + d + r / 2 - 8), y: bottom - d - r / 2 - 16)
            for (p, v) in zip(ps, [CGPoint(x: 0, y: -1), CGPoint(x: 0, y: 1), CGPoint(x: -1, y: 0), CGPoint(x: 1, y: 0)]) {
                p.place(box(o.x + v.x * d, o.y + v.y * d, r), .chip, s)
            }
        }

        if keypadOpen {
            let k = group(.key)
            guard k.count == 10 else { return }
            cross(Array(k.prefix(4)))
            let w = min(76, max(64, (rw - g) / 2)), h: CGFloat = 50, x = b.width - edge - 2 * w - g, y = bottom - 3 * h - 2 * g - 16
            for (i, slot) in [(4, (1, 2)), (5, (0, 2)), (6, (1, 1)), (7, (0, 1)), (8, (1, 0)), (9, (0, 0))] {
                k[i].place(CGRect(x: x + CGFloat(slot.0) * (w + g), y: y + CGFloat(slot.1) * (h + g), width: w, height: h), .chip, s)
            }
            return
        }
        if inMenu {
            let nav = group(.nav), ok = group(.ok)
            if nav.count == 4 { cross(nav) }
            if ok.count == 2 {
                ok[0].place(box(rcx + 10, bottom - 70, 80), .round, s)
                ok[1].place(box(rcx - 20, bottom - 160, 54), .round, s)
            }
            if let p = group(.go).first {
                if p.index == 0 { p.place(box(rcx, bottom - 80, 84), .round, s) }
                else { p.place(box(rcx, ok.isEmpty ? bottom - 90 : bottom - 240, 64, 58), .chip, s) }
            }
            return
        }

        // Steering.
        var stop = bottom
        let r = radius
        switch steer {
        case .stick, .dpad:
            let half = r * 1.2
            home = CGPoint(x: max(lcx, edge + half - 6), y: bottom - half - 14)
            stop = home.y - half
        case .slider:
            home = CGPoint(x: edge + r * 1.65, y: bottom - r - 30)
            stop = home.y - r * 0.6
        case .arrows:
            let w = max(62, min(84, (lw - g) / 2)) * min(s, 1.1), h = 104 * s, y0 = bottom - h - 14
            for (i, p) in group(.steer).enumerated() { p.place(CGRect(x: edge + CGFloat(i) * (w + g), y: y0, width: w, height: h), .pedal, 0.7) }
            stop = y0
        case .tilt:
            tiltBar.frame = CGRect(x: bounds.midX - 110, y: b.height - 36, width: 220, height: 16); tiltBar.layer.cornerRadius = 8
            tiltDot.frame = CGRect(x: 102, y: 0, width: 16, height: 16); tiltDot.layer.cornerRadius = 8
            stop = bottom - 40
        case .none: stop = bottom - 10
        }
        if !stickBusy { placeStick(home) }

        var extra = group(.left)
        let pill = extra.first { $0.index == 99 }
        extra.removeAll { $0.index == 99 }
        if steer == .none && extra.count == 2 && pill == nil && group(.face).isEmpty {
            for (i, p) in extra.enumerated() { p.place(box(i == 0 ? lcx : rcx, bounds.midY + 20, 64, 100), .chip, s) }
        } else {
            // Rows above the steering; widen them when the column runs out of height.
            let d = max(46, 52 * s), gap: CGFloat = 8
            let room = stop - ltop - (pill == nil ? 0 : 52)
            let maxRows = max(1, Int(room / (d + gap)))
            let per = max(min(extra.count, max(2, Int((lw + gap) / (d + gap)))), (extra.count + maxRows - 1) / maxRows)
            for (i, p) in extra.enumerated() {
                let z = min(max(d * p.def.size, 44), d + 6)
                p.place(box(edge + d / 2 + CGFloat(i % per) * (d + gap), stop - gap - d / 2 - CGFloat(i / per) * (d + gap), z), .round, s)
            }
            let rows = per > 0 ? (extra.count + per - 1) / per : 0
            pill?.place(CGRect(x: edge, y: max(ltop, stop - CGFloat(rows) * (d + gap) - gap - 44), width: min(max(lw, 112), 130), height: 44), .chip, s)
        }

        phoneFace(right: b.width - edge, bottom: bottom - 8, top: rtop, width: rw, s: s)

        let row = group(.bottom)
        if !row.isEmpty {
            let w = min(76, (img.width - g * CGFloat(row.count)) / CGFloat(row.count))
            var x = bounds.midX - (CGFloat(row.count) * (w + g) - g) / 2
            for p in row { p.place(CGRect(x: x, y: bottom - 44, width: w, height: 44), .chip, s); x += w + g }
        }
    }

    private func phoneFace(right: CGFloat, bottom: CGFloat, top: CGFloat, width: CGFloat, s: CGFloat) {
        let face = group(.face)
        guard !face.isEmpty else { return }
        func z(_ p: Pad) -> CGFloat { min(max(p.def.size, 0.85), 1.15) }
        let g: CGFloat = 8
        if shape == .pedals {
            let gw = 72 * s, gh = 118 * s, bw = 62 * s, bh = 84 * s
            face[0].place(CGRect(x: right - gw, y: bottom - gh, width: gw, height: gh), .pedal, 0.7)
            let bx = right - gw - g - bw
            if face.count > 1 { face[1].place(CGRect(x: bx, y: bottom - bh, width: bw, height: bh), .pedal, 0.7) }
            let d = face.dropFirst(2).map { max(46, 54 * s * z($0)) }
            func r(_ i: Int) -> CGFloat { i < d.count ? d[i] : 54 }
            let slots = [CGPoint(x: right - gw / 2, y: bottom - gh - g - r(0) / 2),
                         CGPoint(x: bx + bw / 2, y: bottom - bh - g - r(1) / 2),
                         CGPoint(x: bx + bw / 2, y: bottom - bh - 2 * g - r(1) - r(2) / 2),
                         CGPoint(x: bx - g - r(3) / 2, y: bottom - r(3) / 2 - 6)]
            for (i, p) in face.dropFirst(2).enumerated() { let c = slots[min(i, 3)]; p.place(box(c.x, c.y, d[i]), .round, s) }
            return
        }
        let big = (scene.genre == .kids || scene.genre == .shooter ? 96 : 84) * s * z(face[0])
        let c = CGPoint(x: right - big / 2 - 4, y: bottom - big / 2 - 14)
        face[0].place(box(c.x, c.y, big), .round, s)
        let n = face.count - 1, d = 60 * s
        let ring = big / 2 + d / 2 + 10
        let angles: [CGFloat] = n == 1 ? [135] : n == 2 ? [165, 100] : [172, 128, 86]
        for (i, p) in face.dropFirst().enumerated() {
            let outer = i >= 3
            let a = (outer ? [150, 108, 190][(i - 3) % 3] : angles[i]) * .pi / 180
            let dist = outer ? ring + d + 6 : ring
            let r = max(46, (outer ? d * 0.92 : d) * z(p))
            p.place(box(min(c.x + cos(a) * dist, right - r / 2), min(max(c.y - sin(a) * dist, top + r / 2), bounds.height - r / 2 - 6), r), .round, s)
        }
    }

    private func layoutMenu(_ edge: CGFloat, _ bottom: CGFloat, _ s: CGFloat) {
        let nav = group(.nav)
        if nav.count == 4 {
            let r = max(60 * s, 44), d = max(56 * s, 46), c = CGPoint(x: edge + d + r / 2, y: bottom - d - r / 2 - 50 * s)
            for (p, o) in zip(nav, [CGPoint(x: 0, y: -1), CGPoint(x: 0, y: 1), CGPoint(x: -1, y: 0), CGPoint(x: 1, y: 0)]) {
                p.place(box(c.x + o.x * d, c.y + o.y * d, r), .chip, s)
            }
        }
        let ok = group(.ok)
        if ok.count == 2 {
            let r = 92 * s, c = CGPoint(x: bounds.width - edge - r / 2 - 10, y: bottom - r / 2 - max(70 * s, 50))
            ok[0].place(box(c.x, c.y, r), .round, s)
            ok[1].place(box(c.x - 30 * s, c.y - 100 * s, 60 * s), .round, s)
        }
        // The way back to the game controls sits low on the right, near the thumb.
        if let p = group(.go).first {
            let rail = portrait ? 0 : bounds.width - imageRect.maxX
            if p.index == 0 { p.place(box(bounds.width - edge - 50 * s, bottom - 60 * s, 96 * s), .round, s) }
            else {
                let w: CGFloat = 60, h: CGFloat = 68
                let x = rail >= w ? bounds.width - rail / 2 - w / 2 : bounds.width - w - 8
                // Below OK when there is room, otherwise above BACK.
                var y = ok.isEmpty ? bottom - 150 * s : ok[0].frame.maxY + 12
                if y + h > bounds.height - 8 { y = ok[1].frame.minY - h - 16 }
                p.place(CGRect(x: x, y: y, width: w, height: h), .chip, s)
            }
        }
    }

    /// The same keypad in every game: arrows under the left thumb, keys under the right.
    private func layoutKeypad(_ edge: CGFloat, _ bottom: CGFloat, _ s: CGFloat) {
        let k = group(.key)
        guard k.count == 10 else { return }
        let u = min(max(s, 0.85), 1.2), r = 62 * u, d = 60 * u
        let c = CGPoint(x: edge + d + r / 2, y: bottom - d - r / 2 - 40 * u)
        for (p, o) in zip(k, [CGPoint(x: 0, y: -1), CGPoint(x: 0, y: 1), CGPoint(x: -1, y: 0), CGPoint(x: 1, y: 0)]) {
            p.place(box(c.x + o.x * d, c.y + o.y * d, r), .chip, u)
        }
        let w = 92 * u, h = 58 * u, g = 10 * u, x = bounds.width - edge - 2 * w - g, y = bottom - 3 * h - 2 * g - 40 * u
        k[4].place(CGRect(x: x + w + g, y: y + 2 * (h + g), width: w, height: h), .chip, u)   // enter
        k[5].place(CGRect(x: x, y: y + 2 * (h + g), width: w, height: h), .chip, u)           // space
        k[6].place(CGRect(x: x + w + g, y: y + h + g, width: w, height: h), .chip, u)         // backspace
        k[7].place(CGRect(x: x, y: y + h + g, width: w, height: h), .chip, u)                 // esc
        k[8].place(CGRect(x: x + w + g, y: y, width: w, height: h), .chip, u)                 // abc
        k[9].place(CGRect(x: x, y: y, width: w, height: h), .chip, u)
    }

    private func layoutBottom(_ bottom: CGFloat, _ s: CGFloat) {
        let row = group(.bottom)
        guard !row.isEmpty else { return }
        let g: CGFloat = 10, h = max(48, 50 * s)
        let ws = row.map { max(64, 84 * s * $0.def.size) }
        var x = bounds.midX - (ws.reduce(0, +) + g * CGFloat(row.count - 1)) / 2
        let y = portrait ? imageRect.maxY + 12 : bounds.height - max(safeAreaInsets.bottom, 10) - h - 6
        for (p, w) in zip(row, ws) { p.place(CGRect(x: x, y: y, width: w, height: h), .chip, s); x += w + g }
    }

    private func box(_ x: CGFloat, _ y: CGFloat, _ w: CGFloat, _ h: CGFloat? = nil) -> CGRect {
        CGRect(x: x - w / 2, y: y - (h ?? w) / 2, width: w, height: h ?? w)
    }

    private func layoutSteer(_ edge: CGFloat, _ bottom: CGFloat, _ s: CGFloat, _ rail: CGFloat) {
        var top = bottom
        let r = radius
        switch steer {
        case .stick, .dpad:
            let half = r * 1.2
            home = CGPoint(x: docked ? rail / 2 : edge + half + 14 * s, y: bottom - half - 50 * s)
            top = home.y - half
        case .slider:
            home = CGPoint(x: docked ? rail / 2 : edge + r * 1.7, y: bottom - r - 40 * s)
            top = home.y - r * 0.6
        case .arrows:
            let st = group(.steer)
            let z = docked ? 1 : scene.steerSize
            let w = docked ? (rail - 24) / 2 : 104 * s * z, h = (docked ? 150 : 124) * s * z
            let x0 = docked ? 8 : edge, y0 = bottom - h - 40 * s
            for (i, p) in st.enumerated() { p.place(CGRect(x: x0 + CGFloat(i) * (w + 8), y: y0, width: w, height: h), .pedal, s) }
            top = y0
        case .tilt:
            tiltBar.frame = CGRect(x: bounds.midX - 110, y: bounds.height - 40, width: 220, height: 16); tiltBar.layer.cornerRadius = 8
            tiltDot.frame = CGRect(x: 102, y: 0, width: 16, height: 16); tiltDot.layer.cornerRadius = 8
            top = bottom - 60 * s
        case .none: top = bottom - 60 * s
        }
        if !stickBusy { placeStick(home) }
        // Extra buttons for the left thumb, stacked above the steering control.
        let lefts = group(.left), w = 72 * s
        if steer == .none && !portrait && lefts.count == 2 && rail >= 48 {
            // A pair of choices, one in each rail.
            for (i, p) in lefts.enumerated() { p.place(CGRect(x: (i == 0 ? rail / 2 : bounds.width - rail / 2) - 30, y: bounds.midY - 50, width: 60, height: 100), .chip, s) }
            return
        }
        if steer == .none && docked && layout.kids && lefts.count == 1 {
            // A lone left-thumb action (a pinball flipper) mirrors the main button on the right.
            let big = min(rail - 40, 130)
            lefts[0].place(CGRect(x: (rail - big) / 2, y: bottom - 20 - big, width: big, height: big), .round, s)
            return
        }
        var lefts2 = lefts
        if let c = lefts.first(where: { $0.index == 99 }) {
            // The cruise toggle is a pill above the steering, clear of the other extras.
            lefts2.removeAll { $0 === c }
            let rows = CGFloat((lefts2.count + (docked ? 1 : 2)) / (docked ? 2 : 3))
            let pw = max(112, 124 * s), ph = max(46, 48 * s)
            c.place(CGRect(x: docked ? rail / 2 - pw / 2 : edge + 10, y: top - rows * (w + 12) - ph - 22, width: pw, height: ph), .chip, s)
        }
        for (i, p) in lefts2.enumerated() {
            if scene.genre == .flight && docked {
                p.place(CGRect(x: docked ? rail / 2 - w / 2 : edge + 10, y: top - (CGFloat(lefts.count - i)) * (w + 10) - 14, width: w, height: w), .round, s)
            } else {
                let perRow = docked ? 2 : 3
                let col = CGFloat(i % perRow), row = CGFloat(i / perRow)
                let z = w * p.def.size
                p.place(box((docked ? (lefts.count == 1 ? rail / 2 - w / 2 : 14) : edge + 10) + col * (w + 12) + w / 2, top - (row + 1) * (w + 12) - 10 + w / 2, z), .round, s)
            }
        }
    }

    private func layoutFace(_ right: CGFloat, _ bottom: CGFloat, _ s: CGFloat, _ rail: CGFloat) {
        let face = group(.face)
        guard !face.isEmpty else { return }
        if docked {
            let x = bounds.width - rail + 10, w = rail - 20
            var y = bottom - 20
            if scene.genre == .race {
                let gw = w * 0.56, gh = 170 * s
                face[0].place(CGRect(x: x + w - gw, y: y - gh, width: gw, height: gh), .pedal, s)
                if face.count > 1 { face[1].place(CGRect(x: x, y: y - gh * 0.75, width: w - gw - 8, height: gh * 0.75), .pedal, s) }
                y -= gh + 12
                let r = min((w - 8) / 2, 76)
                for (i, p) in face.dropFirst(2).enumerated() {
                    p.place(CGRect(x: x + w - r - CGFloat(i % 2) * (r + 8), y: y - r - CGFloat(i / 2) * (r + 8), width: r, height: r), .round, s)
                }
            } else {
                let big = min(w - 20, layout.kids ? 130 : 108)
                face[0].place(CGRect(x: x + (w - big) / 2, y: y - big, width: big, height: big), .round, s)
                y -= big + 10
                let one = face.count == 2
                let r = one ? min(w - 40, 96) : min((w - 8) / 2, 84)
                for (i, p) in face.dropFirst().enumerated() {
                    p.place(CGRect(x: one ? x + (w - r) / 2 : x + w - r - CGFloat(i % 2) * (r + 8), y: y - r - CGFloat(i / 2) * (r + 8), width: r, height: r), .round, s)
                }
            }
            return
        }
        if shape == .pedals {
            // Gas under the resting thumb, brake beside it, the rest in an arc above.
            let z0 = face[0].def.size, z1 = face.count > 1 ? face[1].def.size : 1
            let gw = 100 * s * z0, gh = 156 * s * z0, bw = 88 * s * z1, bh = 104 * s * z1, g = 14 * s
            let gy = bottom - gh - 20 * s
            face[0].place(CGRect(x: right - gw, y: gy, width: gw, height: gh), .pedal, s)
            if face.count > 1 { face[1].place(CGRect(x: right - gw - g - bw, y: gy + gh - bh, width: bw, height: bh), .pedal, s) }
            let rest = Array(face.dropFirst(2))
            let d = rest.enumerated().map { (i, p) in 72 * s * (i == 0 ? 1 : 0.94) * p.def.size }
            func r(_ i: Int) -> CGFloat { i < d.count ? d[i] : 68 * s }
            let bx = right - gw - g - bw, by = gy + gh - bh
            let slots = [CGPoint(x: right - max(gw, r(0)) / 2, y: gy - g - r(0) / 2),
                         CGPoint(x: bx + bw - max(bw, r(1)) / 2, y: by - g - r(1) / 2),
                         CGPoint(x: bx - g - r(2) / 2, y: gy + gh - r(2) / 2 - 10 * s),
                         CGPoint(x: bx + bw / 2 - 20 * s - max(0, r(3) - 68 * s), y: by - 2 * g - r(1) - r(3) / 2)]
            for (i, p) in rest.enumerated() {
                let c = slots[min(i, 3)]
                p.place(box(c.x, c.y, d[i]), .round, s)
            }
            return
        }
        // Arc: the main button sits where the thumb rests, the others fan out around it.
        let big = (scene.genre == .kids ? 124 : scene.genre == .shooter ? 128 : 108) * s * face[0].def.size
        let c = CGPoint(x: right - big / 2 - 16 * s, y: bottom - big / 2 - (scene.genre == .race ? 40 : 56) * s)
        face[0].place(box(c.x, c.y, big), .round, s)
        let n = face.count - 1
        let grow = max(1, face.dropFirst().prefix(3).map(\.def.size).max() ?? 1)
        let ring = big / 2 + (20 + 40 * grow) * s
        let angles: [CGFloat] = n == 1 ? [140] : n == 2 ? [170, 105] : [178, 132, 88]
        for (i, p) in face.dropFirst().enumerated() {
            let outer = i >= 3
            let a = (outer ? [160, 112, 205][(i - 3) % 3] : angles[i]) * .pi / 180
            let d = outer ? ring + 92 * s * grow : ring
            let r = (outer ? 72 : i == 0 ? 86 : 80) * s * p.def.size
            p.place(box(c.x + cos(a) * d, c.y - sin(a) * d, r), .round, s)
        }
    }

    private func placeStick(_ c: CGPoint) {
        origin = c
        let r = radius
        switch steer {
        case .stick, .slider:
            let w = steer == .slider ? r * 3.3 : r * 2.4, h = steer == .slider ? r * 1.15 : r * 2.4, k = r * 0.44
            stickBase.frame = box(c.x, c.y, w, h); stickBase.layer.cornerRadius = h / 2
            knob.frame = box(c.x, c.y, k * 2); knob.layer.cornerRadius = k
            let e: CGFloat = 16
            for (bit, a) in arrows {
                let p: CGPoint = bit == 1 ? CGPoint(x: w / 2, y: e) : bit == 2 ? CGPoint(x: w / 2, y: h - e) : bit == 4 ? CGPoint(x: e + 2, y: h / 2) : CGPoint(x: w - e - 2, y: h / 2)
                a.frame = box(p.x, p.y, 26)
            }
        case .dpad:
            let R = r * 1.2, t = R * 0.36, w = R * 2
            stickBase.frame = box(c.x, c.y, w)
            let pts = [(-t, -R), (t, -R), (t, -t), (R, -t), (R, t), (t, t), (t, R), (-t, R), (-t, t), (-R, t), (-R, -t), (-t, -t)]
            let path = UIBezierPath()
            for (i, p) in pts.enumerated() { let q = CGPoint(x: R + p.0, y: R + p.1); if i == 0 { path.move(to: q) } else { path.addLine(to: q) } }
            path.close(); cross?.path = path.cgPath
            let e = R * 0.68
            for (bit, a) in arrows {
                let p: CGPoint = bit == 1 ? CGPoint(x: R, y: R - e) : bit == 2 ? CGPoint(x: R, y: R + e) : bit == 4 ? CGPoint(x: R - e, y: R) : CGPoint(x: R + e, y: R)
                a.frame = box(p.x, p.y, 28)
            }
        default: break
        }
    }

    func showTilt(_ v: Double) { if steer == .tilt { tiltDot.center.x = 110 + CGFloat(v) * 100 } }

    var firstFace: CGPoint? { group(.face).first?.center }
    var heldCount: Int { pads.filter(\.down).count }
    var steerPoint: CGPoint { group(.steer).last?.center ?? home }
    func point(of label: String) -> CGPoint? {
        pads.first { $0.def.label.caseInsensitiveCompare(label) == .orderedSame || $0.accessibilityIdentifier == label }.map { CGPoint(x: rect($0).midX, y: rect($0).midY) }
    }
    func openTray() { if !trayOpen { toggleTray() } }
    func openKeypad() { if !keypadOpen { toggleKeypad() } }

    // MARK: UIKit touches

    override func touchesBegan(_ ts: Set<UITouch>, with event: UIEvent?) {
        for t in ts {
            let p = t.location(in: self)
            if t.type == .indirectPointer {
                let mask = event?.buttonMask ?? .primary
                if let c = hit(p, chromeOnly: true) { owners[ObjectIdentifier(t)] = .pad(c); set(c, true); continue }
                pointerBegan(ObjectIdentifier(t), p, mask.contains(.secondary) ? 1 : mask.contains(.button(3)) ? 2 : 0)
            } else { began(ObjectIdentifier(t), p) }
        }
    }
    override func touchesMoved(_ ts: Set<UITouch>, with event: UIEvent?) { for t in ts { moved(ObjectIdentifier(t), t.location(in: self)) } }
    override func touchesEnded(_ ts: Set<UITouch>, with event: UIEvent?) { for t in ts { ended(ObjectIdentifier(t), t.location(in: self), cancelled: false) } }
    override func touchesCancelled(_ ts: Set<UITouch>, with event: UIEvent?) { for t in ts { ended(ObjectIdentifier(t), t.location(in: self), cancelled: true) } }

    // MARK: gesture engine

    private func rect(_ p: Pad) -> CGRect { p.role == .tray ? p.frame.offsetBy(dx: trayView.frame.minX, dy: trayView.frame.minY) : p.frame }
    private var reach: CGFloat { scene.reach ?? (scene.genre == .race && !scene.playTouch ? 20 : 8) }
    /// Distance from a point to the edge of a button; negative inside.
    private func gap(_ p: Pad, _ pt: CGPoint) -> CGFloat {
        let r = rect(p), dx = pt.x - r.midX, dy = pt.y - r.midY
        if p.round { return hypot(dx, dy) - r.width / 2 }
        let ox = abs(dx) - r.width / 2, oy = abs(dy) - r.height / 2
        return ox > 0 || oy > 0 ? hypot(max(ox, 0), max(oy, 0)) : max(ox, oy)
    }
    private func hit(_ pt: CGPoint, chromeOnly: Bool = false, roles: Set<Pad.Role>? = nil) -> Pad? {
        var best: (Pad, CGFloat)?
        for p in pads {
            if p.role == .tray && !trayOpen { continue }
            if chromeOnly && !(p.role == .chrome || p.role == .quick || p.role == .tray || p.role == .go) { continue }
            if let roles, !roles.contains(p.role) { continue }
            let r = rect(p)
            let slop: CGFloat = switch p.role {
            case .steer: max(24, reach)
            case .tray, .key: 5
            case .face, .left: reach
            default: 8
            }
            guard r.insetBy(dx: -slop, dy: -slop).contains(pt) else { continue }
            let d = gap(p, pt) + hypot(pt.x - r.midX, pt.y - r.midY) * 0.01 - (p.role == .tray ? 1000 : 0)
            if best == nil || d < best!.1 { best = (p, d) }
        }
        return best?.0
    }
    /// A generous steering zone: anywhere in the lower left corner picks the nearer arrow.
    private func steerZone(_ p: CGPoint) -> Pad? {
        let st = group(.steer)
        guard st.count == 2, !scene.playTouch, reach > 8 else { return nil }
        let u = st[0].frame.union(st[1].frame)
        guard p.x < u.maxX + 50, p.y > u.minY - 70 else { return nil }
        return p.x < u.midX ? st[0] : st[1]
    }
    private func buzz() { if haptics { haptic.impactOccurred() } }

    private func set(_ p: Pad, _ d: Bool) {
        guard p.down != d, let input else { return }
        p.down = d
        if d { buzz() }
        if let c = p.cmd {
            if layout.kids && p.accessibilityIdentifier == "menu" {
                // Hold to open, so small hands don't leave the game by accident.
                if d {
                    holdGen += 1; let g = holdGen
                    DispatchQueue.main.asyncAfter(deadline: .now() + 1.0) { [weak self, weak p] in
                        guard let self, let p, g == holdGen, p.down else { return }
                        p.down = false; c()
                    }
                } else { holdGen += 1; onHint?("Hold to pause") }
            } else if !d { c() }
            return
        }
        if p.def.actions == [.cruise] { if !d { setCruise(!cruiseOn) }; return }
        if p.def.actions == [.keypad] { if !d { DispatchQueue.main.async { [weak self] in self?.toggleKeypad() } }; return }
        switch p.role {
        case .steer:
            let st = group(.steer)
            holdSteer(st[0].down || st[1].down)
            input.stick((st[1].down ? 1 : 0) - (st[0].down ? 1 : 0), 0)
        case .nav:
            let v: [(Double, Double)] = [(0, -1), (0, 1), (-1, 0), (1, 0)]
            input.menuDir(d ? v[p.index].0 : 0, d ? v[p.index].1 : 0)
        default:
            if p.role == .tray { armTray() }
            if d && !inMenu && !scene.cruise.isEmpty {
                if p.accessibilityIdentifier == "back" { engaged = false; syncCruise() }
                else if p.def.engages && !cruiseOn { setCruise(true) }
                else if p.role == .face || p.role == .left || p.role == .bottom { engage() }
            }
            let l = input.press(p.def, d)
            if p.def.mode == .latch { p.latched = l }
            if !d && p.accessibilityIdentifier == "back" && layout.backKeys && !inMenu {
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.3) { [weak self] in if self?.inMenu == false { self?.openKeypad() } }
            }
            if !d && p.accessibilityIdentifier == "back" && layout.backToMenu && !inMenu {
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.3) { [weak self] in self?.show(menu: true) }
            }
            if !d && p.role == .ok && p.index == 0 && layout.autoPlay && inMenu {
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.4) { [weak self] in if self?.inMenu == true { self?.show(menu: false) } }
            }
        }
    }
    func syncLatch() { for b in pads where b.def.actions == [.rightToggle] { b.latched = input.rightMode } }

    private var stickBusy: Bool { owners.values.contains { if case .stick = $0 { true } else { false } } }
    private var mouseBusy: Bool { owners.values.contains { if case .mouse = $0 { true } else { false } } }

    private func inStickZone(_ p: CGPoint) -> Bool {
        guard [.stick, .dpad, .slider].contains(steer) else { return false }
        if stickBase.frame.insetBy(dx: -24, dy: -24).contains(p) { return true }
        if docked || (Device.phone && scene.playTouch) { return p.x < viewport.minX && p.y > bounds.height * 0.4 }
        if scene.playTouch { return false }   // the image stays touchable
        // Leave the middle of the picture free when taps there reach the game.
        let w = layout.passClicks ? min(bounds.width * 0.4, home.x + radius * 2.2) : bounds.width * 0.4
        return CGRect(x: 0, y: home.y - radius * 2.6, width: w, height: radius * 5.2).contains(p)
    }

    func began(_ id: AnyHashable, _ p: CGPoint) {
        guard input != nil else { return }
        if canFade && nearChrome(p) {
            let was = faded
            wake()
            // Reaching for faded buttons in play only brings them back, unless one was hit squarely.
            if was && playing && hit(p) == nil && !inStickZone(p) { owners[id] = .ignored; return }
        }
        if let c = hit(p, chromeOnly: true) { owners[id] = .pad(c); set(c, true); return }
        if trayOpen { if trayView.frame.contains(p) { owners[id] = .ignored; return }; toggleTray() }
        onTouch?()
        if keypadOpen, let c = hit(p, roles: [.key]) { owners[id] = .pad(c); set(c, true); return }
        if controlsVisible && !keypadOpen {
            if let c = hit(p) ?? steerZone(p) {
                owners[id] = .pad(c); set(c, true); chord(id, c, p)
                if !scene.look.isEmpty && c.role == .face && c.index == 0 && looker == nil { looker = id; lookX = p.x }
                return
            }
            if !stickBusy && inStickZone(p) {
                owners[id] = .stick
                holdSteer(true)
                if steer == .dpad || docked || scene.playTouch { placeStick(home) }
                else {
                    let w = stickBase.bounds.width / 2, h = stickBase.bounds.height / 2
                    placeStick(CGPoint(x: min(max(p.x, w * 0.7), bounds.width - w), y: min(max(p.y, h), bounds.height - h * 0.7)))
                    if steer == .slider { origin.x = p.x }
                }
                stickTo(p); return
            }
            if !scene.look.isEmpty && !inMenu && looker == nil && p.x > bounds.midX {
                owners[id] = .look; looker = id; lookX = p.x; engage(); return
            }
        }
        let mode = pointer
        if playing && mode != .off {
            // Only a lone tap in the open part of the picture passes, so a slipped thumb does nothing.
            let r = imageRect, x = (p.x - r.minX) / r.width, y = (p.y - r.minY) / r.height
            let busy = owners.values.contains { if case .ignored = $0 { false } else { true } }
            let near = pads.contains { ($0.role == .face || $0.role == .left || $0.role == .steer) && $0.frame.insetBy(dx: -40, dy: -40).contains(p) }
            if busy || near || x < 0.15 || x > 0.85 || y > 0.88 || y < 0 { owners[id] = .ignored; return }
            if mode != .trackpad { owners[id] = .tap(p, CACurrentMediaTime()); return }
        }
        guard mode != .off, imageRect.insetBy(dx: -6, dy: -6).contains(p) || mode == .trackpad else { owners[id] = .ignored; return }
        if mouseBusy && layout.twoFingerPan && m == .pending {
            owners[id] = .second; m = .panning; mGen += 1; panFrom = mLast; panned = false
            return
        }
        if mouseBusy {
            // A second finger shortly after the first makes a right click.
            let early = CACurrentMediaTime() - mAt < 0.35
            if (m == .pending || (m == .dragging && early && mMode == .direct)) && mMode != .kids && mMode != .follow && !layout.kids {
                owners[id] = .second
                if m == .dragging { input.mouse(mBtn, false) }
                m = .done; mGen += 1
                input.click(1); buzz()
            } else { owners[id] = .ignored }
            return
        }
        owners[id] = .mouse
        mMode = mode
        mouseBegan(p)
    }

    func moved(_ id: AnyHashable, _ p: CGPoint) {
        if let l = looker, l == id {
            // Deflection from where the thumb landed sets the turn rate.
            let full = 90 * s, dead: CGFloat = 12
            var dx = p.x - lookX
            if abs(dx) > full { lookX = p.x - (dx < 0 ? -full : full); dx = p.x - lookX }
            let v = abs(dx) < dead ? 0 : (abs(dx) - dead) / (full - dead)
            input.lookKeys = scene.look
            input.turn(Double(dx < 0 ? -v : v))
            return
        }
        switch owners[id] {
        case .pad(let c)?:
            // Slide between neighbouring buttons.
            var cur = c
            let fam: Set<Pad.Role>? = switch c.role {
            case .face, .left: scene.slide ? [.face, .left] : nil
            case .steer: [.steer]
            case .nav: [.nav]
            case .key: c.index < 4 ? [.key] : nil
            default: nil
            }
            if let fam, c.def.slides, gap(c, p) > 0 {
                var n = hit(p, roles: fam)
                if c.role == .steer {
                    let st = group(.steer), mid = (st[0].frame.maxX + st[1].frame.minX) / 2
                    n = abs(p.x - mid) < 6 ? c : p.x < mid ? st[0] : st[1]
                }
                if let n, n !== c, n.def.slides, n.role != .key || n.index < 4, gap(n, p) < gap(c, p) - 4 || c.role == .steer {
                    // Press the new one first so shared keys stay down.
                    if chords[id] === n { chords[id] = nil }
                    owners[id] = .pad(n); set(n, true)
                    if !owned(c) { set(c, false) }
                    cur = n
                }
            }
            chord(id, cur, p)
        case .stick?: stickTo(p)
        case .mouse?: mouseMoved(p)
        case .tap(let o, _)?: if hypot(p.x - o.x, p.y - o.y) > 14 { owners[id] = .ignored }
        case .pointer?: pointerMove(p)
        default: break
        }
    }

    private func owned(_ c: Pad) -> Bool {
        chords.values.contains { $0 === c } || owners.values.contains { if case .pad(let x) = $0 { x === c } else { false } }
    }
    /// With chord=1 a thumb between two buttons holds both.
    private func chord(_ id: AnyHashable, _ c: Pad, _ p: CGPoint) {
        guard scene.chord, c.role == .face, c.def.slides else { return }
        let n = gap(c, p) < -14 ? nil : group(.face).filter { $0 !== c && $0.def.slides && gap($0, p) < 22 }.min { gap($0, p) < gap($1, p) }
        let old = chords[id]
        guard old !== n else { return }
        chords[id] = n
        if let n { set(n, true) }
        if let old, !owned(old) { set(old, false) }
    }

    func ended(_ id: AnyHashable, _ p: CGPoint, cancelled: Bool) {
        guard let o = owners.removeValue(forKey: id) else { return }
        if let l = looker, l == id { looker = nil; input.turn(0) }
        if let x = chords.removeValue(forKey: id), !owned(x) { set(x, false) }
        switch o {
        case .pad(let c):
            if owned(c) { return }
            if cancelled && c.cmd != nil { c.down = false } else { set(c, false) }
        case .stick: input.stick(0, 0); holdSteer(false); placeStick(home); lightArrows()
        case .mouse: mouseEnded(cancelled)
        case .tap(let o, let at):
            if !cancelled && CACurrentMediaTime() - at < 0.6 { let (x, y) = norm(o); input.move(x, y); input.click(0) }
        case .second: if m == .panning { mouseEnded(cancelled) }
        case .pointer(let b): input.mouse(b, false, immediate: true)
        default: break
        }
    }

    func releaseAll() {
        guard input != nil else { return }
        owners = [:]; chords = [:]; looker = nil; m = .idle; mGen += 1; engaged = false; steerHeld = false
        for b in pads { b.down = false; if b.def.mode == .latch { b.latched = false } }
        input.releaseAll()
        placeStick(home); lightArrows()
    }

    // MARK: steering

    private func stickTo(_ p: CGPoint) {
        let r = radius
        var dx = (p.x - origin.x) / r, dy = steer == .slider ? 0 : (p.y - origin.y) / r
        let mag = hypot(dx, dy)
        if mag > 1 {
            dx /= mag; dy /= mag
            let over = (mag - 1.4) * r
            if over > 0 && steer != .dpad && !docked && !scene.playTouch {
                placeStick(CGPoint(x: origin.x + dx * over, y: steer == .slider ? origin.y : origin.y + dy * over))
            }
        }
        knob.center = CGPoint(x: origin.x + dx * r, y: origin.y + dy * r)
        let before = input.activeDirs
        if steer == .slider {
            let v = Double(dx), a = abs(v)
            input.steer(a < 0.1 ? 0 : (v < 0 ? -1 : 1) * min(1, (a - 0.1) / 0.8))
            for (bit, i) in arrows { let on = (bit == 4 && v < -0.1) || (bit == 8 && v > 0.1); i.tintColor = on ? Pad.accent : .white }
            return
        }
        if mag < 0.18 { input.stick(0, 0) }
        else if input.joystick {
            let k = min(1, (mag - 0.18) / 0.7) / max(hypot(dx, dy), 0.001)
            input.stick(Double(dx * k), Double(dy * k))
        } else {
            // Eight sectors; cardinal directions are wider than diagonals.
            let n = max(hypot(dx, dy), 0.001), ux = Double(dx / n), uy = Double(dy / n)
            let t = steer == .dpad ? 0.5 : 0.42
            input.directions(up: uy < -t, down: uy > t, left: ux < -t, right: ux > t)
        }
        if input.activeDirs != before && input.activeDirs != 0 { buzz() }
        lightArrows()
    }
    private func lightArrows() {
        for (b, a) in arrows {
            let on = (input?.activeDirs ?? 0) & b != 0
            a.tintColor = on ? Pad.accent : .white; a.alpha = on ? 1 : 0.8
        }
    }

    // MARK: mouse from touch

    private func norm(_ p: CGPoint) -> (Double, Double) {
        let r = imageRect
        var x = Double((p.x - r.minX) / r.width), y = Double((p.y - r.minY) / r.height)
        if layout.edgeScroll {  // make edge scrolling reachable with a finger
            if x < 0.015 { x = 0 } else if x > 0.985 { x = 1 }
            if y < 0.015 { y = 0 } else if y > 0.985 { y = 1 }
        }
        return (x, y)
    }
    private func after(_ t: Double, _ f: @escaping () -> Void) {
        let g = mGen
        DispatchQueue.main.asyncAfter(deadline: .now() + t) { [weak self] in if self?.mGen == g { f() } }
    }

    private func mouseBegan(_ p: CGPoint) {
        m = .pending; mStart = p; mLast = p; mAt = CACurrentMediaTime(); mGen += 1
        mBtn = input.rightMode && mMode != .kids ? 1 : 0
        let (x, y) = norm(p)
        switch mMode {
        case .trackpad:
            // Tap followed by a touch starts a drag.
            if mAt - lastTap < 0.28 { m = .dragging; input.mouse(mBtn, true) }
            return
        case .pan: return
        case .follow: input.move(x, y); m = .moving; return  // a quick tap still clicks, for menus
        default: input.move(x, y)
        }
        if layout.edgeScroll && (x == 0 || x == 1 || y == 0 || y == 1) {
            after(0.3) { [weak self] in if self?.m == .pending { self?.m = .done } }  // holding an edge just scrolls
            return
        }
        switch mMode {
        case .kids: m = .dragging; input.mouse(0, true)
        case .hold:
            after(0.5) { [weak self] in
                guard let self, m == .pending else { return }
                m = .done; buzz(); input.click(mBtn == 1 ? 0 : 1)
            }
        default:
            // Short grace period so a two-finger tap doesn't click first; after that the button is held.
            after(0.09) { [weak self] in
                guard let self, m == .pending else { return }
                m = .dragging; input.mouse(mBtn, true)
            }
        }
    }
    private func mouseMoved(_ p: CGPoint) {
        defer { mLast = p }
        if m == .panning {
            // Content follows the fingers, so the view moves the other way.
            let dx = p.x - panFrom.x, dy = p.y - panFrom.y
            if hypot(dx, dy) > 24 { panned = true }
            if panned {
                input.directions(up: dy > 24, down: dy < -24, left: dx > 24, right: dx < -24)
                panFrom = CGPoint(x: p.x - max(-60, min(60, dx)), y: p.y - max(-60, min(60, dy)))
            }
            return
        }
        let far = hypot(p.x - mStart.x, p.y - mStart.y) > 10
        switch mMode {
        case .trackpad, .pan:
            let k = (mMode == .pan ? 1.0 : 1.3) * layout.sensitivity * input.guestW / Double(imageRect.width)
            if m == .pending && far { m = .moving }
            if m == .moving || m == .dragging { input.moveBy(Double(p.x - mLast.x) * k, Double(p.y - mLast.y) * k) }
            return
        default: break
        }
        if m == .pending && far { m = .dragging; input.mouse(mBtn, true) }
        if m == .dragging || m == .moving { let (x, y) = norm(p); input.move(x, y) }
    }
    private func mouseEnded(_ cancelled: Bool) {
        mGen += 1
        switch m {
        case .pending: if !cancelled { input.click(mBtn); lastTap = CACurrentMediaTime() }
        case .dragging: input.mouse(mBtn, false); lastTap = 0
        case .moving:
            if mMode == .follow && !cancelled && CACurrentMediaTime() - mAt < 0.3 && hypot(mLast.x - mStart.x, mLast.y - mStart.y) < 14 { input.click(0) }
        case .panning:
            input.directions()
            if !panned && !cancelled { input.click(1); buzz() }
        default: break
        }
        m = .idle
        // Park the cursor off the edge so the map stops scrolling.
        if layout.edgeScroll && mMode != .trackpad && (input.mx == 0 || input.mx == 1 || input.my == 0 || input.my == 1) {
            after(0.25) { [weak self] in
                guard let self else { return }
                input.move(min(max(input.mx, 0.04), 0.96), min(max(input.my, 0.06), 0.96))
            }
        }
    }

    // MARK: hardware pointer

    func pointerMove(_ p: CGPoint) { let (x, y) = norm(p); input?.move(x, y) }
    private func pointerBegan(_ id: AnyHashable, _ p: CGPoint, _ b: Int) {
        owners[id] = .pointer(b)
        pointerMove(p)
        input.mouse(b, true, immediate: true)
    }
}

extension TouchButton {
    init(label: String, icon: String? = nil, actions: [Action] = []) { self.label = label; self.icon = icon; self.actions = actions }
}

/// A single on-screen button. Dark fill, light rim and an outer shadow keep it legible on any scene.
final class Pad: UIView {
    enum Role { case face, left, quick, tray, chrome, nav, ok, steer, go, key, bottom }
    private(set) var round = false
    var on = false { didSet { refresh() } }
    func badge(_ t: String) { label.text = def.label.uppercased() + (round ? "\n" : ": ") + t; label.numberOfLines = round ? 3 : 1; accessibilityValue = t }
    enum Shape { case round, pedal, chip }
    static let accent = UIColor(red: 0.25, green: 0.88, blue: 0.82, alpha: 1)
    static let kidColors = [UIColor(red: 1, green: 0.62, blue: 0.1, alpha: 1), UIColor(red: 0.95, green: 0.3, blue: 0.55, alpha: 1),
                            UIColor(red: 0.3, green: 0.7, blue: 1, alpha: 1), UIColor(red: 0.45, green: 0.8, blue: 0.3, alpha: 1)]
    let def: TouchButton
    let role: Role
    var index: Int
    var cmd: (() -> Void)?
    var caption: String?
    var marked = false { didSet { refresh() } }
    private let kids: Bool
    private let label = UILabel(), sub = UILabel()
    private var icon: UIImageView?
    var down = false { didSet { refresh() } }
    var latched = false { didSet { refresh() } }

    static func plate() -> UIView {
        let v = UIView()
        v.backgroundColor = UIColor(white: 0.05, alpha: 0.55)
        v.layer.borderColor = UIColor(white: 1, alpha: 0.8).cgColor; v.layer.borderWidth = 2.5
        v.layer.shadowColor = UIColor.black.cgColor; v.layer.shadowOpacity = 0.6; v.layer.shadowRadius = 4; v.layer.shadowOffset = .zero
        return v
    }

    private var primary: Bool { ((role == .face || role == .ok) && index == 0) || role == .go || (role == .key && index == 4) }
    private var tint: UIColor {
        if kids && (role == .face || role == .steer || role == .left) { return role == .steer ? Pad.kidColors[2] : Pad.kidColors[index % 4] }
        return primary || marked || on ? Pad.accent : .white
    }

    init(_ d: TouchButton, role: Role, index: Int, kids: Bool) {
        def = d; self.role = role; self.index = index; self.kids = kids
        super.init(frame: .zero)
        layer.borderWidth = role == .chrome || role == .quick || role == .tray ? 1.5 : 2.5
        layer.shadowColor = UIColor.black.cgColor; layer.shadowOpacity = 0.6; layer.shadowRadius = 4; layer.shadowOffset = .zero
        for l in [label, sub] {
            l.textColor = .white; l.textAlignment = .center; l.adjustsFontSizeToFitWidth = true; l.minimumScaleFactor = 0.55
            l.layer.shadowColor = UIColor.black.cgColor; l.layer.shadowOpacity = 1; l.layer.shadowRadius = 2; l.layer.shadowOffset = CGSize(width: 0, height: 1)
            addSubview(l)
        }
        label.text = d.label; sub.text = d.sub; sub.textColor = UIColor(white: 1, alpha: 0.85)
        if let n = d.icon {
            let big = role == .steer || role == .face || (role == .go && index == 0)
            let small = role == .left
            let i = UIImageView(image: UIImage(systemName: n, withConfiguration: UIImage.SymbolConfiguration(pointSize: Device.phone ? (big ? 24 : small ? 15 : 17) : big ? (kids ? 40 : 32) : small ? 18 : 21, weight: .bold)))
            i.tintColor = .white; i.contentMode = .center; addSubview(i); icon = i
        }
        isAccessibilityElement = true; accessibilityLabel = d.label; accessibilityTraits = .button
        refresh()
    }
    required init?(coder: NSCoder) { fatalError() }

    private func font(_ pt: CGFloat, _ w: UIFont.Weight = .heavy) -> UIFont {
        let f = UIFont.systemFont(ofSize: pt, weight: w)
        return f.fontDescriptor.withDesign(.rounded).map { UIFont(descriptor: $0, size: pt) } ?? f
    }

    func place(_ r: CGRect, _ shape: Shape, _ s: CGFloat) {
        transform = .identity
        // Never smaller than a comfortable touch target, whatever the size setting.
        let r = r.insetBy(dx: min(0, (r.width - 44) / 2), dy: min(0, (r.height - 44) / 2))
        frame = r; round = shape == .round
        let k = Device.phone ? 0.8 : min(max(s, 0.8), 1.3), b = bounds
        layer.cornerRadius = shape == .round ? r.width / 2 : shape == .pedal ? 26 * s : 13
        layer.cornerCurve = shape == .round ? .circular : .continuous
        sub.isHidden = true; label.isHidden = false
        if let icon {
            let cap = caption ?? (role == .quick || role == .tray || role == .face || role == .left || role == .go ? def.label : nil)
            if let cap {
                let rnd = shape == .round
                label.text = cap.uppercased(); label.font = font(rnd ? 13 * k : 11)
                let ch: CGFloat = rnd ? 18 : 14
                icon.frame = CGRect(x: 0, y: rnd ? b.height * 0.14 : 6, width: b.width, height: b.height - ch - (rnd ? b.height * 0.32 : 14))
                label.frame = CGRect(x: 4, y: icon.frame.maxY - 1, width: b.width - 8, height: ch)
                if Device.phone {
                    label.font = font(9.5)
                    let t: CGFloat = rnd ? b.height * 0.14 : 3
                    icon.frame = CGRect(x: 0, y: t, width: b.width, height: b.height - 2 * t - 13)
                    label.frame = CGRect(x: 3, y: icon.frame.maxY, width: b.width - 6, height: 12)
                }
            } else { label.isHidden = true; icon.frame = b }
        } else if shape == .chip {
            label.text = def.label.uppercased()
            label.font = font(Device.phone ? (role == .key ? 13 : 11) : role == .tray ? 13 : role == .key ? 16 * k : 12)
            if def.actions == [.cruise] { badge(on ? "ON" : "OFF") }
            label.numberOfLines = 2
            label.frame = b.insetBy(dx: 5, dy: 4)
        } else {
            label.font = font((primary ? 18 : r.width < 76 * s ? 13 : 15) * k)
            if Device.phone { label.font = font(primary ? 15 : 12) }
            label.numberOfLines = def.label.contains(" ") ? 2 : 1
            if def.sub.isEmpty { label.frame = b.insetBy(dx: Device.phone ? 5 : 7, dy: 6) }
            else {
                sub.isHidden = false; sub.font = font(11.5 * k, .semibold)
                label.frame = CGRect(x: 8, y: b.midY - 17 * k, width: b.width - 16, height: 22 * k)
                sub.frame = CGRect(x: 10, y: b.midY + 4 * k, width: b.width - 20, height: 14 * k)
            }
        }
        refresh()
    }
    private func refresh() {
        let t = tint
        if latched { backgroundColor = UIColor.systemOrange.withAlphaComponent(0.9) }
        else if kids && role != .chrome && role != .quick { backgroundColor = t.withAlphaComponent(down ? 1 : 0.8) }
        else if down { backgroundColor = t.withAlphaComponent(0.65) }
        else if role == .go || on { backgroundColor = UIColor(red: 0.0, green: 0.45, blue: 0.43, alpha: 0.95) }
        else if primary { backgroundColor = UIColor(red: 0.02, green: 0.28, blue: 0.27, alpha: 0.72) }
        else { backgroundColor = UIColor(white: 0.06, alpha: role == .chrome || role == .quick ? 0.7 : 0.58) }
        let rim = kids && role != .chrome && role != .quick ? UIColor.white : t
        layer.borderColor = (latched ? UIColor.white : rim).withAlphaComponent(down || primary || marked || on ? 1 : role == .chrome || role == .quick ? 0.45 : 0.85).cgColor
        transform = down ? CGAffineTransform(scaleX: 0.93, y: 0.93) : .identity
    }
}

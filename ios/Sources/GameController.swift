import AVFoundation
import CoreMotion
import GameController
import Metal
import SwiftUI
import UIKit

final class MetalView: UIView {
    override class var layerClass: AnyClass { CAMetalLayer.self }
    var metal: CAMetalLayer { layer as! CAMetalLayer }
}

@MainActor @Observable
final class GameMenuModel {
    var title = ""
    var upscale = "auto"
    var controls = true
    var hud = false
    var tilt = false
    var canTilt = false
    var frame = "rails"
    var confirmQuit = false
    var focus = 0
    var padNav = false
    var kids = false
    @ObservationIgnored var act: (String) -> Void = { _ in }
}

final class GameController: UIViewController, UIKeyInput, UIPointerInteractionDelegate {
    let game: Game
    let script: String?
    let saves: URL?
    var onFinish: ((_ fatal: String) -> Void)?

    private let store = Store.shared
    private let layout: ControlLayout
    private let metal = MetalView()
    private let surface: TouchSurface
    private var session: WSession?
    private var input: Input?
    private let hud = UILabel()
    private let loading = UIStackView()
    private let toastLabel = PaddedLabel()
    private var menuHost: UIHostingController<GameMenu>?
    private let model = GameMenuModel()
    private let homeButton = HomeButton()
    private var homeHint: HomeHint?
    private var homeCombo = HomeCombo()
    private var link: CADisplayLink?
    private var observers: [NSObjectProtocol] = []
    private var keyboardUp = false, keyboardAt = 0.0
    private var quitting = false
    private var started = false
    private var tick = 0
    private var lastPadBits: UInt32 = 0, padMouse: UInt32 = 0
    private var swallowPad = false
    private var heldKeys: [Int: Int] = [:]
    private var repeatTimer: Timer?
    private var motion: CMMotionManager?
    private var sceneSeq = 0, lastTarget = "", manualAt = 0.0
    private var scrollAcc: CGFloat = 0
    private var guestCursor = true
    private var mouseContext = -1, toldRelative = false
    private var lastFrames: UInt64 = 0
    private var toastGen = 0
    private lazy var noInput = UIView(frame: .zero)
    private lazy var accessory: UIView = makeAccessory()

    init(game: Game, script: String? = nil, saves: URL? = nil) {
        self.game = game; self.script = script; self.saves = saves
        layout = ControlLayout(game)
        surface = TouchSurface(layout)
        super.init(nibName: nil, bundle: nil)
    }
    required init?(coder: NSCoder) { fatalError() }

    override var prefersStatusBarHidden: Bool { true }
    override var prefersHomeIndicatorAutoHidden: Bool { true }
    override var preferredScreenEdgesDeferringSystemGestures: UIRectEdge { .all }
    override var canBecomeFirstResponder: Bool { true }
    override var supportedInterfaceOrientations: UIInterfaceOrientationMask { Device.phone ? .landscape : .all }

    // MARK: setup

    override func viewDidLoad() {
        super.viewDidLoad()
        view.backgroundColor = .black
        let l = metal.metal
        l.device = MTLCreateSystemDefaultDevice(); l.pixelFormat = .bgra8Unorm; l.framebufferOnly = true; l.isOpaque = true
        metal.isUserInteractionEnabled = false
        view.addSubview(metal); view.addSubview(surface)

        let gs = store[game.id]
        surface.scale = store.size; surface.opacity = store.opacity; surface.haptics = store.haptics; surface.fadeChrome = store.fadeChrome
        surface.onFade = { [weak self] a in self?.homeButton.rest = a }
        surface.forceTrackpad = gs.trackpad
        surface.steerOverride = steerChoice
        surface.frameOverride = Frame(rawValue: TestEnv.env["W98_FRAME"] ?? gs.frame ?? store.frame)
        surface.onTouch = { [weak self] in self?.touched() }
        surface.onMode = { [weak self] _ in self?.manualAt = CACurrentMediaTime(); self?.updateTilt() }
        surface.onPause = { [weak self] in self?.openMenu() }
        surface.onHint = { [weak self] in self?.toast($0) }
        surface.onViewport = { [weak self] r in self?.place(r) }
        surface.rebuild()

        hud.font = .monospacedSystemFont(ofSize: 12, weight: .medium); hud.textColor = .white
        hud.backgroundColor = UIColor(white: 0, alpha: 0.6); hud.textAlignment = .center
        hud.layer.cornerRadius = 6; hud.clipsToBounds = true; hud.isHidden = !store.hud; hud.text = "…"
        hud.accessibilityIdentifier = "hud"; hud.adjustsFontSizeToFitWidth = true
        view.addSubview(hud)

        let spin = UIActivityIndicatorView(style: .large); spin.color = .white; spin.startAnimating()
        let t = UILabel(); t.text = "Starting \(game.title)…"; t.textColor = UIColor(white: 1, alpha: 0.8); t.font = .systemFont(ofSize: 17, weight: .medium)
        loading.axis = .vertical; loading.spacing = 14; loading.alignment = .center
        loading.addArrangedSubview(spin); loading.addArrangedSubview(t)
        loading.isUserInteractionEnabled = false
        loading.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(loading)
        NSLayoutConstraint.activate([loading.centerXAnchor.constraint(equalTo: view.centerXAnchor), loading.centerYAnchor.constraint(equalTo: view.centerYAnchor)])

        toastLabel.font = .systemFont(ofSize: 15, weight: .semibold); toastLabel.textColor = .white
        toastLabel.backgroundColor = UIColor(white: 0.1, alpha: 0.85); toastLabel.layer.cornerRadius = 18; toastLabel.clipsToBounds = true
        toastLabel.alpha = 0; toastLabel.isUserInteractionEnabled = false
        view.addSubview(toastLabel)

        homeButton.onOpen = { [weak self] in self?.openMenu() }
        homeButton.onWake = { [weak self] in self?.surface.wake() }
        view.addSubview(homeButton)
        let swipe = HomeSwipe()
        swipe.allowed = { [weak self] in self?.menuHost == nil }
        swipe.onSwipe = { [weak self] in self?.openMenu() }
        view.addGestureRecognizer(swipe)
        model.kids = layout.kids

        // Trackpad / mouse.
        view.addGestureRecognizer(UIHoverGestureRecognizer(target: self, action: #selector(hover(_:))))
        let scroll = UIPanGestureRecognizer(target: self, action: #selector(scrolled(_:)))
        scroll.allowedScrollTypesMask = .all; scroll.allowedTouchTypes = []; scroll.cancelsTouchesInView = false
        view.addGestureRecognizer(scroll)
        surface.addInteraction(UIPointerInteraction(delegate: self))

        model.title = game.title; model.upscale = store.upscale(for: game.id); model.hud = store.hud
        model.canTilt = layout.main.genre == .race; model.tilt = gs.tilt
        model.frame = surface.frameMode.rawValue
        model.act = { [weak self] in self?.action($0) }

        let nc = NotificationCenter.default
        func on(_ n: Notification.Name, _ f: @escaping (GameController) -> Void) {
            observers.append(nc.addObserver(forName: n, object: nil, queue: .main) { [weak self] _ in
                MainActor.assumeIsolated { if let self { f(self) } }
            })
        }
        on(.GCControllerDidConnect) { $0.attachPads(); $0.toast("Controller connected") }
        on(.GCControllerDidDisconnect) {
            guard $0.gamepad == nil else { return }
            $0.input?.hardwarePad(on: false, x: 0, y: 0, bits: 0)
            if $0.autoHidden { $0.setControls(true) }
        }
        on(UIScene.willDeactivateNotification) { $0.releaseInput() }
        on(UIScene.didEnterBackgroundNotification) { $0.session?.setBackground(true) }
        on(UIScene.willEnterForegroundNotification) { $0.session?.setBackground(false) }
        on(AVAudioSession.interruptionNotification) { $0.session?.setBackground(UIApplication.shared.applicationState == .background) }
        on(UIResponder.keyboardDidHideNotification) { if $0.keyboardUp && CACurrentMediaTime() - $0.keyboardAt > 1 { $0.setKeyboard(false) } }
        attachPads()
    }

    override func viewDidLayoutSubviews() {
        super.viewDidLayoutSubviews()
        let b = area
        surface.frame = b
        surface.layoutIfNeeded()
        place(surface.viewport)
        hud.frame = CGRect(x: b.midX - 170, y: b.height - 30, width: 340, height: 24)
        menuHost?.view.frame = b
    }

    /// W98_VIEW=1024x768 emulates a smaller screen in the top left corner.
    private var area: CGRect {
        let v = (TestEnv.env["W98_VIEW"] ?? "").split(separator: "x").compactMap { Double($0) }
        return v.count == 2 ? CGRect(x: 0, y: 0, width: v[0], height: v[1]) : view.bounds
    }
    private var steerChoice: Steer? {
        let gs = store[game.id]
        return gs.tilt ? .tilt : gs.steerButtons ? .slider : nil
    }
    private func place(_ vp: CGRect) {
        guard vp.width > 0 else { return }
        metal.frame = vp
        let sc = view.window?.screen.nativeScale ?? traitCollection.displayScale
        metal.metal.contentsScale = sc
        let px = CGSize(width: (vp.width * sc).rounded(), height: (vp.height * sc).rounded())
        if metal.metal.drawableSize != px { metal.metal.drawableSize = px; session?.resizeW(Int(px.width), h: Int(px.height)) }
        homeButton.place(in: area, image: surface.imageRect)
        homeHint?.place(near: homeButton.frame, in: view.bounds)
    }

    override func viewDidAppear(_ a: Bool) {
        super.viewDidAppear(a)
        becomeFirstResponder()
        guard !started else { return }
        started = true
        start()
    }

    private func start() {
        UIApplication.shared.isIdleTimerDisabled = true
        let audio = AVAudioSession.sharedInstance()
        try? audio.setCategory(TestEnv.mute ? .ambient : .playback, options: TestEnv.mute ? [.mixWithOthers] : [])
        try? audio.setActive(true)
        let px = metal.metal.drawableSize
        let log = Paths.logs.appendingPathComponent("\(game.id).log").path
        WSession.setTriggers(layout.triggers.map(\.0))
        guard let s = WSession.start(withArgs: store.args(for: game, script: script, saves: saves), layer: metal.metal, log: log,
                                     width: Int(px.width), height: Int(px.height), joystick: game.info.joystick,
                                     ask: { [weak self] t, m, ty, reply in
                                         MainActor.assumeIsolated { self?.ask(t, m, ty, reply) }
                                     },
                                     ended: { [weak self] _, fatal in MainActor.assumeIsolated { self?.ended(fatal) } })
        else { ended("The game runtime could not be loaded."); return }
        session = s
        let i = Input(s, joystick: game.info.joystick)
        i.dpadToo = layout.kind == .soccer
        i.clickHold = layout.clickHold; i.dirs = surface.scene.dirs
        i.onKeyboard = { [weak self] in self?.setKeyboard(true) }
        i.onRightToggle = { [weak self] on in self?.surface.syncLatch(); self?.toast(on ? "Right click on" : "Right click off") }
        input = i; surface.input = i; surface.isUserInteractionEnabled = true
        s.onWarp = { [weak i] x, y in MainActor.assumeIsolated { i?.warped(x, y) } }
        let l = CADisplayLink(target: self, selector: #selector(frameTick))
        l.add(to: .main, forMode: .common); link = l
        updateTilt()
        if HomeHint.due(kids: layout.kids) { showHomeHint() }
        if let ui = TestEnv.ui { runTestUI(ui) }
        if TestEnv.capture { watchCapture() }
    }

    private func ended(_ fatal: String) {
        link?.invalidate(); link = nil
        motion?.stopDeviceMotionUpdates(); motion = nil
        repeatTimer?.invalidate()
        observers.forEach(NotificationCenter.default.removeObserver); observers = []
        for c in GCController.controllers() { c.extendedGamepad?.buttonHome?.pressedChangedHandler = nil }
        UIApplication.shared.isIdleTimerDisabled = false
        try? AVAudioSession.sharedInstance().setActive(false, options: .notifyOthersOnDeactivation)
        if presentedViewController != nil { dismiss(animated: false) }
        let f = onFinish; onFinish = nil
        f?(fatal)
    }

    // MARK: per frame

    @objc private func frameTick() {
        guard let session, let input else { return }
        tick += 1
        pollPad()
        pollTilt()
        input.tick(link?.duration ?? 1.0 / 60)
        guard tick % 6 == 0 || lastFrames == 0 else { return }
        let st = session.state()
        if st.sceneSeq != sceneSeq {
            sceneSeq = st.sceneSeq
            if layout.triggers.indices.contains(st.scene) {
                let t = layout.triggers[st.scene].1
                // A manual switch holds until the game reports something new. Starting another round later brings the controls back.
                let again = layout.resync && t != "menu" && surface.inMenu && manualAt > 0 && CACurrentMediaTime() - manualAt > 4
                let fresh = t != lastTarget || again
                lastTarget = t
                if fresh {
                    manualAt = 0
                    if t == "menu" { surface.show(menu: true) } else { surface.show(menu: false, scene: t == "play" ? layout.scenes[0].id : t) }
                }
                updateTilt()
            }
        }
        if st.frames > 0 && lastFrames == 0 {
            UIView.animate(withDuration: 0.3) { self.loading.alpha = 0 } completion: { _ in self.loading.removeFromSuperview() }
        }
        lastFrames = st.frames
        surface.aspect = st.aspect
        let mc = surface.mouseContext
        if mc != mouseContext { mouseContext = mc; session.mouseContext(mc, lazy: script != nil && TestEnv.env["W98_EAGER"] == nil) }  // automated runs drive the mouse themselves
        let rel = st.mouse == 3
        if rel != surface.relativeMouse {
            surface.relativeMouse = rel
            if rel && surface.inMenu && layout.menu == .mouse && !surface.forceTrackpad && !toldRelative {
                toldRelative = true; toast("Slide to move the pointer, tap to click")
            }
        }
        input.guestW = Double(max(st.guestW, 1)); input.guestH = Double(max(st.guestH, 1))
        if st.cursor != guestCursor { guestCursor = st.cursor; (surface.interactions.first as? UIPointerInteraction)?.invalidate() }
        if !hud.isHidden && tick % 30 == 0 {
            hud.text = "\(st.status.isEmpty ? "…" : st.status.replacingOccurrences(of: "interp-threaded", with: "interp")) · \(WMemoryFootprint() >> 20) MB"
        }
    }

    // MARK: controls visibility

    private var autoHidden = false
    private func setControls(_ on: Bool) { surface.controlsVisible = on; model.controls = on; autoHidden = false; updateTilt() }
    private func hideControls(_ why: String) {
        guard surface.controlsVisible else { return }
        setControls(false); autoHidden = true
        toast("\(why) · touch controls hidden")
    }
    private func touched() {
        // Touching the screen in a non-mouse game brings auto-hidden controls back.
        if autoHidden && layout.hasControls { setControls(true) }
    }
    private func releaseInput() {
        surface.releaseAll()
        heldKeys = [:]; repeatTimer?.invalidate()
    }

    func toast(_ s: String) {
        toastGen += 1; let g = toastGen
        toastLabel.text = s; toastLabel.sizeToFit()
        toastLabel.center = CGPoint(x: view.bounds.midX, y: menuHost != nil ? view.bounds.height - 50 : 90)
        view.bringSubviewToFront(toastLabel)
        UIView.animate(withDuration: 0.15) { self.toastLabel.alpha = 1 }
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.8) { [weak self] in
            guard let self, g == toastGen else { return }
            UIView.animate(withDuration: 0.3) { self.toastLabel.alpha = 0 }
        }
    }

    // MARK: menu

    private func showHomeHint() {
        let h = HomeHint(kids: layout.kids)
        h.place(near: homeButton.frame, in: view.bounds)
        view.insertSubview(h, belowSubview: homeButton); homeHint = h
        DispatchQueue.main.asyncAfter(deadline: .now() + 10) { [weak self] in self?.hideHomeHint() }
    }
    private func hideHomeHint() {
        guard let h = homeHint else { return }
        homeHint = nil
        UIView.animate(withDuration: 0.3) { h.alpha = 0 } completion: { _ in h.removeFromSuperview() }
    }

    func openMenu(pad: Bool = false) {
        guard menuHost == nil, session != nil, !quitting, presentedViewController == nil else { return }
        releaseInput()
        hideHomeHint()
        if keyboardUp { setKeyboard(false) }
        session?.setPaused(true)
        model.confirmQuit = false; model.focus = 0; model.padNav = pad
        let h = UIHostingController(rootView: GameMenu(model: model))
        h.view.backgroundColor = .clear; h.view.frame = view.bounds; h.view.alpha = 0
        addChild(h); view.addSubview(h.view); h.didMove(toParent: self)
        menuHost = h
        UIView.animate(withDuration: 0.18) { h.view.alpha = 1 }
    }
    private func closeMenu() {
        guard let h = menuHost else { return }
        menuHost = nil
        h.willMove(toParent: nil); h.view.removeFromSuperview(); h.removeFromParent()
        swallowPad = true
        if !quitting { session?.setPaused(false); surface.wake() }
        becomeFirstResponder()
    }

    private func action(_ a: String) {
        switch a {
        case "resume": closeMenu()
        case "keyboard": closeMenu(); setKeyboard(true)
        case "shot": screenshot()
        case "hud": store.hud.toggle(); model.hud = store.hud; hud.isHidden = !store.hud
        case "controls": setControls(!surface.controlsVisible)
        case "tilt":
            store[game.id].tilt.toggle(); model.tilt = store[game.id].tilt
            surface.steerOverride = steerChoice; surface.rebuild()
            updateTilt()
        case "look": surface.scale = store.size; surface.opacity = store.opacity; surface.fadeChrome = store.fadeChrome
        case "quit": quit()
        default:
            if a.hasPrefix("frame:") {
                let f = String(a.dropFirst(6))
                model.frame = f; store[game.id].frame = f; surface.frameOverride = Frame(rawValue: f)
            }
            if a.hasPrefix("up:") {
                let u = String(a.dropFirst(3))
                model.upscale = u; store[game.id].upscale = u; session?.setUpscale(u)
                if u == "ai" {
                    DispatchQueue.main.asyncAfter(deadline: .now() + 1.0) { [weak self] in
                        guard let self, let st = session?.state(), st.ai == 0 else { return }
                        model.upscale = st.upscale; store[game.id].upscale = st.upscale
                        toast("AI upscaler unavailable")
                    }
                }
            }
        }
    }

    private func quit() {
        guard !quitting else { return }
        quitting = true
        closeMenu()
        let cover = UIView(frame: view.bounds); cover.backgroundColor = UIColor(white: 0, alpha: 0.7)
        let spin = UIActivityIndicatorView(style: .large); spin.color = .white; spin.center = cover.center; spin.startAnimating()
        cover.addSubview(spin); view.addSubview(cover)
        session?.quit()
        DispatchQueue.main.asyncAfter(deadline: .now() + 5) { [weak self] in
            guard let self, session?.running == true else { return }
            // The guest is stuck outside its event pump. Leave it behind; its runtime copy is never reused.
            session?.setBackground(true)
            ended("")
        }
    }

    private var shotDir: URL { saves == nil ? Paths.shots : Paths.bench }
    private func shotList() -> Set<String> { Set((try? FileManager.default.contentsOfDirectory(atPath: shotDir.path)) ?? []) }
    private func screenshot() {
        guard let session else { return }
        guard lastFrames > 0 else { toast("Nothing to capture yet"); return }
        let before = shotList()
        session.screenshot()
        func check(_ n: Int) {
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.15) { [weak self] in
                guard let self else { return }
                if let f = shotList().subtracting(before).first {
                    DispatchQueue.main.asyncAfter(deadline: .now() + 0.2) {
                        if let img = UIImage(contentsOfFile: self.shotDir.appendingPathComponent(f).path), !TestEnv.mute {
                            UIImageWriteToSavedPhotosAlbum(img, nil, nil, nil)
                        }
                        self.toast("Screenshot saved")
                    }
                } else if n > 0 { check(n - 1) } else { toast("Screenshot saved") }
            }
        }
        check(15)
    }

    private func ask(_ title: String, _ text: String, _ type: Int, _ reply: @escaping (Int) -> Void) {
        let bs: [(String, Int)]
        switch type {
        case 1: bs = [("OK", 1), ("Cancel", 2)]
        case 2: bs = [("Abort", 3), ("Retry", 4), ("Ignore", 5)]
        case 3: bs = [("Yes", 6), ("No", 7), ("Cancel", 2)]
        case 4: bs = [("Yes", 6), ("No", 7)]
        case 5: bs = [("Retry", 4), ("Cancel", 2)]
        case 6: bs = [("Cancel", 2), ("Try Again", 10), ("Continue", 11)]
        default: bs = [("OK", 1)]
        }
        if script != nil { reply(bs[0].1); return }  // automated runs must not block
        releaseInput()
        if menuHost != nil { closeMenu() }
        let a = UIAlertController(title: title.isEmpty ? game.title : title, message: text, preferredStyle: .alert)
        for (t, r) in bs { a.addAction(UIAlertAction(title: t, style: .default) { _ in reply(r) }) }
        // A game dialog covers the Home button, so offer the way out here too.
        if !layout.kids { a.addAction(UIAlertAction(title: "Quit to library", style: .destructive) { [weak self] _ in self?.quit() }) }
        present(a, animated: true)
    }

    // MARK: gamepad

    private var gamepad: GCExtendedGamepad? {
        GCController.current?.extendedGamepad ?? GCController.controllers().compactMap(\.extendedGamepad).first
    }
    private func attachPads() {
        for c in GCController.controllers() {
            guard let h = c.extendedGamepad?.buttonHome else { continue }
            h.preferredSystemGestureState = .disabled
            h.pressedChangedHandler = { [weak self] _, _, p in
                guard p else { return }
                DispatchQueue.main.async { guard let self else { return }; if self.menuHost != nil { self.closeMenu() } else { self.openMenu(pad: true) } }
            }
        }
    }
    private func pollPad() {
        guard let g = gamepad, let input else { return }
        let b: [GCControllerButtonInput?] = [g.buttonA, g.buttonB, g.buttonX, g.buttonY, g.leftShoulder, g.rightShoulder, g.buttonOptions,
                                             g.buttonMenu, g.dpad.up, g.dpad.down, g.dpad.left, g.dpad.right, g.leftTrigger, g.rightTrigger]
        var bits: UInt32 = 0
        for (i, x) in b.enumerated() where x?.isPressed == true { bits |= 1 << i }
        let x = Double(g.leftThumbstick.xAxis.value), y = -Double(g.leftThumbstick.yAxis.value)
        var nav = bits
        if y < -0.6 { nav |= 1 << 8 }; if y > 0.6 { nav |= 1 << 9 }; if x < -0.6 { nav |= 1 << 10 }; if x > 0.6 { nav |= 1 << 11 }
        let pressed = nav & ~lastPadBits
        lastPadBits = nav
        let combo = homeCombo.check(bits, pressed: pressed, hasBack: g.buttonOptions != nil)
        if menuHost != nil {
            if pressed != 0 { model.padNav = true; GameMenu.navigate(model, pressed) }
            return
        }
        if combo { openMenu(pad: true); return }
        if swallowPad { if bits != 0 { return }; swallowPad = false }
        if pressed != 0 { hideControls("Controller in use") }
        if layout.kind == .mouse {
            // Left stick moves the pointer, triggers click.
            if abs(x) > 0.15 || abs(y) > 0.15 { input.moveBy(x * abs(x) * 9, y * abs(y) * 9) }
            let ch = bits ^ padMouse; padMouse = bits
            if ch & (1 << 13) != 0 { input.mouse(0, bits & (1 << 13) != 0, immediate: true) }
            if ch & (1 << 12) != 0 { input.mouse(1, bits & (1 << 12) != 0, immediate: true) }
            input.hardwarePad(on: true, x: 0, y: 0, bits: bits & 0x0FFF)
        } else if !layout.padMap.isEmpty {
            var out = bits & 0xF80
            for i in [0, 1, 2, 3, 4, 5, 6, 12, 13] where bits & (1 << i) != 0 { if let t = layout.padMap[i] { out |= 1 << t } }
            input.hardwarePad(on: true, x: x, y: y, bits: out)
        } else { input.hardwarePad(on: true, x: x, y: y, bits: bits) }
    }

    // MARK: tilt

    private func updateTilt() {
        let want = surface.steerOverride == .tilt && !surface.inMenu && surface.controlsVisible && session != nil
        if want && motion == nil {
            let m = CMMotionManager()
            guard m.isDeviceMotionAvailable else { return }
            m.deviceMotionUpdateInterval = 1.0 / 60; m.startDeviceMotionUpdates(); motion = m
        } else if !want, let m = motion {
            m.stopDeviceMotionUpdates(); motion = nil; input?.stick(0, 0)
        }
    }
    private func pollTilt() {
        guard let g = motion?.deviceMotion?.gravity, let input, menuHost == nil else { return }
        // Gravity in screen space (right, down).
        let gx: Double, gy: Double
        switch view.window?.windowScene?.effectiveGeometry.interfaceOrientation ?? .landscapeRight {
        case .landscapeRight: (gx, gy) = (-g.y, -g.x)
        case .landscapeLeft: (gx, gy) = (g.y, g.x)
        case .portraitUpsideDown: (gx, gy) = (-g.x, g.y)
        default: (gx, gy) = (g.x, -g.y)
        }
        let angle = atan2(gx, max(gy, 0.25)) * 180 / .pi
        let mag = min(1, max(0, (abs(angle) - 3) / 22))
        let v = angle < 0 ? -mag : mag
        surface.showTilt(v)
        input.steer(v)
    }

    // MARK: pointer

    @objc private func hover(_ r: UIHoverGestureRecognizer) {
        guard menuHost == nil, r.state == .began || r.state == .changed else { return }
        surface.pointerMove(r.location(in: surface))
    }
    @objc private func scrolled(_ r: UIPanGestureRecognizer) {
        guard menuHost == nil else { return }
        if r.state == .began { scrollAcc = 0 }
        scrollAcc += r.translation(in: view).y / 24
        r.setTranslation(.zero, in: view)
        let n = Int(scrollAcc)
        if n != 0 { scrollAcc -= CGFloat(n); input?.wheel(Double(n)) }
    }
    func pointerInteraction(_ i: UIPointerInteraction, styleFor region: UIPointerRegion) -> UIPointerStyle? {
        guestCursor ? nil : .hidden()
    }

    // MARK: hardware keyboard

    private static func mac(_ u: Int) -> Int? {
        let letters = [0x00, 0x0B, 0x08, 0x02, 0x0E, 0x03, 0x05, 0x04, 0x22, 0x26, 0x28, 0x25, 0x2E,
                       0x2D, 0x1F, 0x23, 0x0C, 0x0F, 0x01, 0x11, 0x20, 0x09, 0x0D, 0x07, 0x10, 0x06]
        let rest = [0x12, 0x13, 0x14, 0x15, 0x17, 0x16, 0x1A, 0x1C, 0x19, 0x1D,
                    0x24, 0x35, 0x33, 0x30, 0x31, 0x1B, 0x18, 0x21, 0x1E, 0x2A, 0x2A, 0x29, 0x27, 0x32, 0x2B, 0x2F, 0x2C, 0x39,
                    0x7A, 0x78, 0x63, 0x76, 0x60, 0x61, 0x62, 0x64, 0x65, 0x6D, 0x67, 0x6F,
                    0x69, 0x6B, 0x71, 0x72, 0x73, 0x74, 0x75, 0x77, 0x79, 0x7C, 0x7B, 0x7D, 0x7E,
                    0x47, 0x4B, 0x43, 0x4E, 0x45, 0x4C, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5B, 0x5C, 0x52, 0x41, 0x0A]
        if (4..<30).contains(u) { return letters[u - 4] }
        if (30..<(30 + rest.count)).contains(u) { return rest[u - 30] }
        return [0xE0: 0x3B, 0xE1: 0x38, 0xE2: 0x3A, 0xE4: 0x3E, 0xE5: 0x3C, 0xE6: 0x3D][u]
    }

    private func hw(_ ps: Set<UIPress>, _ down: Bool) -> Bool {
        guard let session else { return false }
        var any = false
        for p in ps {
            guard let k = p.key else { continue }
            let code = k.keyCode.rawValue
            if k.modifierFlags.contains(.command) {
                // iPadOS keeps ⌘M and ⌘. for itself on newer releases, so ⌘P is the advertised shortcut.
                if down && [.keyboardP, .keyboardM, .keyboardPeriod].contains(k.keyCode) {
                    if menuHost != nil { closeMenu() } else { openMenu() }
                    any = true
                }
                if down { continue }
            }
            if menuHost != nil {
                if down {
                    any = true
                    switch k.keyCode {
                    case .keyboardEscape: if model.confirmQuit { model.confirmQuit = false } else { closeMenu() }
                    case .keyboardReturnOrEnter: GameMenu.navigate(model, 1)
                    case .keyboardUpArrow: model.padNav = true; GameMenu.navigate(model, 1 << 8)
                    case .keyboardDownArrow: model.padNav = true; GameMenu.navigate(model, 1 << 9)
                    case .keyboardLeftArrow: model.padNav = true; GameMenu.navigate(model, 1 << 10)
                    case .keyboardRightArrow: model.padNav = true; GameMenu.navigate(model, 1 << 11)
                    default: break
                    }
                }
                continue
            }
            guard let mac = GameController.mac(code) else { continue }
            let ch = Int(k.characters.unicodeScalars.first?.value ?? 0)
            if down {
                guard session.macKey(mac, down: true, repeat: false, ch: ch) else { continue }
                heldKeys[mac] = ch
                hideControls("Keyboard in use")
                if code < 0xE0 {
                    repeatTimer?.invalidate()
                    let t = Timer(fire: Date(timeIntervalSinceNow: 0.5), interval: 0.04, repeats: true) { [weak self] t in
                        MainActor.assumeIsolated {
                            guard let self, let c = self.heldKeys[mac] else { t.invalidate(); return }
                            _ = self.session?.macKey(mac, down: true, repeat: true, ch: c)
                        }
                    }
                    RunLoop.main.add(t, forMode: .common); repeatTimer = t
                }
            } else if heldKeys.removeValue(forKey: mac) != nil {
                _ = session.macKey(mac, down: false, repeat: false, ch: 0)
            }
            any = true
        }
        return any
    }
    override func pressesBegan(_ p: Set<UIPress>, with e: UIPressesEvent?) { if !hw(p, true) { super.pressesBegan(p, with: e) } }
    override func pressesEnded(_ p: Set<UIPress>, with e: UIPressesEvent?) { if !hw(p, false) { super.pressesEnded(p, with: e) } }
    override func pressesCancelled(_ p: Set<UIPress>, with e: UIPressesEvent?) { if !hw(p, false) { super.pressesCancelled(p, with: e) } }

    // MARK: on-screen keyboard

    private func setKeyboard(_ on: Bool) {
        keyboardUp = on; keyboardAt = CACurrentMediaTime(); surface.alpha = on ? 0 : 1; surface.isUserInteractionEnabled = !on
        if isFirstResponder { reloadInputViews() } else { becomeFirstResponder() }
    }
    override var inputView: UIView? { keyboardUp ? nil : noInput }
    override var inputAccessoryView: UIView? { keyboardUp ? accessory : nil }
    var hasText: Bool { true }
    var autocorrectionType: UITextAutocorrectionType { get { .no } set {} }
    var autocapitalizationType: UITextAutocapitalizationType { get { .none } set {} }
    var spellCheckingType: UITextSpellCheckingType { get { .no } set {} }
    var smartQuotesType: UITextSmartQuotesType { get { .no } set {} }
    var smartDashesType: UITextSmartDashesType { get { .no } set {} }
    var smartInsertDeleteType: UITextSmartInsertDeleteType { get { .no } set {} }
    var keyboardAppearance: UIKeyboardAppearance { get { .dark } set {} }

    private func makeAccessory() -> UIView {
        let bar = UIView(frame: CGRect(x: 0, y: 0, width: 0, height: 60))
        bar.backgroundColor = UIColor(white: 0.12, alpha: 0.95); bar.autoresizingMask = .flexibleWidth
        let row = UIStackView(); row.spacing = 8; row.translatesAutoresizingMaskIntoConstraints = false
        let keys = [("Esc", "esc"), ("Tab", "tab"), ("←", "left"), ("↑", "up"), ("↓", "down"), ("→", "right"), ("Ctrl", "ctrl"), ("Alt", "alt"),
                    ("F1", "f1"), ("F10", "f10"), ("Enter", "enter")]
        func btn(_ t: String, _ f: @escaping () -> Void) -> UIButton {
            var c = UIButton.Configuration.filled(); c.title = t; c.baseForegroundColor = .white; c.baseBackgroundColor = UIColor(white: 1, alpha: 0.14)
            c.contentInsets = NSDirectionalEdgeInsets(top: 8, leading: 12, bottom: 8, trailing: 12)
            let b = UIButton(configuration: c, primaryAction: UIAction { _ in f() })
            b.heightAnchor.constraint(equalToConstant: 44).isActive = true
            b.widthAnchor.constraint(greaterThanOrEqualToConstant: 44).isActive = true
            return b
        }
        for (t, k) in keys { row.addArrangedSubview(btn(t) { [weak self] in self?.input?.key(k, true); self?.input?.key(k, false) }) }
        if Device.phone {
            // Too many keys for one row: scroll them and keep Done in reach.
            let sc = UIScrollView(); sc.showsHorizontalScrollIndicator = false; sc.translatesAutoresizingMaskIntoConstraints = false
            let done = btn("Done") { [weak self] in self?.setKeyboard(false) }; done.translatesAutoresizingMaskIntoConstraints = false
            bar.addSubview(sc); bar.addSubview(done); sc.addSubview(row)
            let g = bar.safeAreaLayoutGuide
            NSLayoutConstraint.activate([
                sc.leadingAnchor.constraint(equalTo: g.leadingAnchor, constant: 6), sc.trailingAnchor.constraint(equalTo: done.leadingAnchor, constant: -8),
                sc.topAnchor.constraint(equalTo: bar.topAnchor), sc.bottomAnchor.constraint(equalTo: bar.bottomAnchor),
                row.leadingAnchor.constraint(equalTo: sc.contentLayoutGuide.leadingAnchor), row.trailingAnchor.constraint(equalTo: sc.contentLayoutGuide.trailingAnchor),
                row.topAnchor.constraint(equalTo: sc.contentLayoutGuide.topAnchor), row.bottomAnchor.constraint(equalTo: sc.contentLayoutGuide.bottomAnchor),
                row.heightAnchor.constraint(equalTo: sc.frameLayoutGuide.heightAnchor),
                done.trailingAnchor.constraint(equalTo: g.trailingAnchor, constant: -6), done.centerYAnchor.constraint(equalTo: bar.centerYAnchor)])
            return bar
        }
        row.addArrangedSubview(UIView())
        row.addArrangedSubview(btn("Done") { [weak self] in self?.setKeyboard(false) })
        bar.addSubview(row)
        NSLayoutConstraint.activate([row.leadingAnchor.constraint(equalTo: bar.leadingAnchor, constant: 10), row.trailingAnchor.constraint(equalTo: bar.trailingAnchor, constant: -10),
                                     row.centerYAnchor.constraint(equalTo: bar.centerYAnchor)])
        return bar
    }

    private var typeAt = 0.0
    private func tapKey(vk: Int, dik: Int, ch: Int, shift: Bool = false) {
        guard let s = session else { return }
        let now = CACurrentMediaTime(), at = max(now, typeAt)
        typeAt = at + 0.09
        DispatchQueue.main.asyncAfter(deadline: .now() + (at - now)) {
            if shift { s.vk(0xA0, dik: 0x2A, ch: 0, down: true) }
            s.vk(vk, dik: dik, ch: ch, down: true)
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + (at - now) + 0.05) {
            s.vk(vk, dik: dik, ch: 0, down: false)
            if shift { s.vk(0xA0, dik: 0x2A, ch: 0, down: false) }
        }
    }
    func insertText(_ text: String) {
        for u in text.unicodeScalars {
            let c = Int(u.value)
            if c == 10 || c == 13 { tapKey(vk: 13, dik: 0x1C, ch: 13); continue }
            guard c < 256 else { continue }
            let (vk, dik, sh) = KeyTable.lookup(Character(u))
            tapKey(vk: vk, dik: dik, ch: c, shift: sh)
        }
    }
    func deleteBackward() { tapKey(vk: 8, dik: 0x0E, ch: 8) }

    // MARK: automated UI checks

    /// W98_CAPTURE=1: a script "shot cap-<name>" freezes the guest until the harness has grabbed the screen.
    private func watchCapture() {
        let dir = shotDir
        func poll() {
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.2) { [weak self] in
                guard let self, session?.running == true else { return }
                let names = (try? FileManager.default.contentsOfDirectory(atPath: dir.path)) ?? []
                guard let f = names.first(where: { $0.hasPrefix("cap-") && $0.hasSuffix(".png") }) else { poll(); return }
                let name = String(f.dropFirst(4).dropLast(4))
                let ready = dir.appendingPathComponent("ready")
                session?.setPaused(true)
                captureHook(name)
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.6) {
                    try? FileManager.default.removeItem(at: dir.appendingPathComponent(f))
                    try? name.write(to: ready, atomically: true, encoding: .utf8)
                    func wait() {
                        DispatchQueue.main.asyncAfter(deadline: .now() + 0.1) { [weak self] in
                            if FileManager.default.fileExists(atPath: ready.path) { wait(); return }
                            self?.session?.setPaused(false); poll()
                        }
                    }
                    wait()
                }
            }
        }
        poll()
    }
    private func captureHook(_ name: String) {
        // Scripted runs bypass the on-screen controls, so put the overlay in the state a player would see.
        let st = session!.state()
        let t = layout.triggers.indices.contains(st.scene) ? layout.triggers[st.scene].1 : "-"
        fputs("w98ui: capture \(name) trigger=\(t)\n", stderr)
        if name.hasSuffix("-menu") { if layout.startInMenu || layout.hasAuto { surface.show(menu: true) } }
        else if name.hasSuffix("-keypad") { surface.openKeypad() }
        else if name.hasSuffix("-faded") { surface.show(menu: false, scene: layout.scenes[0].id); surface.fadeNow() }
        else if name.hasSuffix("-play") || name.hasSuffix("-tray") {
            surface.show(menu: false, scene: t == "menu" || t == "play" || t == "-" ? layout.scenes[0].id : t)
            if name.hasSuffix("-tray") { surface.openTray() }
        }
    }

    /// W98_UI="5:menu;8:shot;..." drives the in-game UI during automated runs.
    private func runTestUI(_ spec: String) {
        for item in spec.split(separator: ";") {
            let p = item.split(separator: ":", maxSplits: 1).map(String.init)
            guard p.count == 2, let t = Double(p[0]) else { continue }
            DispatchQueue.main.asyncAfter(deadline: .now() + t) { [weak self] in
                guard let self, session?.running == true else { return }
                switch p[1] {
                case "menu": openMenu()
                case "home": homeButton.sendActions(for: .touchUpInside)
                case "askquit": model.confirmQuit = true
                case "play": surface.show(menu: false)
                case "hide": hideControls("Controller in use")
                case "multi":
                    // Steer right and hold the first face button at the same time.
                    surface.show(menu: false)
                    let c = surface.steerPoint
                    surface.began(1, c); surface.moved(1, CGPoint(x: c.x + 70, y: c.y))
                    if let f = surface.firstFace { surface.began(2, f) }
                    fputs("w98ui: multi dirs=\(input?.activeDirs ?? 0) held=\(surface.heldCount)\n", stderr)
                case "release": surface.ended(1, .zero, cancelled: false); surface.ended(2, .zero, cancelled: false)
                case "state":
                    fputs("w98ui: paused=\(session!.state().paused) frames=\(session!.state().frames) menu=\(surface.inMenu) scene=\(surface.scene.id)\n", stderr)
                default:
                    // down:<id>:<x>,<y>  move:<id>:<x>,<y>  up:<id>  in guest pixels, or press:<label>
                    let f = p[1].split(separator: ":").map(String.init)
                    if f.count == 3, ["down", "move"].contains(f[0]) {
                        let v = f[2].split(separator: ",").compactMap { Double($0) }, r = surface.imageRect
                        let pt = CGPoint(x: r.minX + v[0] / input!.guestW * r.width, y: r.minY + v[1] / input!.guestH * r.height)
                        if f[0] == "down" { surface.began(f[1], pt) } else { surface.moved(f[1], pt) }
                    } else if f.count == 3, ["grab", "slide"].contains(f[0]), let pt = surface.point(of: f[2]) {
                        // grab:<id>:<label>  slide:<id>:<label>
                        if f[0] == "grab" { surface.began(f[1], pt) } else { surface.moved(f[1], pt) }
                    } else if f.count == 2 && f[0] == "lift" { surface.ended(f[1], .zero, cancelled: false) }
                    else if f.count == 2 && f[0] == "press", let pt = surface.point(of: f[1]) {
                        surface.began(9, pt)
                        DispatchQueue.main.asyncAfter(deadline: .now() + 0.15) { self.surface.ended(9, pt, cancelled: false) }
                    } else { action(p[1]) }
                }
            }
        }
    }
}


final class PaddedLabel: UILabel {
    override func drawText(in r: CGRect) { super.drawText(in: r.insetBy(dx: 16, dy: 8)) }
    override func sizeThatFits(_ s: CGSize) -> CGSize { let z = super.sizeThatFits(s); return CGSize(width: z.width + 32, height: z.height + 16) }
}

enum KeyTable {
    private static var table: [Character: (Int, Int, Bool)] = {
        var t: [Character: (Int, Int, Bool)] = [:]
        func row(_ s: String, _ shifted: String, _ dik: Int, _ vks: [Int]? = nil) {
            for (i, (c, u)) in zip(s, shifted).enumerated() {
                let vk = vks?[i] ?? Int(u.asciiValue!)
                t[c] = (vk, dik + i, false); t[u] = (vk, dik + i, true)
            }
        }
        row("1234567890-=", "!@#$%^&*()_+", 0x02, [49, 50, 51, 52, 53, 54, 55, 56, 57, 48, 0xBD, 0xBB])
        row("qwertyuiop", "QWERTYUIOP", 0x10); row("asdfghjkl", "ASDFGHJKL", 0x1E); row("zxcvbnm", "ZXCVBNM", 0x2C)
        row("[]", "{}", 0x1A, [0xDB, 0xDD])
        for (i, (c, u)) in zip(";'`,./\\", ":\"~<>?|").enumerated() {
            let vk = [0xBA, 0xDE, 0xC0, 0xBC, 0xBE, 0xBF, 0xDC][i], dik = [0x27, 0x28, 0x29, 0x33, 0x34, 0x35, 0x2B][i]
            t[c] = (vk, dik, false); t[u] = (vk, dik, true)
        }
        t[" "] = (32, 0x39, false)
        return t
    }()
    static func lookup(_ c: Character) -> (Int, Int, Bool) { table[c] ?? (0xE7, 0x39, false) }
}

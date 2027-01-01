import Foundation
import QuartzCore

/// Merges input from touch, tilt, keyboard and gamepad and paces it so that games polling
/// once per frame never miss a short press.
@MainActor
final class Input {
    let session: WSession
    let joystick: Bool
    var dpadToo = false
    var dirs = ["up", "down", "left", "right"]
    var clickHold = 0.09
    var onRightToggle: ((Bool) -> Void)?
    var onKeyboard: (() -> Void)?
    var rightMode = false { didSet { onRightToggle?(rightMode) } }
    var trace = TestEnv.env["W98_TRACEINPUT"] != nil

    private var held: [String: Int] = [:]
    private var downAt: [String: Double] = [:]
    private var pendingUp: Set<String> = []
    private var touchBits: UInt32 = 0
    private var touchX = 0.0, touchY = 0.0
    private var dirBits: UInt32 = 0
    private var hw = (on: false, x: 0.0, y: 0.0, bits: UInt32(0))
    private var lastPad: (Bool, Double, Double, UInt32) = (false, 0, 0, 0)
    private var turbo: [String: Timer] = [:]
    private var latched: Set<String> = []
    private var analog = 0.0, phase = 0.0, analogOn = false

    private(set) var mx = 0.5, my = 0.5
    var guestW = 640.0, guestH = 480.0
    private var ax = 0.0, ay = 0.0
    private var movedAt = 0.0
    private var btnAt = [0.0, 0.0, 0.0]
    private var btnDown = [false, false, false]
    private var queueEnd = 0.0
    private var generation = 0

    init(_ s: WSession, joystick: Bool) { session = s; self.joystick = joystick; lastPad.0 = joystick }

    private var now: Double { CACurrentMediaTime() }
    private func log(_ s: @autoclosure () -> String) { if trace { fputs("input: \(s())\n", stderr) } }

    // MARK: buttons

    /// Returns the latched state for latching buttons.
    @discardableResult
    func press(_ b: TouchButton, _ down: Bool) -> Bool {
        if down {
            if b.pauses { pauseCruise(true) }
            b.holds.forEach { send($0, true) }
        }
        let r = act(b, down)
        if !down {
            b.holds.forEach { send($0, false) }
            if b.pauses { pauseCruise(false) }
        }
        return r
    }

    // MARK: cruise

    var cruise: [Action] = [] { didSet { if cruise != oldValue { applyCruise(false) } } }
    private var cruising = false, cruiseHeld = false, cruisePauses = 0
    func setCruise(_ on: Bool) { cruising = on; applyCruise(on && cruisePauses == 0) }
    private func pauseCruise(_ on: Bool) {
        cruisePauses = max(0, cruisePauses + (on ? 1 : -1))
        applyCruise(cruising && cruisePauses == 0)
    }
    private var cruiseKeys: [Action] = []
    private func applyCruise(_ on: Bool) {
        guard on != cruiseHeld else { return }
        cruiseHeld = on
        if on { cruiseKeys = cruise }
        cruiseKeys.forEach { send($0, on) }
    }

    private func act(_ b: TouchButton, _ down: Bool) -> Bool {
        let id = b.label + b.describe
        switch b.mode {
        case .once:
            if down { b.actions.forEach { send($0, true) }; b.actions.reversed().forEach { send($0, false) } }
        case .sequence:
            guard down else { return false }
            for (i, a) in b.actions.enumerated() {
                after(Double(i) * 0.16) { [weak self] in self?.send(a, true) }
                after(Double(i) * 0.16 + 0.08) { [weak self] in self?.send(a, false) }
            }
        case .hold:
            if down { b.actions.forEach { send($0, true) } }
            else if b.actions.count > 1 && b.actions.contains(where: { if case .mouse = $0 { true } else { false } }) {
                // Keep the modifier down until the paced click has gone through.
                for a in b.actions.reversed() { if case .mouse = a { send(a, false) } else { after(clickHold + 0.25) { [weak self] in self?.send(a, false) } } }
            } else { b.actions.reversed().forEach { send($0, false) } }
        case .double:
            guard down else { return false }
            for (i, t) in [0.0, 0.09, 0.18, 0.27].enumerated() { after(t) { [weak self] in b.actions.forEach { self?.send($0, i % 2 == 0) } } }
        case .turbo:
            turbo.removeValue(forKey: id)?.invalidate()
            if down {
                var on = true
                b.actions.forEach { send($0, true) }
                let t = Timer(timeInterval: b.period / 2, repeats: true) { [weak self] _ in
                    MainActor.assumeIsolated { on.toggle(); b.actions.forEach { self?.send($0, on) } }
                }
                RunLoop.main.add(t, forMode: .common); turbo[id] = t
            } else { b.actions.forEach { send($0, false) } }
        case .latch:
            if down {
                let on = !latched.contains(id)
                if on { latched.insert(id) } else { latched.remove(id) }
                b.actions.forEach { send($0, on) }
            }
            return latched.contains(id)
        }
        return false
    }
    func tap(_ a: Action) { send(a, true); send(a, false) }

    func send(_ b: Action, _ down: Bool) {
        switch b {
        case .key(let k): key(k, down)
        case .pad(let bit):
            hold("@\(bit)", down) { [weak self] d in
                guard let self else { return }
                log("pad \(bit) \(d ? "down" : "up")")
                if d { touchBits |= 1 << bit } else { touchBits &= ~(1 << bit) }
                pushPad()
            }
        case .mouse(let m): mouse(m, down)
        case .rightToggle: if down { rightMode.toggle() }
        case .keyboard: if !down { onKeyboard?() }
        case .hover(let x, let y): if down { move(x, y) }
        case .cruise, .keypad: break  // handled by the surface
        }
    }

    func key(_ k: String, _ down: Bool) { hold(k, down) { [weak self] d in self?.log("key \(k) \(d ? "down" : "up")"); self?.session.key(k, down: d) } }

    private func hold(_ id: String, _ down: Bool, _ send: @escaping (Bool) -> Void) {
        let n = held[id, default: 0]
        if down {
            held[id] = n + 1
            guard n == 0 else { return }
            if pendingUp.remove(id) != nil { downAt[id] = now; return }
            downAt[id] = now; send(true)
        } else {
            guard n > 0 else { return }
            held[id] = n - 1
            guard n == 1 else { return }
            let wait = 0.07 - (now - downAt[id, default: 0])
            if wait <= 0 { send(false); return }
            pendingUp.insert(id)
            after(wait) { [weak self] in
                guard let self, pendingUp.remove(id) != nil else { return }
                send(false)
            }
        }
    }
    private func after(_ t: Double, _ f: @escaping () -> Void) {
        if t <= 0 { f(); return }
        let g = generation
        DispatchQueue.main.asyncAfter(deadline: .now() + t) { [weak self] in if self?.generation == g { f() } }
    }

    // MARK: stick

    /// x, y in -1...1, down positive.
    func stick(_ x: Double, _ y: Double, threshold: Double = 0.38) {
        analog = 0; analogOn = false
        if joystick {
            touchX = x; touchY = y
            // Also report the d-pad so games reading the POV hat respond.
            var b: UInt32 = 0
            if y < -0.5 { b |= 1 << 8 }; if y > 0.5 { b |= 1 << 9 }; if x < -0.5 { b |= 1 << 10 }; if x > 0.5 { b |= 1 << 11 }
            dirBits = dpadToo ? b : 0
            pushPad()
        } else {
            directions(up: y < -threshold, down: y > threshold, left: x < -threshold, right: x > threshold)
        }
    }
    /// Menu navigation always uses the arrow keys unless the game is driven by its joystick.
    func menuDir(_ x: Double, _ y: Double) {
        if joystick { stick(x, y) } else { directions(up: y < 0, down: y > 0, left: x < 0, right: x > 0, names: ["up", "down", "left", "right"]) }
    }
    func directions(up: Bool = false, down: Bool = false, left: Bool = false, right: Bool = false, names: [String]? = nil) {
        let names = names ?? dirs
        for (i, on) in [up, down, left, right].enumerated() {
            let bit: UInt32 = 1 << (8 + i)
            if on != (dirBits & bit != 0) {
                dirBits ^= bit
                if on { dirNames[i] = names[i] }
                key(dirNames[i], on)
            }
        }
    }
    private var dirNames = ["up", "down", "left", "right"]
    var activeDirs: UInt32 { dirBits >> 8 }

    /// Analog steering for keyboard games: partial deflection pulses the arrow key.
    func steer(_ v: Double) {
        if joystick { stick(v, 0); return }
        if (v < 0) != (analog < 0) || analog == 0 { phase = 0 }
        analog = v
        if v == 0 { analogOn = false; directions() }
    }
    /// A second analog channel for turning, independent of the stick.
    var lookKeys: [String] = []
    private var look = 0.0, lookPhase = 0.0, lookDown = ""
    func turn(_ v: Double) {
        guard lookKeys.count == 2 else { return }
        if (v < 0) != (look < 0) || look == 0 { lookPhase = 0 }
        look = v
        if v == 0 { setLook("") }
    }
    private func setLook(_ k: String) {
        guard k != lookDown else { return }
        if !lookDown.isEmpty { session.key(lookDown, down: false) }
        if !k.isEmpty { session.key(k, down: true) }
        if trace && (k.isEmpty) != lookDown.isEmpty { log("look \(k.isEmpty ? "off" : k)") }
        lookDown = k
    }
    func tick(_ dt: Double) {
        if look != 0 {
            let m = abs(look)
            lookPhase += dt / 0.12; if lookPhase >= 1 { lookPhase -= 1 }
            setLook(m > 0.85 || lookPhase < max(m, 0.2) ? lookKeys[look < 0 ? 0 : 1] : "")
        }
        guard analog != 0 else { return }
        let m = abs(analog)
        // 120 ms period keeps each pulse long enough for games that poll at 20-30 Hz.
        phase += dt / 0.12; if phase >= 1 { phase -= 1 }
        let on = m > 0.85 || phase < max(m, 0.25)
        if on != analogOn || (on && dirBits == 0) {
            analogOn = on
            for (i, want) in [(2, on && analog < 0), (3, on && analog > 0)] {
                let bit: UInt32 = 1 << (8 + i)
                if want != (dirBits & bit != 0) { dirBits ^= bit; dirNames[i] = dirs[i]; session.key(dirs[i], down: want) }
            }
        }
    }

    func hardwarePad(on: Bool, x: Double, y: Double, bits: UInt32) { hw = (on, x, y, bits); pushPad() }

    private func pushPad() {
        let on = joystick || hw.on
        let useTouch = abs(touchX) + abs(touchY) > abs(hw.x) + abs(hw.y)
        let p = (on, useTouch ? touchX : hw.x, useTouch ? touchY : hw.y, hw.bits | touchBits | (joystick ? dirBits : 0))
        if p == lastPad { return }
        lastPad = p
        session.pad(p.0, x: p.1, y: p.2, buttons: p.3)
    }

    // MARK: mouse

    func warped(_ x: Double, _ y: Double) { mx = min(max(x, 0), 1); my = min(max(y, 0), 1) }

    func move(_ x: Double, _ y: Double, relative: Bool = true) {
        let nx = min(max(x, 0), 1), ny = min(max(y, 0), 1)
        var dx = 0.0, dy = 0.0
        if relative {
            ax += (nx - mx) * guestW; ay += (ny - my) * guestH
            dx = ax.rounded(.towardZero); dy = ay.rounded(.towardZero); ax -= dx; ay -= dy
        }
        if abs(nx - mx) * guestW > 3 || abs(ny - my) * guestH > 3 { movedAt = max(now, queueEnd) }
        mx = nx; my = ny
        later(0) { $0.pointX(nx, y: ny, dx: dx, dy: dy) }
    }
    func moveBy(_ dx: Double, _ dy: Double) {
        ax += dx; ay += dy
        let ix = ax.rounded(.towardZero), iy = ay.rounded(.towardZero); ax -= ix; ay -= iy
        mx = min(max(mx + dx / guestW, 0), 1); my = min(max(my + dy / guestH, 0), 1)
        let (x, y) = (mx, my)
        later(0) { $0.moveX(x, y: y, dx: ix, dy: iy) }
    }
    func isDown(_ b: Int) -> Bool { btnDown[b] }
    func mouse(_ b: Int, _ down: Bool, immediate: Bool = false) {
        guard btnDown[b] != down else { return }
        btnDown[b] = down
        log("mouse \(b) \(down ? "down" : "up") at \(Int(mx * guestW)),\(Int(my * guestH))")
        var at = max(now, queueEnd)
        if !immediate { at = down ? max(at, movedAt + 0.05, btnAt[b] + 0.04) : max(at, btnAt[b] + clickHold) }
        btnAt[b] = at
        later(at) { $0.button(b, down: down) }
    }
    func click(_ b: Int) { mouse(b, true); mouse(b, false) }
    func wheel(_ n: Double) { session.wheel(n) }

    /// Keeps mouse events ordered while spacing presses out.
    private func later(_ at: Double, _ f: @escaping (WSession) -> Void) {
        let t = max(at, queueEnd)
        if t <= now { f(session); return }
        queueEnd = t
        after(t - now) { [weak self] in if let self { f(session) } }
    }

    func releaseAll() {
        generation += 1; queueEnd = 0
        turbo.values.forEach { $0.invalidate() }; turbo = [:]; latched = []
        cruising = false; cruiseHeld = false; cruisePauses = 0; look = 0; lookDown = ""
        held = [:]; pendingUp = []; touchBits = 0; dirBits = 0; touchX = 0; touchY = 0; analog = 0; analogOn = false
        for b in 0..<3 where btnDown[b] || btnAt[b] > now { session.button(b, down: false) }
        btnDown = [false, false, false]
        hw.bits = 0; hw.x = 0; hw.y = 0
        pushPad()
        session.releaseAll()
    }
}

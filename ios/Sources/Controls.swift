import Foundation
import CoreGraphics

enum ControlKind: String {
    case race, action, soccer, flight, mouse
    var label: String {
        switch self { case .race: "Racing"; case .action: "Action"; case .soccer: "Sports"; case .flight: "Flight"; case .mouse: "Mouse" }
    }
    var icon: String {
        switch self {
        case .race: "steeringwheel"; case .action: "figure.run"; case .soccer: "soccerball"
        case .flight: "airplane"; case .mouse: "computermouse"
        }
    }
}

/// One input a button can send.
enum Action: Equatable {
    case key(String)
    case pad(Int)       // bit in the virtual joystick
    case mouse(Int)
    case rightToggle
    case keyboard
    case hover(Double, Double)   // move the pointer there without clicking
    case cruise                  // toggles the scene's cruise
    case keypad

    static let padNames: [String: Int] = ["@a": 0, "@b": 1, "@x": 2, "@y": 3, "@lb": 4, "@rb": 5, "@back": 6, "@start": 7,
                                          "@up": 8, "@down": 9, "@left": 10, "@right": 11, "@lt": 12, "@rt": 13]
    /// Joystick buttons 1...10 as the guest numbers them.
    static func joyBit(_ n: Int) -> Int { n <= 8 ? n - 1 : n + 3 }

    init?(_ raw: String) {
        let k = raw.trimmingCharacters(in: .whitespaces).lowercased()
        switch k {
        case "": return nil
        case "@rclick": self = .rightToggle
        case "@click", "@lclick", "@mouse1": self = .mouse(0)
        case "@mouse2": self = .mouse(1)
        case "@kbd": self = .keyboard
        case "@cruise": self = .cruise
        case "@keys": self = .keypad
        default:
            if let b = Action.padNames[k] { self = .pad(b) }
            else if k.hasPrefix("@j"), let n = Int(k.dropFirst(k.hasPrefix("@joy") ? 4 : 2)), (1...10).contains(n) { self = .pad(Action.joyBit(n)) }
            else if k.hasPrefix("@hover") {
                let v = k.dropFirst(6).split(separator: "/").compactMap { Double($0) }
                guard v.count == 2 else { return nil }
                self = .hover(v[0], v[1])
            }
            else if k.hasPrefix("@") { return nil }
            else { self = .key(k) }
        }
    }

    var describe: String {
        switch self {
        case .key(let k): return Action.keyName(k)
        case .pad(let b): return "Button \(b < 8 ? b + 1 : b - 3)"
        case .mouse(let b): return b == 0 ? "Left click" : "Right click"
        case .rightToggle: return "Right-click mode"
        case .keyboard: return "Keyboard"
        case .hover: return "Pointer"
        case .cruise: return "Auto toggle"
        case .keypad: return "Keypad"
        }
    }
    static func keyName(_ k: String) -> String {
        let m = ["esc": "Esc", "enter": "Enter", "space": "Space", "ctrl": "Ctrl", "rctrl": "Right Ctrl", "alt": "Alt",
                 "shift": "Shift", "rshift": "Right Shift", "up": "↑", "down": "↓", "left": "←", "right": "→", "tab": "Tab",
                 "pgup": "PgUp", "pgdn": "PgDn", "backspace": "Backspace", "home": "Home", "end": "End", "ins": "Insert", "del": "Delete",
                 "quote": "'", "comma": ",", "semicolon": ";", "backslash": "\\", "@click": "Click", "@mouse2": "Right click"]
        if let n = m[k] { return n }
        if k.hasPrefix("kp") { return "Num " + k.dropFirst(2) }
        return k.uppercased()
    }
}

struct TouchButton: Equatable {
    enum Mode { case hold, double, turbo, latch, sequence, once }
    var label: String
    var sub: String = ""
    var icon: String? = nil
    var actions: [Action]
    var mode = Mode.hold
    var size: CGFloat = 1
    var holds: [Action] = []         // kept down for as long as the button is
    var period = 0.16                // turbo
    var pauses = false               // suspends cruise while held
    var engages = false              // switches cruise on
    var fixed = false                // no sliding onto or off it

    var describe: String {
        let d = actions.map(\.describe).joined(separator: mode == .sequence ? ", " : "+")
        return mode == .double ? d + " ×2" : d
    }
    var slides: Bool { !fixed && mode != .latch && !actions.contains(.cruise) && !actions.contains(.keypad) && !actions.contains(.keyboard) }

    /// "LABEL[/sub][{sf.symbol}]:key[+key][*option...]"
    init?(_ spec: String) {
        guard let c = spec.firstIndex(of: ":") else { return nil }
        var l = spec[..<c].trimmingCharacters(in: .whitespaces)
        let k = spec[spec.index(after: c)...].trimmingCharacters(in: .whitespaces)
        let (keys, opts) = TouchButton.split(k)
        for o in opts {
            switch o {
            case "2": mode = .double
            case "r": mode = .turbo
            case "t": mode = .latch
            case "s": mode = .sequence
            case "o": mode = .once
            case "L": size = 1.25
            case "S": size = 0.8
            case "p": pauses = true
            case "c": engages = true
            case "n": fixed = true
            default:
                if o.hasPrefix("x"), let v = Double(o.dropFirst()) { size = min(max(v, 0.6), 1.6) }
                else if o.hasPrefix("r"), let v = Double(o.dropFirst()) { mode = .turbo; period = max(v, 100) / 1000 }
                else if o.hasPrefix("h=") { holds += TouchButton.keys(String(o.dropFirst(2))) }
            }
        }
        actions = TouchButton.keys(keys)
        if let a = l.firstIndex(of: "{"), let b = l.firstIndex(of: "}"), a < b {
            icon = String(l[l.index(after: a)..<b]); l.removeSubrange(a...b)
        }
        if let s = l.firstIndex(of: "/") { sub = String(l[l.index(after: s)...]); l = String(l[..<s]) }
        label = l
        if label.isEmpty || actions.isEmpty { return nil }
    }
    static func keys(_ s: String) -> [Action] { s == "+" ? [] : s.split(separator: "+").compactMap { Action(String($0)) } }
    /// Separates the actions from trailing *options.
    static func split(_ k: String) -> (String, [String]) {
        guard let st = k.dropFirst().firstIndex(of: "*") else { return (k, []) }
        return (String(k[..<st]), k[st...].split(separator: "*").map(String.init))
    }
}

enum Genre: String { case race, platform, action, soccer, flight, shooter, tactics, mouse, kids }
enum Steer: String { case stick, dpad, slider, arrows, tilt, none }
enum PointerMode: String {
    case direct    // press on touch, hold works, two-finger tap = right click
    case hold      // like direct, but a still long press = right click
    case kids      // press on touch, never a right click
    case follow    // pointer follows the finger without pressing
    case trackpad  // relative motion
    case pan       // drag moves the pointer, tap clicks (worms-style map panning)
    case off
}
enum Cluster: String { case pedals, arc }
enum MenuStyle: String { case keys, mouse, none }
enum Frame: String, CaseIterable {
    case full, rails, docked
    var label: String { switch self { case .full: "Full"; case .rails: "Rails"; case .docked: "Docked" } }
}

/// A set of controls for one situation (gameplay, or one mini-game).
struct Scene {
    var id = "play"
    var genre = Genre.action
    var steer = Steer.stick
    var pointer = PointerMode.direct
    var face: [TouchButton] = []
    var left: [TouchButton] = []     // above the steering control
    var quick: [TouchButton] = []    // always visible in the left rail
    var tray: [TouchButton] = []     // collapsible
    var back: Action? = .key("esc")
    var liftL: CGFloat = 0, liftR: CGFloat = 0   // raise a cluster above HUD, fraction of height
    var dirs: [String] = ["up", "down", "left", "right"]
    var playTouch = false            // touches on the image reach the game while playing
    var frame: Frame? = nil
    var bottom: [TouchButton] = []
    var manual: [TouchButton] = []   // face buttons while cruise is off
    var cruise: [Action] = []
    var cruiseOn = false
    var cruiseLabel = "AUTO"
    var hold: [Action] = []
    var holdFor: Set<String> = []
    var cluster: Cluster? = nil
    var slide = true, chord = false
    var reach: CGFloat? = nil
    var steerSize: CGFloat = 1
    var steerHold: [Action] = []
    var look: [String] = []

    var shape: Cluster { cluster ?? (genre == .race && !cruiseOn ? .pedals : .arc) }

    /// Applies the scene-wide hold and cruise rules to the buttons.
    mutating func finish() {
        func prep(_ b: TouchButton, face: Bool, i: Int) -> TouchButton {
            var b = b
            if !cruise.isEmpty && !b.actions.contains(.cruise) {
                let named = ["BRAKE", "REVERSE", "STOP"].contains(b.label.uppercased())
                if named || (face && i == 1 && shape == .pedals) { b.pauses = true }
            }
            if face && !hold.isEmpty && !b.pauses && b.mode != .latch && (holdFor.isEmpty || holdFor.contains(b.label.uppercased())) {
                for h in hold where !b.holds.contains(h) && !b.actions.contains(h) { b.holds.append(h) }
            }
            return b
        }
        face = face.enumerated().map { prep($1, face: true, i: $0) }
        manual = manual.enumerated().map { prep($1, face: true, i: $0) }
        left = left.map { prep($0, face: false, i: 0) }
        bottom = bottom.map { prep($0, face: false, i: 0) }
    }
}

struct ControlLayout {
    var kind: ControlKind
    var joystick: Bool
    var scenes: [Scene] = []
    var triggers: [(String, String)] = []   // path substring -> scene id, "menu" or "play"
    var menu = MenuStyle.keys
    var menuPointer = PointerMode.direct
    var menuKeys: [TouchButton] = []
    var menuOK = "enter"
    var startInMenu = true
    var backKeys = false             // Back opens the keypad for an in-game pause menu
    var backToMenu = false           // Back opens a mouse-driven game menu
    var autoPlay = false             // switch to play after the first OK in a keyboard menu
    var frame = Frame.rails
    var kids = false
    var edgeScroll = false
    var twoFingerPan = false         // two-finger drag scrolls with the arrow keys
    var clickHold = 0.09
    var padMap: [Int: Int] = [:]     // hardware pad bit -> joystick bit
    var notes: [String] = []
    var sensitivity = 1.0
    var hasAuto = false
    var resync = true                // a repeated play trigger overrides an earlier manual switch to menu controls
    var id = ""
    var keypad = true
    var passClicks = false           // taps between the controls reach the game during play

    var main: Scene { scenes.first { $0.steer != .none || !$0.face.isEmpty } ?? scenes[0] }
    var hasControls: Bool { scenes.contains { $0.steer != .none || !$0.face.isEmpty } }
    func scene(_ id: String) -> Scene? { scenes.first { $0.id == id } }

    /// Keys from the game's touch=/touch2= lines, by upper-cased label. "$LABEL" in a layout refers to them.
    private static var refs: [String: String] = [:]
    private static func collect(_ s: String) {
        for p in s.split(separator: ",") {
            guard let c = p.firstIndex(of: ":") else { continue }
            refs[p[..<c].trimmingCharacters(in: .whitespaces).uppercased().replacingOccurrences(of: "+", with: "^")] = String(p[p.index(after: c)...])
        }
    }
    private static func resolveKeys(_ k: String) -> String {
        guard k.contains("$") else { return k }
        let parts = k.split(separator: "+").map { p -> String in
            guard p.hasPrefix("$") else { return String(p) }
            let r = p.dropFirst().split(separator: "~", maxSplits: 1).map(String.init)
            return refs[r[0].uppercased()] ?? (r.count > 1 ? r[1] : "")
        }
        return parts.contains("") ? "" : parts.joined(separator: "+")
    }
    private static func resolve(_ spec: String) -> String {
        guard spec.contains("$"), let c = spec.firstIndex(of: ":") else { return spec }
        let (k, opts) = TouchButton.split(String(spec[spec.index(after: c)...]))
        let keys = resolveKeys(k)
        if keys.isEmpty { return "" }
        return spec[...c] + keys + opts.map { "*" + ($0.hasPrefix("h=") ? "h=" + resolveKeys(String($0.dropFirst(2))) : $0) }.joined()
    }

    static func parse(_ s: String) -> [TouchButton] {
        var parts: [String] = []
        let raw = s.components(separatedBy: ",")
        var i = 0
        while i < raw.count {
            if raw[i].hasSuffix(":") && i + 1 < raw.count && raw[i + 1].isEmpty { parts.append(raw[i] + ","); i += 2 }
            else { parts.append(raw[i]); i += 1 }
        }
        return parts.compactMap { TouchButton(resolve($0)) }
    }

    // MARK: layout files

    typealias Section = [String: String]
    static func read(_ url: URL) -> [(String, Section)] {
        guard let t = try? String(contentsOf: url, encoding: .utf8) else { return [] }
        var out: [(String, Section)] = [("", [:])]
        for line in t.split(whereSeparator: \.isNewline) {
            let l = line.trimmingCharacters(in: .whitespaces)
            if l.isEmpty || l.hasPrefix("#") { continue }
            if l.hasPrefix("[") && l.hasSuffix("]") { out.append((String(l.dropFirst().dropLast()), [:])); continue }
            guard let e = l.firstIndex(of: "=") else { continue }
            out[out.count - 1].1[String(l[..<e])] = String(l[l.index(after: e)...])
        }
        return out
    }

    init(_ g: Game) {
        kind = g.kind; joystick = g.info.joystick; id = g.id
        ControlLayout.refs = [:]
        ControlLayout.collect(g.info.touch2); ControlLayout.collect(g.info.touch)
        var file = ControlLayout.read(Paths.bundle.appendingPathComponent("layouts/\(g.id).ini"))
        // The same keys may also live in games/<id>.ini with an osd. prefix; the layout file wins.
        var root: Section = [:]
        for (k, v) in g.info.options where k.hasPrefix("osd.") { root[String(k.dropFirst(4))] = v }
        if let r = file.first { root.merge(r.1) { _, n in n } }
        if !file.isEmpty { file.removeFirst() }

        let genre = Genre(rawValue: root["genre"] ?? "") ?? ControlLayout.genre(kind)
        kids = genre == .kids || root["kids"] == "1"
        let padmode = g.info.options["padmode"] ?? ""
        switch genre {
        case .mouse, .kids: menu = .none
        case .soccer, .tactics: menu = .mouse
        default: menu = padmode == "mouse" ? .mouse : .keys
        }
        if let m = MenuStyle(rawValue: root["menu"] ?? "") { menu = m }
        // Without a way to detect gameplay, keyboard games start with the game controls plus an OK key.
        if menu == .keys && root["onplay"] == nil { startInMenu = false }
        if let p = PointerMode(rawValue: root["menupointer"] ?? "") { menuPointer = p }
        menuKeys = ControlLayout.parse(root["menukeys"] ?? "")
        menuOK = root["ok"] ?? "enter"
        if let s = root["start"] { startInMenu = s == "menu" }
        if menu == .none { startInMenu = false }
        backToMenu = root["backmenu"] == "1"; backKeys = root["backmenu"] == "keys"
        autoPlay = root["autoplay"].map { $0 == "1" } ?? false
        frame = Frame(rawValue: root["frame"] ?? "") ?? .rails
        edgeScroll = root["edgescroll"] == "1"
        twoFingerPan = root["pan2"] == "1"
        if let h = Double(root["clickhold"] ?? "") { clickHold = h / 1000 } else if kids { clickHold = 0.15 }
        if let s = Double(root["sensitivity"] ?? "") { sensitivity = s }
        if let n = root["note"] { notes = n.components(separatedBy: "|") }
        for p in (root["padmap"] ?? "").split(separator: ",") {
            let kv = p.split(separator: "=")
            if kv.count == 2, let a = Action.padNames["@" + kv[0]], case .pad(let b)? = Action(String(kv[1])) { padMap[a] = b }
        }
        hasAuto = root["onplay"] != nil
        resync = root["resync"] != "0"
        keypad = root["keypad"].map { $0 == "1" } ?? !kids
        passClicks = root["passclicks"].map { $0 == "1" } ?? (menu == .mouse)

        var base = ControlLayout.defaults(genre, joystick)
        if !g.info.touch.isEmpty && genre != .kids {
            base.face = ControlLayout.parse(g.info.touch).map(ControlLayout.tidy)
            if genre == .mouse { base.quick = base.face; base.face = [] }
        }
        if !g.info.touch2.isEmpty && genre != .kids {
            var extra = ControlLayout.parse(g.info.touch2).map(ControlLayout.tidy)
            extra.removeAll { $0.actions == [.key("esc")] }
            if genre == .mouse { base.quick += extra }
            else {
                extra.removeAll { $0.actions == [.key("enter")] && menu == .keys }
                base.tray = extra
            }
        }
        if genre == .mouse && g.info.touch2.isEmpty { base.quick = ControlLayout.parse("Right click:@rclick") }
        ControlLayout.apply(root, &base)
        if file.isEmpty { scenes = [base] }
        else {
            for (id, sec) in file {
                var s = base; s.id = id
                if let gg = Genre(rawValue: sec["genre"] ?? "") { s = ControlLayout.defaults(gg, joystick); s.id = id; s.back = base.back; s.frame = base.frame }
                ControlLayout.apply(sec, &s)
                scenes.append(s)
                for t in (sec["on"] ?? "").split(separator: "|") { triggers.append((String(t), id)) }
            }
        }
        for i in scenes.indices { scenes[i].finish() }
        // Scene triggers come first so that they win over the general ones.
        for key in ["onmenu", "onplay"] {
            for t in (root[key] ?? "").split(separator: "|") { triggers.append((String(t), key == "onmenu" ? "menu" : "play")) }
        }
    }

    static func genre(_ k: ControlKind) -> Genre {
        switch k { case .race: .race; case .action: .action; case .soccer: .soccer; case .flight: .flight; case .mouse: .mouse }
    }

    /// Friendlier wording for terse ini labels.
    static func tidy(_ b: TouchButton) -> TouchButton {
        var b = b
        let m = ["HAND": "E-BRAKE", "CAM": "VIEW", "THR+": "FASTER", "THR-": "SLOWER", "GEAR+": "GEAR UP", "GEAR-": "GEAR DN",
                 "R-CLICK": "RIGHT CLICK", "CAM<": "CAM ⟲", "CAM>": "CAM ⟳", "ACT": "ACTION", "ARMS": "WEAPONS"]
        if let n = m[b.label] { b.label = n }
        return b
    }

    static func apply(_ r: Section, _ s: inout Scene) {
        if let v = Steer(rawValue: r["steer"] ?? "") { s.steer = v }
        if let v = PointerMode(rawValue: r["pointer"] ?? "") { s.pointer = v }
        if let v = r["face"] { s.face = parse(v) }
        if let v = r["left"] { s.left = parse(v) }
        if let v = r["quick"] { s.quick = parse(v) }
        if let v = r["tray"] { s.tray = parse(v) }
        if let v = r["back"] { s.back = Action(v) }
        if let v = Double(r["lift"] ?? "") { s.liftL = v; s.liftR = v }
        if let v = Double(r["liftl"] ?? "") { s.liftL = v }
        if let v = Double(r["liftr"] ?? "") { s.liftR = v }
        if let v = r["dirs"]?.split(separator: ",").map(String.init), v.count == 4 { s.dirs = v }
        if let v = r["playtouch"] { s.playTouch = v == "1" }
        if let v = Frame(rawValue: r["frame"] ?? "") { s.frame = v }
        func keys(_ v: String) -> [Action] { TouchButton.keys(resolveKeys(v.trimmingCharacters(in: .whitespaces))) }
        if let v = r["bottom"] { s.bottom = parse(v) }
        if let v = r["manual"] { s.manual = parse(v) }
        if let v = r["cruise"] {
            s.cruiseOn = v.hasPrefix("on:")
            s.cruise = keys(v.hasPrefix("on:") ? String(v.dropFirst(3)) : v.hasPrefix("off:") ? String(v.dropFirst(4)) : v)
            if s.cruise.isEmpty { s.cruiseOn = false }
        }
        if let v = r["cruiselabel"] { s.cruiseLabel = v }
        if let v = r["hold"] { s.hold = keys(v) }
        if let v = r["holdfor"] { s.holdFor = Set(v.split(separator: ",").map { $0.trimmingCharacters(in: .whitespaces).uppercased() }) }
        if let v = Cluster(rawValue: r["cluster"] ?? "") { s.cluster = v }
        if let v = r["slide"] { s.slide = v != "0" }
        if let v = r["chord"] { s.chord = v == "1" }
        if let v = Double(r["reach"] ?? "") { s.reach = min(max(v, 0), 60) }
        if let v = Double(r["steersize"] ?? "") { s.steerSize = min(max(v, 0.7), 1.5) }
        if let v = r["steerhold"] { s.steerHold = keys(v) }
        if let v = r["look"] { let k = v.split(separator: ",").map { resolveKeys($0.trimmingCharacters(in: .whitespaces)) }; s.look = k.count == 2 && !k.contains("") ? k : [] }
    }

    static func defaults(_ g: Genre, _ joy: Bool) -> Scene {
        var s = Scene(genre: g)
        func p(_ x: String) -> [TouchButton] { parse(x) }
        switch g {
        case .race:
            s.steer = .arrows
            s.face = p(joy ? "GAS:@rt,BRAKE:@lt,E-BRAKE:@a,VIEW:@b" : "GAS:up,BRAKE:down,E-BRAKE:space,VIEW:c")
        case .platform:
            s.steer = .dpad
            s.face = p(joy ? "JUMP:@a,ATTACK:@b,FIRE:@x,ALT:@y" : "JUMP:space,ATTACK:ctrl,FIRE:alt,SWAP:shift")
        case .action:
            s.face = p(joy ? "A:@a,B:@b,X:@x,Y:@y" : "JUMP:space,FIRE:ctrl,ALT:alt,RUN:shift")
        case .soccer:
            s.face = p(joy ? "PASS/switch:@j2,SHOOT/tackle:@j3,LOB/slide:@j1,SPRINT:@j5" : "PASS/switch:s,SHOOT/tackle:d,LOB/slide:a,SPRINT:w")
        case .flight:
            s.face = p(joy ? "FIRE:@a,ALT FIRE:@b" : "FIRE:space,ALT FIRE:ctrl")
            s.left = p(joy ? "FASTER{plus}:@x,SLOWER{minus}:@y" : "FASTER{plus}:a,SLOWER{minus}:z")
        case .shooter:
            s.steer = .arrows
            s.face = p("FIRE:space*r,BOMB:enter")
        case .tactics:
            s.steer = .dpad; s.pointer = .pan; s.playTouch = true
            s.face = p("FIRE:space,JUMP:enter")
        case .mouse:
            s.steer = .none; s.playTouch = true
        case .kids:
            s.steer = .none; s.pointer = .kids; s.playTouch = true; s.back = nil
        }
        return s
    }

    var help: [(String, String)] {
        var h: [(String, String)] = []
        let s = main
        switch s.steer {
        case .arrows: h.append(("Left thumb", "Steer with ◀ ▶, slide between them"))
        case .slider: h.append(("Left thumb", "Slide to steer"))
        case .dpad: h.append(("Left thumb", "D-pad"))
        case .stick: h.append(("Left thumb", "Move"))
        default: break
        }
        if !s.face.isEmpty { h.append(("Right thumb", "Biggest button is the main action")) }
        if !s.look.isEmpty { h.append(("Drag on the right", "Turn, also while holding \(s.face.first?.label ?? "the main button")")) }
        if !s.cruise.isEmpty { h.append((s.cruiseLabel, "Keeps \(s.cruise.map(\.describe).joined(separator: "+")) held for you. Braking pauses it.")) }
        let ptr = s.playTouch ? s.pointer : menuPointer
        if s.playTouch || menu == .mouse {
            switch ptr {
            case .kids: h += [("Touch", "Click, hold or drag")]
            case .direct: h += [("Touch", "Click, hold or drag"), ("Two-finger tap", "Right click")]
            case .hold: h += [("Tap / drag", "Click / drag"), ("Long press or two-finger tap", "Right click")]
            case .trackpad: h += [("Slide", "Move the pointer"), ("Tap", "Click"), ("Tap, then touch and slide", "Drag")]
            case .pan: h += [("Drag", "Move the view"), ("Tap", "Click")]
            default: break
            }
        }
        if twoFingerPan { h.append(("Two-finger drag", "Scroll the map")) } else if edgeScroll { h.append(("Hold a screen edge", "Scroll the map")) }
        if menu != .none { h.append(("MENU / PLAY", "Switch between menu and game controls")) }
        if keypad { h.append(("KEYPAD", "Arrows, Enter, Space, Backspace and Esc")) }
        return h
    }
}

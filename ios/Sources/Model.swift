import SwiftUI
import UIKit

enum Paths {
    static let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
    static let bundle = Bundle.main.resourceURL!
    static let games = bundle.appendingPathComponent("games")
    static let shots = docs.appendingPathComponent("shots")
    static let logs = docs.appendingPathComponent("logs")
    static let bench = docs.appendingPathComponent("logs/bench")
    static func prepare() {
        for d in [shots, logs, docs.appendingPathComponent("data"), docs.appendingPathComponent("discs"), docs.appendingPathComponent("saves")] {
            try? FileManager.default.createDirectory(at: d, withIntermediateDirectories: true)
        }
        // Game data is copied from the Mac; keep it out of iCloud backups.
        for n in ["data", "discs"] {
            var u = docs.appendingPathComponent(n); var v = URLResourceValues(); v.isExcludedFromBackup = true
            try? u.setResourceValues(v)
        }
    }
    /// Case-insensitive lookup, since iOS volumes are case-sensitive.
    static func find(_ base: URL, _ parts: [String]) -> URL? {
        var u = base
        for p in parts where !p.isEmpty {
            let direct = u.appendingPathComponent(p)
            if FileManager.default.fileExists(atPath: direct.path) { u = direct; continue }
            guard let names = try? FileManager.default.contentsOfDirectory(atPath: u.path),
                  let m = names.first(where: { $0.caseInsensitiveCompare(p) == .orderedSame }) else { return nil }
            u = u.appendingPathComponent(m)
        }
        return u
    }
}

/// Where one game's files live. The only place that maps a game to data and disc locations,
/// so another source (such as a .w98 package) can be added here.
struct GameFiles {
    var data: URL          // root holding C/, D/, registry.tsv
    var discs: URL
    var disc: URL?         // resolved disc image
    var saves: URL
    var hasExe: Bool
    var hasAlt: Bool
    var needsDisc: Bool
    var package: URL? = nil   // imported .w98 (Packages.swift)
    var installed: Bool { hasExe && (!needsDisc || disc != nil) }

    static func resolve(_ g: WGameInfo) -> GameFiles {
        if let p = Packages.files(g) { return p }
        let data = Paths.docs.appendingPathComponent("data"), discs = Paths.docs.appendingPathComponent("discs")
        if g.options["dos"] == "1" {
            let root = g.options["dosroot"] ?? "", cd = g.options["doscd"] ?? ""
            return GameFiles(data: data, discs: discs, disc: cd.isEmpty ? nil : Paths.find(data, cd.components(separatedBy: "/")),
                             saves: Paths.docs.appendingPathComponent("saves/\(g.ident)"),
                             hasExe: !root.isEmpty && Paths.find(data, root.components(separatedBy: "/")) != nil,
                             hasAlt: false, needsDisc: !cd.isEmpty)
        }
        let disc = g.disc.isEmpty ? nil : Paths.find(discs, g.disc.components(separatedBy: "/"))
        func has(_ exe: String) -> Bool {
            let p = exe.replacingOccurrences(of: "/", with: "\\").components(separatedBy: "\\")
            guard p.count > 1, let drive = p[0].first?.uppercased() else { return false }
            if drive == "E" { return disc != nil }
            return Paths.find(data, [drive] + p.dropFirst()) != nil
        }
        return GameFiles(data: data, discs: discs, disc: disc, saves: Paths.docs.appendingPathComponent("saves/\(g.ident)"),
                         hasExe: has(g.exe), hasAlt: !g.alt.isEmpty && has(g.alt), needsDisc: !g.disc.isEmpty)
    }
}

enum Status: String, CaseIterable {
    case playable, menus, boots, untested, broken, blocked
    var label: String {
        switch self {
        case .playable: "Playable"; case .menus: "Menus only"; case .boots: "Boots"
        case .untested: "Untested"; case .broken: "Broken"; case .blocked: "Blocked"
        }
    }
    var color: Color {
        switch self {
        case .playable: Color(red: 0.30, green: 0.85, blue: 0.50)
        case .menus: Color(red: 0.98, green: 0.78, blue: 0.25)
        case .boots: Color(red: 1.0, green: 0.58, blue: 0.25)
        case .untested: Color(white: 0.62)
        case .broken: Color(red: 1.0, green: 0.38, blue: 0.36)
        case .blocked: Color(red: 0.75, green: 0.50, blue: 1.0)
        }
    }
    var rank: Int { Status.allCases.firstIndex(of: self)! }
}

enum Upscaler: String, CaseIterable, Identifiable {
    case auto, ai, sharp, off
    var id: String { rawValue }
    var label: String { switch self { case .auto: "Auto"; case .ai: "AI"; case .sharp: "Sharp"; case .off: "Off" } }
    var help: String {
        switch self {
        case .auto: "MetalFX or edge-aware smoothing."
        case .ai: "Neural 2x upscaling for low resolutions. Heaviest on the GPU."
        case .sharp: "Crisp pixels with softened edges."
        case .off: "Raw pixels, no filtering."
        }
    }
}

struct Game: Identifiable, Hashable {
    let info: WGameInfo
    var files: GameFiles
    var id: String { info.ident }
    var title: String { info.title.isEmpty ? info.ident : info.title }
    var status: Status { Status(rawValue: info.status) ?? .untested }
    var kind: ControlKind { ControlKind(rawValue: info.controls) ?? .action }
    var is3D: Bool { ["glide", "d3d", "opengl"].contains(info.gfx) }
    var gfxLabel: String {
        ["glide": "3dfx Glide", "d3d": "Direct3D", "opengl": "OpenGL", "ddraw": "DirectDraw", "gdi": "GDI"][info.gfx] ?? info.gfx.uppercased()
    }
    static func == (a: Game, b: Game) -> Bool { a.id == b.id && a.files.installed == b.files.installed }
    func hash(into h: inout Hasher) { h.combine(id) }
}

enum Art {
    private static let cache = NSCache<NSString, UIImage>()
    static func image(_ kind: String, _ id: String) -> UIImage? {
        if let i = Packages.art(kind, id) { return i }
        let k = "\(kind)/\(id)" as NSString
        if let i = cache.object(forKey: k) { return i }
        for base in [Paths.docs.appendingPathComponent("data/art"), Paths.bundle.appendingPathComponent("art")] {
            if let i = UIImage(contentsOfFile: base.appendingPathComponent("\(kind)/\(id).jpg").path) { cache.setObject(i, forKey: k); return i }
        }
        return nil
    }
    static func cover(_ id: String) -> UIImage? { image("covers", id) ?? image("shots", id) }
    static func shot(_ id: String) -> UIImage? { image("shots", id) ?? image("covers", id) }
}

// MARK: settings

struct GameSettings: Codable, Equatable {
    var scale: Int? = nil          // nil = app default
    var upscale: String? = nil
    var soft = false
    var tilt = false
    var steerButtons = false
    var trackpad = false
    var frame: String? = nil
    var lastPlayed: Date? = nil
}

@MainActor @Observable
final class Store {
    static let shared = Store()
    private let d = UserDefaults.standard
    var games: [Game] = []
    private var catalog: [WGameInfo] = []

    var scale: Int { didSet { d.set(scale, forKey: "scale") } }
    var msaa: Int { didSet { d.set(msaa, forKey: "msaa") } }
    var upscale: String { didSet { d.set(upscale, forKey: "upscale") } }
    var opacity: Double { didSet { d.set(opacity, forKey: "opacity") } }
    var size: Double { didSet { d.set(size, forKey: "size") } }
    var haptics: Bool { didSet { d.set(haptics, forKey: "haptics") } }
    var fadeChrome: Bool { didSet { d.set(fadeChrome, forKey: "fadeChrome") } }
    var hud: Bool { didSet { d.set(hud, forKey: "hud") } }
    var frame: String { didSet { d.set(frame, forKey: "frame") } }
    var perGame: [String: GameSettings] { didSet { d.set(try? JSONEncoder().encode(perGame), forKey: "perGame") } }

    init() {
        let small = ProcessInfo.processInfo.physicalMemory < 4_000_000_000  // e.g. iPad mini 5
        d.register(defaults: ["scale": small ? 1 : 2, "msaa": small ? 2 : 4, "upscale": "auto", "opacity": 0.85, "frame": "", "size": 1.0, "haptics": true, "fadeChrome": true, "hud": false])
        scale = d.integer(forKey: "scale"); msaa = d.integer(forKey: "msaa"); upscale = d.string(forKey: "upscale") ?? "auto"
        opacity = d.double(forKey: "opacity"); size = d.double(forKey: "size")
        haptics = d.bool(forKey: "haptics"); fadeChrome = d.bool(forKey: "fadeChrome"); hud = d.bool(forKey: "hud"); frame = d.string(forKey: "frame") ?? ""
        perGame = d.data(forKey: "perGame").flatMap { try? JSONDecoder().decode([String: GameSettings].self, from: $0) } ?? [:]
        catalog = WGameInfo.load(from: Paths.games.path)
        refresh()
    }
    func refresh() { games = Packages.merge(catalog).map { Game(info: $0, files: GameFiles.resolve($0)) } }
    func game(_ id: String) -> Game? { games.first { $0.id == id } }
    subscript(id: String) -> GameSettings {
        get { perGame[id] ?? GameSettings() }
        set { perGame[id] = newValue }
    }
    func scale(for id: String) -> Int { self[id].scale ?? scale }
    func upscale(for id: String) -> String { self[id].upscale ?? upscale }

    func args(for g: Game, script: String?, saves: URL? = nil) -> [String] {
        let s = self[g.id], f = g.files
        var a = [f.package?.path ?? g.id, "--nojit", "--games", Paths.games.path, "--data", f.data.path, "--discs", f.discs.path,
                 "--saves", (saves ?? f.saves).path, "--shots", (saves == nil ? Paths.shots : Paths.bench).path,
                 "--scale", "\(scale(for: g.id))", "--msaa", "\(msaa)", "--upscale", upscale(for: g.id)]
        if let disc = f.disc { a += ["--iso", disc.path] }
        if s.soft && f.hasAlt { a.append("--soft") }
        if let script, !script.isEmpty { a += ["--script", script] }
        if let extra = TestEnv.extra { a += extra.split(separator: " ").map(String.init) }
        return a
    }
}

/// Hidden switches for automated runs.
enum TestEnv {
    static let env = ProcessInfo.processInfo.environment
    static var games: [String] { (env["W98_GAME"] ?? "").split(separator: ",").map(String.init) }
    static var mute: Bool { env["W98_MUTE"] == "1" }
    static var autoExit: Bool { env["W98_EXIT"] == "1" }
    static var freshSaves: Bool { env["W98_FRESH"] == "1" }
    static var extra: String? { env["W98_ARGS"] }
    static var capture: Bool { env["W98_CAPTURE"] == "1" }
    static var ui: String? { env["W98_UI"] }
    /// W98_SCRIPT holds one script per game in W98_GAME, separated by "||". "@name" reads Documents/name.
    static func script(_ i: Int) -> String? {
        guard let all = env["W98_SCRIPT"]?.components(separatedBy: "||"), i < all.count else { return nil }
        let s = all[i]
        if s.hasPrefix("@") && !s.hasPrefix("@/") { return "@" + Paths.docs.appendingPathComponent(String(s.dropFirst())).path }
        return s
    }
}

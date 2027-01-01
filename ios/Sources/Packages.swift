import SwiftUI
import UIKit
import UniformTypeIdentifiers

// MARK: storage

/// Imported .w98 packages. They live in Documents/packages and are played in place.
enum Packages {
    static let type = UTType(exportedAs: "com.w98.package", conformingTo: .data)
    static let dir = Paths.docs.appendingPathComponent("packages")
    static let saves = Paths.docs.appendingPathComponent("saves/packages")
    static let inbox = Paths.docs.appendingPathComponent("Inbox")
    private static let cache = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0].appendingPathComponent("packages")
    private static var fm: FileManager { .default }

    struct Entry { let info: WGameInfo; let url: URL; let cache: URL; let size: Int64 }
    private static var entries: [String: Entry] = [:]
    private static var stamps: [URL: String] = [:]

    static func prepare() {
        try? fm.createDirectory(at: dir, withIntermediateDirectories: true)
        var u = dir; var v = URLResourceValues(); v.isExcludedFromBackup = true
        try? u.setResourceValues(v)
    }
    static func isPackage(_ u: URL) -> Bool { u.pathExtension.lowercased() == "w98" }
    private static func real(_ u: URL) -> String { u.resolvingSymlinksInPath().standardizedFileURL.path }
    static func inside(_ u: URL, _ d: URL) -> Bool { real(u).hasPrefix(real(d) + "/") }

    /// True for copies the system or this app made for us: the Inbox and temporary folders.
    static func owns(_ u: URL) -> Bool {
        inside(u, inbox) || inside(u, fm.temporaryDirectory)
    }

    /// Rescans the folder. Metadata and art are cached per file, keyed by size and date.
    private static func scan() {
        prepare()
        // Files dropped straight into the app's folder in Files are adopted too.
        for n in (try? fm.contentsOfDirectory(atPath: Paths.docs.path)) ?? [] where isPackage(URL(fileURLWithPath: n)) {
            let to = dir.appendingPathComponent(n)
            if !fm.fileExists(atPath: to.path) { try? fm.moveItem(at: Paths.docs.appendingPathComponent(n), to: to) }
        }
        var found: [String: Entry] = [:], seen: [URL: String] = [:], live = Set<String>()
        for n in ((try? fm.contentsOfDirectory(atPath: dir.path)) ?? []).sorted() {
            let u = dir.appendingPathComponent(n)
            guard isPackage(u), let a = try? fm.attributesOfItem(atPath: u.path) else { continue }
            let size = (a[.size] as? NSNumber)?.int64Value ?? 0
            let stamp = "\(size)-\(Int((a[.modificationDate] as? Date)?.timeIntervalSince1970 ?? 0))"
            seen[u] = stamp
            let c = cache.appendingPathComponent("\(n)-\(stamp)")
            live.insert(c.lastPathComponent)
            if stamps[u] == stamp, let e = entries.values.first(where: { $0.url == u }) {
                if found[e.info.ident] == nil { found[e.info.ident] = e }
                continue
            }
            var info = WGameInfo.load(from: c.path).first
            if info == nil {
                try? fm.createDirectory(at: cache, withIntermediateDirectories: true)
                guard WPackage.extract(u.path, to: c.path) else { continue }
                info = WGameInfo.load(from: c.path).first
            }
            if let info, found[info.ident] == nil { found[info.ident] = Entry(info: info, url: u, cache: c, size: size) }
        }
        for n in (try? fm.contentsOfDirectory(atPath: cache.path)) ?? [] where !live.contains(n) {
            try? fm.removeItem(at: cache.appendingPathComponent(n))
        }
        entries = found; stamps = seen
    }

    /// The bundled catalog with imported packages taking the place of entries that share their id.
    static func merge(_ catalog: [WGameInfo]) -> [WGameInfo] {
        scan()
        let known = Set(catalog.map(\.ident))
        return catalog.map { entries[$0.ident]?.info ?? $0 } + entries.values.map(\.info).filter { !known.contains($0.ident) }.sorted { $0.title < $1.title }
    }
    static func entry(_ id: String) -> Entry? { entries[id] }

    static func files(_ g: WGameInfo) -> GameFiles? {
        guard let e = entries[g.ident] else { return nil }
        // `data` only locates the upscaler model; the runtime reads everything else from the package.
        let bundled = fm.fileExists(atPath: e.cache.appendingPathComponent("models").path)
        // Saves from the loose layout carry over to the package.
        let mine = saves.appendingPathComponent(g.ident), old = Paths.docs.appendingPathComponent("saves/\(g.ident)")
        if !fm.fileExists(atPath: mine.path), fm.fileExists(atPath: old.path) {
            try? fm.createDirectory(at: saves, withIntermediateDirectories: true)
            try? fm.moveItem(at: old, to: mine)
        }
        return GameFiles(data: bundled ? e.cache : Paths.docs.appendingPathComponent("data"), discs: dir, disc: nil,
                         saves: saves.appendingPathComponent(g.ident), hasExe: true, hasAlt: !g.alt.isEmpty, needsDisc: false,
                         package: e.url)
    }
    static func art(_ kind: String, _ id: String) -> UIImage? {
        guard let e = entries[id] else { return nil }
        let k = "\(e.cache.lastPathComponent)/\(kind)" as NSString
        if let i = images.object(forKey: k) { return i }
        guard let i = UIImage(contentsOfFile: e.cache.appendingPathComponent("\(kind)/\(id).jpg").path) else { return nil }
        let limit: CGFloat = kind == "covers" ? 600 : 960, m = max(i.size.width, i.size.height)
        let out = m > limit ? (i.preparingThumbnail(of: CGSize(width: i.size.width * limit / m, height: i.size.height * limit / m)) ?? i) : i
        images.setObject(out, forKey: k)
        return out
    }
    private static let images = NSCache<NSString, UIImage>()

    struct Failure: Error { let message: String }

    /// Validates a package and brings it into the library. Runs off the main thread. Returns the game id.
    /// Files we own are moved; files elsewhere (iCloud Drive, external drives) are copied once.
    static func install(_ src: URL) -> Result<String, Failure> {
        let scoped = src.startAccessingSecurityScopedResource()
        defer { if scoped { src.stopAccessingSecurityScopedResource() } }
        if owns(src) {
            let r = bringIn(src, move: true)
            if case .failure = r { try? fm.removeItem(at: src) }
            return r
        }
        var result: Result<String, Failure> = .failure(Failure(message: "The file could not be read."))
        var cerr: NSError?
        // A coordinated read makes iCloud Drive and other providers download the file first.
        NSFileCoordinator().coordinate(readingItemAt: src, options: .withoutChanges, error: &cerr) { u in
            result = bringIn(u, move: false)
        }
        if let cerr { return .failure(Failure(message: cerr.localizedDescription)) }
        return result
    }
    private static func bringIn(_ u: URL, move: Bool) -> Result<String, Failure> {
        var err: NSString?
        guard let p = WPackage.read(u.path, error: &err) else {
            let e = (err as String?) ?? "unknown error"
            return .failure(Failure(message: e.prefix(1).uppercased() + e.dropFirst() + "."))
        }
        prepare()
        if inside(u, dir) { return .success(p.ident) }
        let dest = dir.appendingPathComponent(p.ident + ".w98")
        let tmp = dir.appendingPathComponent(".\(UUID().uuidString).part")
        do {
            if move { try fm.moveItem(at: u, to: tmp) }
            else {
                let need = ((try? fm.attributesOfItem(atPath: u.path))?[.size] as? NSNumber)?.int64Value ?? 0
                if let free = Storage.free(), free < need + (50 << 20) {
                    return .failure(Failure(message: "This game needs \(Storage.label(need)) and only \(Storage.label(free)) is free. Remove a game to make room."))
                }
                try fm.copyItem(at: u, to: tmp)
            }
            // Replace an earlier copy of the same game, whatever it was called.
            for n in (try? fm.contentsOfDirectory(atPath: dir.path)) ?? [] {
                let o = dir.appendingPathComponent(n)
                if isPackage(o), o.lastPathComponent == dest.lastPathComponent || WPackage.read(o.path, error: nil)?.ident == p.ident {
                    try fm.removeItem(at: o)
                }
            }
            try fm.moveItem(at: tmp, to: dest)
        } catch {
            try? fm.removeItem(at: tmp)
            return .failure(Failure(message: error.localizedDescription))
        }
        return .success(p.ident)
    }
    /// Leftovers from an import that was interrupted.
    static func leftovers() -> [URL] {
        for n in (try? fm.contentsOfDirectory(atPath: dir.path)) ?? [] where n.hasPrefix(".") && n.hasSuffix(".part") {
            try? fm.removeItem(at: dir.appendingPathComponent(n))
        }
        return ((try? fm.contentsOfDirectory(atPath: inbox.path)) ?? []).map { inbox.appendingPathComponent($0) }.filter(isPackage)
    }
}

// MARK: space used by installed games

enum Storage {
    static func label(_ n: Int64) -> String { ByteCountFormatter.string(fromByteCount: n, countStyle: .file) }
    static func free() -> Int64? {
        let v = try? Paths.docs.resourceValues(forKeys: [.volumeAvailableCapacityForImportantUsageKey, .volumeAvailableCapacityKey])
        if let f = v?.volumeAvailableCapacityForImportantUsage, f > 0 { return f }
        return v?.volumeAvailableCapacity.map(Int64.init)
    }

    /// What belongs to one game alone. Shared parts of the loose layout (C:, registry) stay.
    static func items(_ g: Game, among all: [Game]) -> [URL] {
        if let p = g.files.package { return [p] }
        let others = all.filter { $0.id != g.id && $0.files.package == nil && $0.files.hasExe }.flatMap { loose($0) }.map { $0.path.lowercased() }
        return loose(g).filter { !others.contains($0.path.lowercased()) }
    }
    private static func loose(_ g: Game) -> [URL] {
        var out: [URL] = []
        func add(_ u: URL?) { if let u, !out.contains(u) { out.append(u) } }
        for exe in [g.info.exe, g.info.alt] {
            let p = exe.replacingOccurrences(of: "/", with: "\\").components(separatedBy: "\\").filter { !$0.isEmpty }
            if p.count > 2, p[0].uppercased() == "D:", p[1] != ".." { add(Paths.find(g.files.data, ["D", p[1]])) }
        }
        if g.info.options["dos"] == "1" {
            let p = (g.info.options["dosroot"] ?? "").components(separatedBy: "/").filter { !$0.isEmpty && $0 != "." }
            if !p.isEmpty, !p.contains("..") { add(Paths.find(g.files.data, p)) }
            if let d = g.files.disc, let r = out.first, d.path.hasPrefix(r.path + "/") { return out }
        }
        if let d = g.files.disc {
            let folder = d.deletingLastPathComponent()
            switch d.pathExtension.lowercased() {
            case "cue":
                let text = (try? String(contentsOf: d, encoding: .isoLatin1)) ?? ""
                for l in text.split(whereSeparator: \.isNewline) {
                    let t = l.trimmingCharacters(in: .whitespaces)
                    guard t.uppercased().hasPrefix("FILE ") else { continue }
                    let q = t.components(separatedBy: "\"")
                    let name = q.count >= 3 ? q[1] : String(t.split(separator: " ").dropFirst().first ?? "")
                    let parts = name.replacingOccurrences(of: "\\", with: "/").components(separatedBy: "/").filter { !$0.isEmpty }
                    if !parts.isEmpty, !parts.contains("..") { add(Paths.find(folder, parts)) }
                }
            case "mds": add(Paths.find(folder, [d.deletingPathExtension().lastPathComponent + ".mdf"]))
            default: break
            }
            add(d)
        }
        return out
    }
    static func size(_ urls: [URL]) -> Int64 {
        let fm = FileManager.default
        var total: Int64 = 0
        for u in urls {
            let r = u.resolvingSymlinksInPath()
            let v = try? r.resourceValues(forKeys: [.isDirectoryKey, .fileSizeKey])
            if v?.isDirectory == true {
                let e = fm.enumerator(at: r, includingPropertiesForKeys: [.fileSizeKey, .isRegularFileKey])
                while let f = e?.nextObject() as? URL {
                    if let a = try? f.resourceValues(forKeys: [.fileSizeKey, .isRegularFileKey]), a.isRegularFile == true { total += Int64(a.fileSize ?? 0) }
                }
            } else { total += Int64(v?.fileSize ?? 0) }
        }
        return total
    }
    static func remove(_ g: Game, among all: [Game], saves: Bool) throws {
        let fm = FileManager.default
        for u in items(g, among: all) {
            try fm.removeItem(at: u)
            let parent = u.deletingLastPathComponent()
            if Packages.inside(parent, g.files.discs), (try? fm.contentsOfDirectory(atPath: parent.path))?.isEmpty == true { try? fm.removeItem(at: parent) }
        }
        if saves { try? fm.removeItem(at: g.files.saves) }
    }
}

// MARK: import flow

@MainActor @Observable
final class Importer: NSObject, UIDocumentPickerDelegate {
    static let shared = Importer()
    var busy: String?
    var deleting: Game?
    var sizes: [String: Int64] = [:]
    @ObservationIgnored private var queue: [URL] = []
    @ObservationIgnored private var active: URL?
    @ObservationIgnored private var measured: [String: String] = [:]

    func pick() {
        guard let host = AppModel.shared.library else { return }
        // Opened in place so that the file is copied only once, straight into the library.
        let p = UIDocumentPickerViewController(forOpeningContentTypes: [Packages.type], asCopy: false)
        p.allowsMultipleSelection = true
        p.delegate = self
        (host.presentedViewController ?? host).present(p, animated: true)
    }
    nonisolated func documentPicker(_ c: UIDocumentPickerViewController, didPickDocumentsAt urls: [URL]) {
        MainActor.assumeIsolated { open(urls) }
    }

    /// Files handed over by Files, AirDrop, the share sheet or the picker.
    func open(_ urls: [URL]) {
        for u in urls where u.isFileURL && u != active && !queue.contains(u) { queue.append(u) }
        if active == nil, !queue.isEmpty { next(nil) }
    }

    /// Called once at launch.
    func start(_ contexts: Set<UIOpenURLContext>) {
        open(contexts.map(\.url) + Packages.leftovers())
        // W98_IMPORT=<path>[,<path>] imports files at launch, for automated runs. Relative paths are under Documents.
        if let s = TestEnv.env["W98_IMPORT"] {
            open(s.split(separator: ",").map { $0.hasPrefix("/") ? URL(fileURLWithPath: String($0)) : Paths.docs.appendingPathComponent(String($0)) })
        }
    }

    private func next(_ last: String?) {
        guard !queue.isEmpty else {
            busy = nil; active = nil
            if let last, AppModel.shared.alert == nil { AppModel.shared.path = [last] }
            return
        }
        let u = queue.removeFirst()
        active = u
        busy = u.deletingPathExtension().lastPathComponent
        let bg = UIApplication.shared.beginBackgroundTask(withName: "import")
        Task.detached(priority: .userInitiated) {
            let r = Packages.install(u)
            await MainActor.run {
                UIApplication.shared.endBackgroundTask(bg)
                Store.shared.refresh()
                switch r {
                case .success(let id): self.next(id)
                case .failure(let f):
                    AppModel.shared.alert = AppAlert(title: "Couldn't import \(u.lastPathComponent)", message: f.message)
                    self.next(last)
                }
            }
        }
    }

    func delete(_ g: Game, saves: Bool) {
        let all = Store.shared.games
        if AppModel.shared.path.last == g.id { AppModel.shared.path.removeLast() }
        sizes[g.id] = nil; measured[g.id] = nil
        if g.files.package != nil { finishDelete(g, all, saves); return }
        busy = ""
        Task.detached(priority: .userInitiated) {
            let err: String? = { do { try Storage.remove(g, among: all, saves: saves); return nil } catch { return error.localizedDescription } }()
            await MainActor.run { self.busy = nil; self.deleted(g, err) }
        }
    }
    private func finishDelete(_ g: Game, _ all: [Game], _ saves: Bool) {
        do { try Storage.remove(g, among: all, saves: saves); deleted(g, nil) } catch { deleted(g, error.localizedDescription) }
    }
    private func deleted(_ g: Game, _ err: String?) {
        if let err { AppModel.shared.alert = AppAlert(title: "Couldn't remove \(g.title)", message: err) }
        Store.shared.refresh()
    }

    /// Works out how much space a game takes.
    func measure(_ g: Game) {
        guard g.files.installed else { return }
        if let e = Packages.entry(g.id) { if sizes[g.id] != e.size { sizes[g.id] = e.size }; measured[g.id] = nil; return }
        let key = g.files.disc?.path ?? "loose"
        guard measured[g.id] != key else { return }
        measured[g.id] = key
        let all = Store.shared.games
        Task.detached(priority: .utility) {
            let n = Storage.size(Storage.items(g, among: all))
            await MainActor.run { if self.measured[g.id] == key { self.sizes[g.id] = n } }
        }
    }
}

extension SceneDelegate {
    func scene(_ scene: UIScene, openURLContexts c: Set<UIOpenURLContext>) { Importer.shared.open(c.map(\.url)) }
}

// MARK: views

struct ImportButton: View {
    var prominent = false
    var body: some View {
        if prominent {
            Button("Import Game") { Importer.shared.pick() }.buttonStyle(.borderedProminent).foregroundStyle(.black)
                .accessibilityIdentifier("import-empty")
        } else {
            Button { Importer.shared.pick() } label: {
                Label("Import", systemImage: "plus").font(.subheadline.weight(.semibold))
                    .padding(.horizontal, 14).frame(height: 42).background(.white.opacity(0.08), in: Capsule())
            }.foregroundStyle(.white).fixedSize().accessibilityLabel("Import game").accessibilityIdentifier("import")
        }
    }
}

/// Progress overlay and removal confirmation, attached once to the library.
struct PackageHost: ViewModifier {
    @Bindable var imp = Importer.shared
    func body(content: Content) -> some View {
        content
            .overlay {
                if let b = imp.busy {
                    ZStack {
                        Color.black.opacity(0.5).ignoresSafeArea()
                        VStack(spacing: 14) { ProgressView().controlSize(.large); Text(b.isEmpty ? "Removing…" : "Importing \(b)…").font(.headline).lineLimit(1) }
                            .padding(28).frame(maxWidth: 360).background(.regularMaterial, in: RoundedRectangle(cornerRadius: 20))
                    }
                }
            }
            .onDrop(of: [Packages.type], isTargeted: nil) { items in
                for i in items {
                    i.loadFileRepresentation(forTypeIdentifier: Packages.type.identifier) { u, _ in
                        guard let u else { return }
                        let t = FileManager.default.temporaryDirectory.appendingPathComponent(u.lastPathComponent)
                        try? FileManager.default.removeItem(at: t)
                        if (try? FileManager.default.copyItem(at: u, to: t)) != nil { Task { @MainActor in Importer.shared.open([t]) } }
                    }
                }
                return !items.isEmpty
            }
            .alert("Remove \(imp.deleting?.title ?? "")?", isPresented: Binding(get: { imp.deleting != nil }, set: { if !$0 { imp.deleting = nil } }),
                   presenting: imp.deleting) { g in
                Button("Remove Game", role: .destructive) { imp.delete(g, saves: false) }
                if FileManager.default.fileExists(atPath: g.files.saves.path) {
                    Button("Remove Game and Saves", role: .destructive) { imp.delete(g, saves: true) }
                }
                Button("Cancel", role: .cancel) {}
            } message: { g in
                let freed = imp.sizes[g.id].map { "This frees \(Storage.label($0)). " } ?? ""
                Text(freed + "Your saved games stay on this \(Device.name) and come back when you import the game again.")
            }
    }
}

/// Size badge and context menu for an installed game's card.
struct PackageMenu: ViewModifier {
    let game: Game
    private var imp: Importer { .shared }
    func body(content: Content) -> some View {
        content
            .overlay(alignment: .topTrailing) {
                if let n = imp.sizes[game.id] {
                    Text(Storage.label(n)).font(.caption.weight(.semibold)).foregroundStyle(.white)
                        .padding(.horizontal, 9).padding(.vertical, 4).background(.black.opacity(0.65), in: Capsule())
                        .padding(12).allowsHitTesting(false).accessibilityIdentifier("size-" + game.id)
                }
            }
            .contextMenu {
                Button("Play", systemImage: "play.fill") { AppModel.shared.play(game) }
                Button("Remove Game…", systemImage: "trash", role: .destructive) { imp.deleting = game }
            }
            .task(id: "\(game.id)|\(game.files.package?.path ?? "")|\(Packages.entry(game.id)?.size ?? 0)") { imp.measure(game) }
    }
}

/// Size and removal on a game's page.
struct PackageActions: View {
    let game: Game
    var body: some View {
        HStack(spacing: 12) {
            Button(role: .destructive) { Importer.shared.deleting = game } label: { Label("Remove", systemImage: "trash") }
                .buttonStyle(.bordered).tint(.red).accessibilityIdentifier("delete-package")
            if let n = Importer.shared.sizes[game.id] {
                Text("\(Storage.label(n)) on this \(Device.name)").font(.footnote).foregroundStyle(.secondary)
            }
        }
        .task(id: "\(game.id)|\(game.files.package?.path ?? "")|\(Packages.entry(game.id)?.size ?? 0)") { Importer.shared.measure(game) }
    }
}

import SwiftUI
import UIKit

enum Device {
    static let phone = UIDevice.current.userInterfaceIdiom == .phone
    static let name = phone ? "iPhone" : "iPad"
}

struct AppAlert: Identifiable { let id = UUID(); let title, message: String }

@MainActor @Observable
final class AppModel {
    static let shared = AppModel()
    var path: [String] = []
    var alert: AppAlert?
    var sessions = 0
    @ObservationIgnored weak var window: UIWindow?
    @ObservationIgnored var library: UIViewController?
    @ObservationIgnored private(set) var playing = false
    @ObservationIgnored private var testIndex = 0

    func play(_ g: Game, script: String? = nil) {
        guard !playing, let window else { return }
        let store = Store.shared
        store.refresh()
        guard let g = store.game(g.id), g.files.installed else {
            alert = AppAlert(title: "\(g.title) isn't installed", message: "Copy it from your Mac with ios/sync.sh \(g.id).")
            return
        }
        guard WSession.remaining() > 0 else {
            alert = AppAlert(title: "Time for a quick restart",
                             message: "Close w98 from the app switcher and open it again to keep playing.")
            return
        }
        var saves: URL?
        if TestEnv.freshSaves {
            let u = FileManager.default.temporaryDirectory.appendingPathComponent("saves/\(g.id)")
            try? FileManager.default.removeItem(at: u); saves = u
        } else { store[g.id].lastPlayed = Date() }
        playing = true
        let vc = GameController(game: g, script: script, saves: saves)
        vc.onFinish = { [weak self] fatal in self?.finished(g, fatal) }
        UIView.transition(with: window, duration: 0.25, options: .transitionCrossDissolve) { window.rootViewController = vc }
        rotate(vc, .landscape)
    }

    /// Games are landscape only on iPhone.
    private func rotate(_ vc: UIViewController, _ m: UIInterfaceOrientationMask) {
        guard Device.phone else { return }
        vc.setNeedsUpdateOfSupportedInterfaceOrientations()
        window?.windowScene?.requestGeometryUpdate(.iOS(interfaceOrientations: m))
    }

    private func finished(_ g: Game, _ fatal: String) {
        playing = false; sessions += 1
        guard let window else { return }
        UIView.transition(with: window, duration: 0.25, options: .transitionCrossDissolve) { window.rootViewController = self.library }
        if let l = library { rotate(l, .allButUpsideDown) }
        if !TestEnv.games.isEmpty {
            DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) { self.nextTest() }
            if TestEnv.autoExit { return }
        }
        if !fatal.isEmpty { alert = AppAlert(title: "\(g.title) stopped", message: fatal + "\n\nDetails are in Files › w98 › logs › \(g.id).log.") }
    }

    func nextTest() {
        let ids = TestEnv.games
        guard testIndex < ids.count else { if TestEnv.autoExit { exit(0) }; return }
        let i = testIndex; testIndex += 1
        guard let g = Store.shared.game(ids[i]), g.files.installed else {
            try? "w98rt: \(ids[i]) is not installed\n".write(to: Paths.logs.appendingPathComponent("\(ids[i]).log"), atomically: true, encoding: .utf8)
            nextTest(); return
        }
        play(g, script: TestEnv.script(i))
    }
}

final class LibraryHost: UIHostingController<LibraryView> {
    override var supportedInterfaceOrientations: UIInterfaceOrientationMask { Device.phone ? .allButUpsideDown : .all }
    override var prefersStatusBarHidden: Bool { true }
}

@objc(WSceneDelegate)
final class SceneDelegate: UIResponder, UIWindowSceneDelegate {
    var window: UIWindow?
    func scene(_ scene: UIScene, willConnectTo session: UISceneSession, options: UIScene.ConnectionOptions) {
        guard let ws = scene as? UIWindowScene else { return }
        let w = UIWindow(windowScene: ws)
        w.overrideUserInterfaceStyle = .dark
        w.backgroundColor = .black
        let lib = LibraryHost(rootView: LibraryView())
        lib.view.backgroundColor = UIColor(Theme.bg)
        w.rootViewController = lib
        w.makeKeyAndVisible()
        window = w
        AppModel.shared.window = w; AppModel.shared.library = lib
        if let d = TestEnv.env["W98_DETAIL"] { AppModel.shared.path = [d] }
        Importer.shared.start(options.urlContexts)
        if !TestEnv.games.isEmpty { DispatchQueue.main.asyncAfter(deadline: .now() + 0.5) { AppModel.shared.nextTest() } }
    }
    func sceneDidBecomeActive(_ scene: UIScene) { Store.shared.refresh() }
}

@main
final class AppDelegate: UIResponder, UIApplicationDelegate {
    func application(_ a: UIApplication, didFinishLaunchingWithOptions o: [UIApplication.LaunchOptionsKey: Any]? = nil) -> Bool {
        Paths.prepare()
        WSession.setMuted(TestEnv.mute)
        return true
    }
    func application(_ a: UIApplication, supportedInterfaceOrientationsFor w: UIWindow?) -> UIInterfaceOrientationMask {
        !Device.phone ? .all : AppModel.shared.playing ? .landscape : .allButUpsideDown
    }
    func application(_ a: UIApplication, configurationForConnecting s: UISceneSession, options: UIScene.ConnectionOptions) -> UISceneConfiguration {
        let c = UISceneConfiguration(name: "Default", sessionRole: s.role)
        c.delegateClass = SceneDelegate.self
        return c
    }
}

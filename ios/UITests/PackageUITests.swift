import XCTest

/// Import, play, remove and re-import a package. Runs only when TEST_RUNNER_W98_PKG names a .w98 file
/// with id chicken. TEST_RUNNER_W98_LOOSE may name a game installed in the loose layout, which is removed.
final class PackageUITests: XCTestCase {
    let app = XCUIApplication()
    let env = ProcessInfo.processInfo.environment

    func snap(_ n: String) {
        guard let d = env["W98_OUT"] else { return }
        try? XCUIScreen.main.screenshot().pngRepresentation.write(to: URL(fileURLWithPath: "\(d)/\(n).png"))
    }
    func el(_ id: String) -> XCUIElement { app.descendants(matching: .any)[id].firstMatch }
    func tap(_ id: String) { let e = el(id); XCTAssertTrue(e.waitForExistence(timeout: 20), id); e.tap() }
    func back() { app.navigationBars.buttons.firstMatch.tap() }
    func launch(_ pkg: String?) {
        app.launchEnvironment = ["W98_MUTE": "1"]
        if let pkg { app.launchEnvironment["W98_IMPORT"] = pkg }
        app.launch()
    }

    func testPackages() throws {
        guard let pkg = env["W98_PKG"] else { throw XCTSkip("W98_PKG not set") }
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .landscapeLeft

        launch(nil)
        XCTAssertTrue(el("import").waitForExistence(timeout: 20))
        sleep(1); snap("p1-empty")
        tap("import"); sleep(4); snap("p2-picker")
        let cancel = app.buttons["Cancel"].firstMatch
        if cancel.waitForExistence(timeout: 5) { cancel.tap() } else { app.terminate() }

        launch(pkg + ".bad.w98")
        XCTAssertTrue(app.alerts.firstMatch.waitForExistence(timeout: 20)); snap("p3-bad")
        app.alerts.buttons.firstMatch.tap()

        launch(pkg)
        XCTAssertTrue(el("delete-package").waitForExistence(timeout: 30)); sleep(1); snap("p4-detail")
        tap("play")
        XCTAssertTrue(el("menu").waitForExistence(timeout: 20))
        sleep(8); snap("p5-play")
        tap("menu"); tap("m-quit"); tap("confirmQuit")
        XCTAssertTrue(el("delete-package").waitForExistence(timeout: 20))
        back()
        XCTAssertTrue(el("size-chicken").waitForExistence(timeout: 10)); sleep(2); snap("p6-library")

        el("game-chicken").press(forDuration: 1.2)
        let rm = app.buttons["Remove Game…"].firstMatch
        XCTAssertTrue(rm.waitForExistence(timeout: 5)); snap("p7-menu"); rm.tap()
        XCTAssertTrue(app.alerts.buttons["Remove Game and Saves"].waitForExistence(timeout: 5)); snap("p8-confirm")
        app.alerts.buttons["Remove Game"].tap()
        XCTAssertTrue(el("play-chicken").waitForNonExistence(timeout: 10))

        launch(pkg)
        XCTAssertTrue(el("delete-package").waitForExistence(timeout: 30))
        XCTAssertTrue(app.buttons["Delete saved games…"].waitForExistence(timeout: 5), "saves kept")

        if let loose = env["W98_LOOSE"] {
            back()
            XCTAssertTrue(el("size-" + loose).waitForExistence(timeout: 15))
            tap("game-" + loose); tap("delete-package")
            app.alerts.buttons["Remove Game"].tap()
            XCTAssertTrue(el("import").waitForExistence(timeout: 20))
            XCTAssertTrue(el("play-" + loose).waitForNonExistence(timeout: 20)); snap("p9-removed")
        }
        XCUIDevice.shared.orientation = .portrait; sleep(2); snap("p10-portrait")
    }
}

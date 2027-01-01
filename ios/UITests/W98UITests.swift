import XCTest

/// Smoke test for a simulator with nfs2 and caesar3 installed (W98_SIM=<udid> ios/sync.sh nfs2 caesar3).
/// TEST_RUNNER_W98_OUT=<dir> saves screenshots.
final class W98UITests: XCTestCase {
    let app = XCUIApplication()

    override func setUp() {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .landscapeLeft
        app.launchEnvironment = ["W98_MUTE": "1", "W98_FRESH": "1"]
    }
    func snap(_ n: String) {
        guard let d = ProcessInfo.processInfo.environment["W98_OUT"] else { return }
        try? XCUIScreen.main.screenshot().pngRepresentation.write(to: URL(fileURLWithPath: "\(d)/\(n).png"))
    }
    func el(_ id: String) -> XCUIElement { app.descendants(matching: .any)[id].firstMatch }
    func tap(_ id: String) { let e = el(id); XCTAssertTrue(e.waitForExistence(timeout: 10), id); e.tap() }
    func quit() {
        if !el("m-quit").exists { tap("menu") }
        tap("m-quit"); tap("confirmQuit")
        XCTAssertTrue(el("settings").waitForExistence(timeout: 15) || el("play").waitForExistence(timeout: 5))
    }

    func testFlow() {
        app.launch()
        XCTAssertTrue(el("game-nfs2").waitForExistence(timeout: 15))
        sleep(1); snap("1-library")
        tap("settings"); sleep(1); snap("2-settings"); app.buttons["Done"].tap()

        tap("game-nfs2")
        XCTAssertTrue(el("play").waitForExistence(timeout: 5))
        sleep(1); snap("3-detail")
        app.segmentedControls["scale"].buttons["3×"].tap()
        app.segmentedControls["scale"].buttons["Default"].tap()
        tap("play")
        XCTAssertTrue(el("menu").waitForExistence(timeout: 10))
        sleep(8); snap("4-race")
        el("back").tap(); sleep(2)
        XCTAssertTrue(el("OK").exists)
        tap("mode")
        XCTAssertTrue(el("GAS").waitForExistence(timeout: 3))
        el("GAS").press(forDuration: 0.5)
        tap("more"); XCTAssertTrue(el("Horn").waitForExistence(timeout: 3)); tap("more")

        tap("menu")
        XCTAssertTrue(el("m-resume").waitForExistence(timeout: 5))
        app.segmentedControls.buttons["Sharp"].tap()
        tap("m-hud"); tap("m-shot"); sleep(2); snap("5-menu")
        tap("m-controls"); XCTAssertFalse(el("GAS").exists); tap("m-controls"); XCTAssertTrue(el("GAS").waitForExistence(timeout: 3))
        tap("m-keyboard"); sleep(2); snap("6-keyboard")
        if app.buttons["Done"].exists { app.buttons["Done"].tap() }
        sleep(2); snap("7-hud")
        tap("mode"); XCTAssertFalse(el("GAS").exists); tap("mode"); XCTAssertTrue(el("GAS").waitForExistence(timeout: 3))
        // A hardware key hides the touch controls; touching the screen brings them back.
        app.typeKey(.downArrow, modifierFlags: []); sleep(1)
        XCTAssertFalse(el("GAS").exists)
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.6, dy: 0.3)).tap()
        XCTAssertTrue(el("GAS").waitForExistence(timeout: 3))
        quit()
        XCTAssertTrue(el("play").waitForExistence(timeout: 10))
        app.navigationBars.buttons.firstMatch.tap()

        // Second game in the same launch.
        tap("play-caesar3")
        XCTAssertTrue(el("menu").waitForExistence(timeout: 10))
        sleep(6); snap("8-mouse")
        let mid = app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5))
        for _ in 0..<4 { mid.tap(); sleep(2) }
        snap("9-mouse-tapped")
        XCUIDevice.shared.press(.home); sleep(2); app.activate(); sleep(2)
        XCTAssertTrue(el("menu").waitForExistence(timeout: 10))
        tap("menu"); tap("m-hud")
        quit()
        XCTAssertTrue(el("game-nfs2").waitForExistence(timeout: 10))

        XCUIDevice.shared.orientation = .portrait; sleep(2); snap("10-portrait")
        let s = app.textFields["search"]; s.tap(); s.typeText("Tarzan")
        tap("game-tarzan"); sleep(1); snap("11-portrait-detail")
    }
}

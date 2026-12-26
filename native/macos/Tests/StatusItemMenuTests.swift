import AppKit
import Foundation

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else {
        FileHandle.standardError.write(Data("StatusItemMenuTests: \(message)\n".utf8))
        exit(1)
    }
}

/// Records the callback that each menu action invoked, so the routing can be checked without showing a menu.
private final class ChoiceRecorder {
    private(set) var chosen: [String] = []

    func record(_ choice: String) { chosen.append(choice) }

    func reset() { chosen = [] }
}

@main
private struct StatusItemMenuTests {
    /// Menu items hold their target weakly, so the owner is kept alive for the whole run.
    private static let recorder = ChoiceRecorder()
    private static let owner = StatusItemMenu(
        openSettings: { StatusItemMenuTests.recorder.record("settings") },
        openAbout: { StatusItemMenuTests.recorder.record("about") },
        quit: { StatusItemMenuTests.recorder.record("quit") }
    )

    static func main() {
        menuOrderAndTitles()
        menuTitlesFollowPortuguese()
        menuItemsRouteToTheirCallbacks()
        rightMouseUpOpensTheMenu()
        controlLeftMouseUpOpensTheMenu()
        otherEventsDoNotOpenTheMenu()
        print("Status item menu tests passed")
    }

    private static func menuOrderAndTitles() {
        let menu = owner.makeMenu(locale: "en-US")
        expect(menu.items.count == 4, "the menu has four entries: Settings, About, a separator and Quit")
        expect(menu.items[0].title == "Settings", "the first entry is Settings")
        expect(menu.items[1].title == "About TelaViva OLED", "the second entry is About")
        expect(menu.items[2].isSeparatorItem, "the third entry is a separator")
        expect(menu.items[3].title == "Quit", "the last entry is Quit")
    }

    private static func menuTitlesFollowPortuguese() {
        let menu = owner.makeMenu(locale: "pt-BR")
        expect(menu.items.count == 4, "the Portuguese menu keeps the same four entries")
        expect(menu.items[0].title == "Ajustes", "the Portuguese first entry is Ajustes")
        expect(menu.items[1].title == "Sobre o TelaViva OLED", "the Portuguese second entry is About")
        expect(menu.items[2].isSeparatorItem, "the Portuguese third entry is still a separator")
        expect(menu.items[3].title == "Encerrar o TelaViva", "the Portuguese last entry is Quit")
    }

    /// Each item sends its action to the owner, and the owner calls the callback for that item alone.
    private static func menuItemsRouteToTheirCallbacks() {
        let menu = owner.makeMenu(locale: "en-US")
        let expected: [(index: Int, choice: String)] = [(0, "settings"), (1, "about"), (3, "quit")]
        for (index, choice) in expected {
            recorder.reset()
            let item = menu.items[index]
            expect(item.target === owner && item.action != nil, "the \(choice) item targets the menu owner with an action")
            _ = owner.perform(item.action)
            expect(recorder.chosen == [choice], "choosing the item at index \(index) calls only the \(choice) callback")
        }
    }

    private static func rightMouseUpOpensTheMenu() {
        expect(StatusItemMenu.opensMenu(type: .rightMouseUp, modifiers: []), "a right mouse up opens the menu")
        expect(StatusItemMenu.opensMenu(type: .rightMouseUp, modifiers: [.control]),
               "a right mouse up with Control also opens the menu")
    }

    private static func controlLeftMouseUpOpensTheMenu() {
        expect(StatusItemMenu.opensMenu(type: .leftMouseUp, modifiers: [.control]),
               "a left mouse up with Control opens the menu")
        expect(StatusItemMenu.opensMenu(type: .leftMouseUp, modifiers: [.control, .shift]),
               "a left mouse up with Control and another modifier opens the menu")
    }

    private static func otherEventsDoNotOpenTheMenu() {
        expect(!StatusItemMenu.opensMenu(type: .leftMouseUp, modifiers: []),
               "a plain left mouse up does not open the menu, so the popover opens")
        expect(!StatusItemMenu.opensMenu(type: .leftMouseUp, modifiers: [.shift]),
               "a left mouse up with only Shift does not open the menu")
        expect(!StatusItemMenu.opensMenu(type: .leftMouseDown, modifiers: [.control]),
               "a left mouse down with Control does not open the menu")
        expect(!StatusItemMenu.opensMenu(type: .rightMouseDown, modifiers: []),
               "a right mouse down does not open the menu")
    }
}

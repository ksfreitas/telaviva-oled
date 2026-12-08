import Foundation
import AppKit

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else {
        FileHandle.standardError.write(Data("SettingsWindowLayoutTests: \(message)\n".utf8))
        exit(1)
    }
}

@main
private struct SettingsWindowLayoutTests {
    static func main() {
        defaultSizeIs900By720()
        minimumSizeIs760By560()
        defaultSizeIsNotSmallerThanMinimumSize()
        sidebarWidthIs240()
        styleMaskIsResizable()
        styleMaskKeepsTitleCloseAndMiniaturize()
        print("Settings window layout tests passed")
    }

    private static func defaultSizeIs900By720() {
        expect(SettingsWindowLayout.defaultSize.width == 900 && SettingsWindowLayout.defaultSize.height == 720,
               "settings window opens at 900 by 720 points")
    }

    private static func minimumSizeIs760By560() {
        expect(SettingsWindowLayout.minimumSize.width == 760 && SettingsWindowLayout.minimumSize.height == 560,
               "settings window minimum size is 760 by 560 points")
    }

    private static func defaultSizeIsNotSmallerThanMinimumSize() {
        expect(SettingsWindowLayout.defaultSize.width >= SettingsWindowLayout.minimumSize.width,
               "settings window opens no narrower than its minimum width")
        expect(SettingsWindowLayout.defaultSize.height >= SettingsWindowLayout.minimumSize.height,
               "settings window opens no shorter than its minimum height")
    }

    private static func sidebarWidthIs240() {
        expect(SettingsWindowLayout.sidebarWidth == 240,
               "settings sidebar is 240 points wide by default")
        expect(SettingsWindowLayout.sidebarMinimumWidth == 200,
               "settings sidebar can be dragged no narrower than 200 points")
        expect(SettingsWindowLayout.sidebarMaximumWidth == 320,
               "settings sidebar can be dragged no wider than 320 points")
        expect(SettingsWindowLayout.sidebarMinimumWidth <= SettingsWindowLayout.sidebarWidth
               && SettingsWindowLayout.sidebarWidth <= SettingsWindowLayout.sidebarMaximumWidth,
               "settings sidebar default lies between its minimum and maximum")
    }

    private static func styleMaskIsResizable() {
        expect(SettingsWindowLayout.styleMask.contains(.resizable),
               "settings window can be resized")
    }

    private static func styleMaskKeepsTitleCloseAndMiniaturize() {
        expect(SettingsWindowLayout.styleMask.contains(.titled),
               "settings window keeps its title bar")
        expect(SettingsWindowLayout.styleMask.contains(.closable),
               "settings window keeps its close button")
        expect(SettingsWindowLayout.styleMask.contains(.miniaturizable),
               "settings window keeps its minimize button")
        expect(SettingsWindowLayout.styleMask.contains(.fullSizeContentView),
               "settings window lets the sidebar run under the title bar")
    }
}

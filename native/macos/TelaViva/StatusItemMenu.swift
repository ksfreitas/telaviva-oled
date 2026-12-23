import AppKit

/// The status item's right-click menu: Settings, About and Quit, titled in the locale of the snapshot settings.
final class StatusItemMenu: NSObject {
    private let openSettings: () -> Void
    private let openAbout: () -> Void
    private let quit: () -> Void

    init(openSettings: @escaping () -> Void, openAbout: @escaping () -> Void, quit: @escaping () -> Void) {
        self.openSettings = openSettings
        self.openAbout = openAbout
        self.quit = quit
        super.init()
    }

    /// Builds a new menu each time so the titles follow the current locale. The items target this object, so its owner keeps it alive.
    func makeMenu(locale: String?) -> NSMenu {
        let menu = NSMenu()
        menu.addItem(menuItem("tray.menu.settings", locale: locale, action: #selector(settingsSelected)))
        menu.addItem(menuItem("tray.menu.about", locale: locale, action: #selector(aboutSelected)))
        menu.addItem(.separator())
        menu.addItem(menuItem("tray.menu.quit", locale: locale, action: #selector(quitSelected)))
        return menu
    }

    private func menuItem(_ key: String, locale: String?, action: Selector) -> NSMenuItem {
        let item = NSMenuItem(title: AppText.string(key, locale: locale), action: action, keyEquivalent: "")
        item.target = self
        return item
    }

    @objc private func settingsSelected() { openSettings() }

    @objc private func aboutSelected() { openAbout() }

    @objc private func quitSelected() { quit() }
}

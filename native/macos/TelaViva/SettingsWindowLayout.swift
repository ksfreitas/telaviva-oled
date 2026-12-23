import AppKit
import CoreGraphics
import SwiftUI

enum SettingsWindowLayout {
    /// Size the Settings window opens at, in points, on any screen large enough for it; `openingSize(visible:)`
    /// cuts it down on smaller screens.
    static let defaultSize = CGSize(width: 1100, height: 800)
    /// Smallest content size: the 240 pt default sidebar plus a 520 pt page; dragging the sidebar wider narrows the page, which scrolls when its content does not fit.
    static let minimumSize = CGSize(width: 760, height: 560)
    /// Default width of the page list, wide enough for the longest page title in both languages, as in System Settings.
    static let sidebarWidth: CGFloat = 240
    /// Narrowest width the user can drag the page list to.
    static let sidebarMinimumWidth: CGFloat = 200
    /// Widest width the user can drag the page list to.
    static let sidebarMaximumWidth: CGFloat = 320
    /// Title bar controls with `.resizable`, so the window can be resized and zoomed. The full-size content view
    /// lets the sidebar run under the title bar, as in System Settings.
    static let styleMask: NSWindow.StyleMask = [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView]

    /// `size` cut down to `visible` on each axis, so the window never opens or stops larger than its screen.
    static func fitting(_ size: CGSize, visible: CGSize) -> CGSize {
        CGSize(width: min(size.width, visible.width), height: min(size.height, visible.height))
    }

    /// Size the Settings window opens at on a screen whose visible area is `visible`.
    static func openingSize(visible: CGSize) -> CGSize {
        fitting(defaultSize, visible: visible)
    }
}

extension View {
    /// Lets a hosting window be resized down to `SettingsWindowLayout.minimumSize` and up without a maximum,
    /// opening at `SettingsWindowLayout.defaultSize`.
    func settingsWindowFrame() -> some View {
        frame(minWidth: SettingsWindowLayout.minimumSize.width,
              idealWidth: SettingsWindowLayout.defaultSize.width,
              maxWidth: .infinity,
              minHeight: SettingsWindowLayout.minimumSize.height,
              idealHeight: SettingsWindowLayout.defaultSize.height,
              maxHeight: .infinity)
    }
}

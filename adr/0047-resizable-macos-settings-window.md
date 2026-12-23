# ADR 0047: Make the macOS Settings window resizable again

- Status: Accepted
- Date: 2026-12-08
- Feature: update-styleguide-and-apply-macos-27-design
- Spec: [Chore plan](../specs/archived/update-styleguide-and-apply-macos-27-design/spec.md)

## Context

[ADR 0037](0037-fixed-size-macos-settings-window.md) gave the macOS Settings window one fixed size of 760 by 720 points and removed `.resizable` from its style mask. The sidebar redesign of the same date (2026-12-08) made the window 900 by 720 points, with a 240 point sidebar beside each page. The owner then asked for the window to be resizable again.

## Decision

- **Supersedes ADR 0037.** This record replaces the fixed-size decision of [ADR 0037](0037-fixed-size-macos-settings-window.md) in full. ADR 0037 stays as history.
- **Default size 900 by 720 points.** The window opens at this size, with the 240 point sidebar on the left.
- **Sidebar 240 points by default, resizable from 200 to 320 points.** The default keeps "Automatic brightness" / "Brilho automático" from being truncated, and the user can drag the sidebar between 200 and 320 points.
- **Minimum 760 by 560 points, no maximum.** The user can shrink the window to 760 by 560 points and enlarge it without a limit. The zoom button works.
- **Style mask.** `SettingsWindowLayout.styleMask` is `[.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView]`. `.resizable` lets the window edges be dragged and the zoom action work. `.fullSizeContentView` lets the sidebar run under the title bar, as in System Settings.
- **Toolbar and hosting.** The window has a unified `NSToolbar` (identifier `TelaVivaSettings`, `toolbarStyle = .unified`), where the selected page's title appears. Its `NSHostingController` has `sizingOptions = [.minSize]` and `sceneBridgingOptions = [.title, .toolbars]`, so the window takes only the SwiftUI minimum from the content. The window keeps its own initial size, and it has no maximum.
- **SwiftUI sizing.** The `settingsWindowFrame()` view modifier applies `.frame(minWidth:idealWidth:maxWidth:minHeight:idealHeight:maxHeight:)` to the hosted view. The minimum and ideal values come from the constants, and the maximum is unbounded. The popup-launched window and the SwiftUI `Settings` scene both use it. The popup-launched window also sets `contentMinSize` to the minimum size.
- **Scene.** The `Settings` scene uses `.windowResizability(.contentMinSize)` in place of the `.contentSize` of ADR 0037.
- **One source of truth.** The default size, the minimum size and the style mask stay in `SettingsWindowLayout` (`native/macos/TelaViva/SettingsWindowLayout.swift`). A page whose content does not fit scrolls inside the window, as before.

## Amendment 2026-12-23: default size 1100 by 800

[ADR 0056](0056-common-settings-structure.md) gives both platforms the same window: 1100 by 800 by default and 760 by 560 minimum. On macOS both are limited to the usable area of the screen. This supersedes the 900 by 720 default above; the rest of this record stands.

## Alternatives Considered

- **Keep the fixed size of ADR 0037.** Rejected by the owner on 2026-12-08.
- **Remember the last size across launches.** Not done. The window has no frame autosave name, so it opens at the default size on each run. A frame autosave name can be added later if the owner asks for it.

## Consequences

- The change is macOS only. The resizable window decision applies to macOS only; the Windows Settings window follows the sizes in [ADR 0050](0050-windows-layout-from-design-board.md), 1100 by 800 DIP with a minimum of 640 by 480 DIP.
- The window still opens at 720 points high, as before, and can now be shrunk to 560 points. The display-height question in ADR 0037 is reopened, and no short display has been checked.
- Interactive resizing (edge drag, the zoom button, the minimum size held during a drag, and the pages at the smallest and largest sizes) is not verified on hardware yet. No automated test covers it. Closed by the owner on 2026-12-08; the check was not run by the assistant.

## Non-Obvious Constraints

- The hosted view must not get a fixed `.frame(width:height:)`. ADR 0037 used one to stop the window from resizing, and it would keep the content at one size and block the resize now.
- The `Settings` scene must keep `.contentMinSize`. Returning to `.contentSize` would tie the window to the content size again.
- On the sidebar `List`, `.toolbar(removing: .sidebarToggle)` must come before `.navigationSplitViewColumnWidth`. Applied after it, SwiftUI ignores the column width and the sidebar falls back to about 144 points.
- The hosting controller keeps `sizingOptions = [.minSize]`. Assigning `contentViewController` resets the window's size and minimum, so `MenuBarController` sets `contentMinSize` and the default content size again after the assignment.

# TelaViva OLED styleguide

## Purpose and scope

This file is the written source for the visual language of TelaViva OLED on macOS and Windows: colors, type, spacing and radii, controls, status indicators, the anatomy of the popup and the Settings window, copy and accessibility rules, and the mapping of each token to each platform. It records the design board the owner supplied on 2026-12-08. The decision is in [ADR 0046](../adr/0046-visual-language-and-styleguide.md).

The sizes and colors here are the board's design targets. Where a platform draws a standard control, the platform sets its final look. Each value is either used by the code as written, or marked **design target, not applied** where the code uses the system value instead. This file covers appearance only. Behavior, settings and value ranges are in the [user guide](user-guide.md).

The macOS column of the platform mapping describes the macOS implementation. The Windows column describes the Windows implementation of each row.

## Palette

The board shows dark appearance only. Use these tokens, and add a row here before a new color is used. A row marked design target, not applied records the board's value; the app uses the system color named in that row.

| Token | Hex | Use |
| --- | --- | --- |
| Window | `#1E1E20` | Design target, not applied. The Settings pages use the system window background. On Windows, the board's `#272727` content area is also a design target, not applied: the NavigationView content keeps the system background. |
| Sidebar | `#262629` | Design target, not applied. The sidebar uses the system sidebar style (`.listStyle(.sidebar)`). |
| Card | `Color.primary.opacity(0.07)` | Fill of each popup card (`popupCardSurface()` in `MonitorPopup.swift`), with a 14 pt radius and no stroke. The board's grouped card, `rgba(255,255,255,.045)` with a 1 pt stroke of `rgba(255,255,255,.07)` and a 12 pt radius, is a design target, not applied: Settings groups use the system `Form` grouping. |
| Divider | `rgba(255,255,255,.07)` | Design target, not applied. Dividers are the system `Divider()` and the `Form` separators. |
| Accent | `#0A84FF` | Design target, not applied. Switches and sliders use the system accent, and so does the selected calibration point (`Color.accentColor`). |
| Primary text | `rgba(255,255,255,.9)` | Design target, not applied. Labels use `.primary`. |
| Secondary text | `rgba(235,235,245,.62)` | Design target, not applied. Descriptions, captions and neutral status text use `.secondary`. |
| Positive status | `#5EC8F2` | Positive status dot (see [Status](#status)): `Theme.statusOK`, `StatusKind.ok`. |
| Warning | system orange (`systemOrange`) | `StatusKind.warning`, drawn with `.orange`: warning dots, including the popup header's camera dot in low light, and the orange triangle of the notices and of the macOS low-light banner. |
| Error | system red (`systemRed`) | `StatusKind.error`, drawn with `.red`: error dots and the rejected-write line in the popup. |
| Circle fill | `Color.primary.opacity(0.12)` | The 26 pt display icon circle (`PopupCardIcon`) and the 28 pt refresh button. |
| Indicator track | `Color.primary.opacity(0.2)` | Track of each of the 16 segments in `OsdSegment` (macOS on-screen indicator). Windows draws its track with the system `Slider` and sets no color. |
| Indicator fill | `Color.primary` | Filled part of each segment in `OsdSegment`, drawn at the segment's fraction (macOS). Windows uses the system `Slider` fill and sets no color. |
| Indicator icon circle | `Color.primary.opacity(0.12)` | The 30 pt circle behind the glyph in row 1 of the macOS indicator (`OsdView`). |
| Indicator opaque fill | macOS: `Color(nsColor: .windowBackgroundColor)`. Windows: the theme resource `SolidBackgroundFillColorBaseBrush` | The fill of the indicator when it is opaque: under Reduce Transparency on macOS; with high contrast, transparency effects off or no acrylic on Windows. The Windows value is set by the active theme, not by this file. |
| Capsule track | `Color.white.opacity(0.14)` | Track of `CapsuleSlider`. |
| Capsule fill | `Color(white: 0.96)` | Fill of `CapsuleSlider`, at 55 % opacity while the slider is locked. |
| Capsule symbol | `Color(white: 0.1)` | The symbol inside the left circle of `CapsuleSlider`. |
| About icon shadow | `Color.black.opacity(0.35)` | Shadow under the 96 pt app icon on the About page (radius 8, y 4). |
| Sidebar tile, General | `#8E8E93` | Tile fill (`SettingsTab.tileColor`, drawn with `.gradient` by `SettingsSidebarTile`) |
| Sidebar tile, Protection | `#FF4D6A` | Tile fill (`SettingsTab.tileColor`) |
| Sidebar tile, Keyboard | `#8E8E93` | Tile fill (`SettingsTab.tileColor`) |
| Sidebar tile, Automatic brightness | `#FFB224` | Tile fill (`SettingsTab.tileColor`) |
| Sidebar tile, Sensors | `#8E8E93` | Tile fill (`SettingsTab.tileColor`) |
| Sidebar tile, Advanced | `#7B3FF2` | Tile fill (`SettingsTab.tileColor`) |
| Sidebar tile, About | `#636366` | Tile fill (`SettingsTab.tileColor`) |
| Windows slider accent | `#4CC2FF` | Design target, not applied on Windows. The Windows sliders, switches and the Add point button use the system accent resource, so the system accent and the high-contrast theme keep working. |
| Windows setting row card | `CardBackgroundFillColorDefault` and `CardStrokeColorDefault` (board: `rgba(255,255,255,.0512)` fill and `rgba(255,255,255,.06)` 1 px stroke) | Fill and stroke of each Windows Settings row and attached row. The system brushes are used. Row descriptions use `TextFillColorSecondaryBrush`. |
| Windows low-light status | `#F0B429` | Camera dot in the flyout header in low light. The text beside it always states the camera state. |
| Windows flyout footer | `TelaVivaFlyoutFooterBrush`: `#1C1C1C` in dark, `#F3F3F3` in light; the system window color with high contrast | Fill of the flyout footer (`App.xaml`). |
| Windows low-light banner | `#433519` | The flyout's low-light banner (`CameraBanner`) uses the system caution background; the board's value is not set in code. |
| macOS low-light banner | System orange (`.orange`) at 14 % opacity; not a hex token | Fill of the popup's low-light and camera notices (`PopupNoticeBanner` in `MonitorPopup.swift`), with the card radius (14 pt). Its warning triangle is `.orange`. |

The Automatic brightness tile keeps `#FFB224`, the app icon amber; the board shows `#E39A0B`. Light appearance and Increase Contrast are not in the board, and they keep today's behavior.

## Type scale

SF Pro, the system font. The board mock uses Inter, but the app keeps the system font and adds no font. Values that change (numbers, percentages and durations) use tabular digits (`monospacedDigit()`). Where the code sets no size, it uses a system text style, and the platform sets that style's size.

| Role | Size and weight | Notes |
| --- | --- | --- |
| Page title | System navigation title, shown in the window's unified toolbar | Design target, 15 pt semibold, not applied (see [Settings page anatomy](#settings-page-anatomy)) |
| Section heading | System `Form` section header | Design target, 13 pt semibold, indented 12 pt, not applied |
| Row title | System body style (`.body`) | |
| Row description | System caption style (`.caption`), secondary text | Design target 11 pt, not applied |
| Popup card name | 13 pt semibold | |
| Popup card subtitle | System caption style (`.caption`), secondary text | Optional; on an external monitor, the follow or sensor caption described under **One card per display** |
| About app name | 22 pt bold | Centered identity block |
| About copyright line | System caption style (`.caption`) | Design target 11 pt, not applied |

Windows (Settings and flyout) uses the board's sizes. Where the code uses a system text style, that style sets the size: page title 28 px semibold (`TitleTextBlockStyle`), row titles 14 px (`BodyTextBlockStyle`), row descriptions and status text 12 px. Section headings are 14 px semibold, and the flyout card names and header title are 14 px semibold.

## Spacing and radii

| Element | Value |
| --- | --- |
| Settings window | 1100 x 800 by default and 760 x 560 minimum on both, in pt on macOS (`SettingsWindowLayout`, limited to the usable area of the screen) and in DIP on Windows (`SettingsWindow.xaml.cpp`, clamped to the work area) |
| Settings sidebar | 240 pt wide by default, resizable 200 to 320 pt. Windows: navigation pane 320 DIP (`OpenPaneLength`) |
| Settings title bar | Design target, 52 pt high, not applied: the page title is in the unified toolbar |
| Section heading indent | Design target, 12 pt, not applied: the `Form` sets the indent |
| Settings grouped card | Design target, 12 pt radius, not applied: the `Form` grouping sets the shape |
| Popup panel | 344 pt wide (`Theme.popupWidth`). Windows flyout: 360 DIP wide (see [Windows flyout](#windows-flyout)). The panel is an `NSPopover` and keeps the system popover shape; the board's 18 pt radius is a design target, not applied |
| Popup card | 14 pt radius (`Theme.cardRadius`). Windows flyout card: 8 DIP radius |
| Popup display icon | 26 pt circle (`Theme.iconCircle`) |
| Popup app icon | 36 pt (`Theme.popupAppIcon`) |
| Popup refresh button | 28 pt circle |
| Status dot | 8 pt. Windows: 8 DIP |
| Hairline (card stroke and divider) | Design target, 1 pt (1 px on the board), not applied: the popup card has no stroke and the dividers are the system's |
| Minimum hit target | Design target, 24 pt in both directions, not applied to the system mini switch. The custom controls are 28 pt high or more |

## Controls

The table gives the board's sizes. Where macOS draws a standard control, the system sets its final look and size, and the board's size is a design target. The custom pieces use the values in the table.

| Control | Size | Drawn by |
| --- | --- | --- |
| Pill button | System-set; the board shows 24 pt high | System `Button` |
| Number field with stepper and unit | Field 44 pt wide; the stepper is system-sized (the board's 16 pt is a design target, not applied) | `StepperRow` (custom), with the system `Stepper` |
| Settings switch | System-set; the board shows 38 x 22 pt | System `Toggle` |
| Popup mini switch | System mini size (`.controlSize(.mini)`); the board's 26 x 15 pt is a design target, not applied | System `Toggle` with `.switch` style |
| Secondary slider | System-set; the board shows a 4 pt track and a 22 x 14 pt thumb. Protection brightness uses `.controlSize(.small)` | System `Slider` |
| Popup capsule slider | 28 pt high | `CapsuleSlider` (custom) |
| Windows number box with unit | 120 x 32 DIP with one compact spin button; the unit is a 14 px label 8 DIP after the box (`%`, `s`, `pt`) | `MakeNumberBox` (`Host/SettingRow.cpp`), system `NumberBox` |
| Windows switch | 40 x 20 DIP, the Fluent template size | System `ToggleSwitch`, right-aligned in the row |
| Windows combo box | Minimum width 160 DIP, height 32 DIP | System `ComboBox` |
| Windows button | 32 DIP high; the Add point button uses `AccentButtonStyle` | System `Button` |
| Windows flyout slider row | 32 DIP high: 20 DIP icon column, slider, 36 DIP right-aligned value | System `Slider` in `MonitorCard.xaml` |

Rules for the custom controls:

- `StepperRow` is for bounded whole numbers, and `DecimalStepperRow` (same file) for the return interval, in steps of 0.25 with up to two decimals; it reads a comma or a point. The unit follows the number as a suffix. A valid number inside the range is stored as it is typed. Other text is applied on Return or when the field loses focus: a number outside the range is clamped to the nearer bound, and text that does not parse keeps the last valid value.
- The face confidence is a slider on both platforms, from 30 % to 90 % in steps of 5, with the value beside it, a "Use default (50%)" button that is enabled away from the default, and under it the score of the last check and how to read it.
- `CapsuleSlider` draws the symbol inside the left end of the track; the card shows the value at the right. A drag sets the value from the pointer position. Arrow keys and VoiceOver adjust the value by 1.
- A locked `CapsuleSlider` is drawn at 55 % opacity, with its fill also 55 % opaque, and ignores pointer, key and VoiceOver input. The built-in screen's slider is locked while protection owns the brightness or the screen cannot take changes.

## Status

A status line is a dot followed by text, drawn by `StatusLabel`. The text is always present: color never carries the meaning alone, and the dot and the text form one accessibility element. A loading state has no dot; a spinner stands in for it, as on the About page while it checks.

| Kind | Dot | Use when |
| --- | --- | --- |
| Positive | `#5EC8F2`, 8 pt (`StatusKind.ok`) | Something is confirmed: a face is detected (or presence, with a sensor source), keep awake or keyboard routing is in use, a permission is granted, the app is up to date or an update is available, a monitor is calibrated, the inference device is in use, the infrared sensor is in use |
| Neutral | Secondary text color | The other states of the same line, for example no face detected, keep awake off, not granted, not calibrated, no release published, or the infrared sensor is ready |
| Warning | System orange (`StatusKind.warning`) | The feature still works, but the user should look: a rate-limited update check, a monitor whose identity is not stable, the camera in low light (the popup header's camera dot), a presence sensor problem that needs attention (not the first wait), or a chosen inference device that failed and fell back to the CPU, which shows the In use line in orange. The notices on the Advanced page keep their orange triangle. An infrared sensor that cannot be used (unusable images, blocked by privacy settings, in use or reserved by Windows Hello, not supported, or error) also shows in orange, because color is used instead. |
| Error | System red (`StatusKind.error`) | A requested action failed; the text says what failed: a failed update check, or a rejected DDC write, shown under the popup slider |

Positive replaces the green checkmark and `xmark` symbols used before. The camera dot in the popup header and on the Advanced page is positive only while the camera reports a face (`camera.presence` is `present`, through `AppText.cameraReportsFace`). In the popup header, the dot is warning (system orange) in low light, through `AppText.cameraInLowLight`; the Advanced page dot stays neutral in low light. Every other camera state is neutral, and the text beside the dot always shows the full camera state. With a sensor in the presence source, the popup header dot follows presence instead: positive while presence is detected, warning for a sensor problem that needs attention, neutral otherwise (`AppText.cameraStatusKind`).

On Windows, the flyout header's camera dot is `#5EC8F2` when a face is detected, `#F0B429` in low light, and secondary text otherwise; on macOS the popup header's dot is system orange in low light. With a sensor source, presence replaces the face in these rules on both platforms, and a sensor problem that needs attention takes the warning color. The text beside it always states the camera state. A status line in a Settings row sits 4 DIP below the row description, with an 8 DIP dot and 12 px text.

## Popup anatomy

The macOS menu-bar popup is an `NSPopover` 344 pt wide, with the system popover shape and material. The board's 18 pt panel radius is a design target, not applied. From top to bottom:

1. **Header.** The 36 pt app icon (`NSApplication.applicationIconImage`, hidden from accessibility), the title "TelaViva OLED", the camera state as a status line (`StatusLabel`, one accessibility element; its dot is system orange in low light), and a 28 pt circular refresh button with its help text, "Refresh status". With a sensor-only presence source, the status line is the presence text instead of "Camera: …": "Presence: detected", "Presence: nobody", "Presence: confirming absence", "Presence: off" or "Presence: unknown", or, while the presence is unknown, the sensor's problem text when it names one (for example "Sensor server disconnected"). With Camera and sensor the camera line stays, and a sensor problem, when there is one, is a secondary caption under it.
2. **Camera notice.** Under the header and the first divider, shown only while the camera status is permission, busy, unavailable or error, and never with a sensor-only source: an orange warning triangle and the camera status line, on system orange at 14 % opacity with the card radius. For a missing permission it has an "Open privacy settings" button.
3. **Low-light banner.** Shown in the same place, only while the camera reports insufficient light (`AppText.cameraInLowLight`). It has a system orange warning triangle (`exclamationmark.triangle.fill`, 14 pt), the title "Low light" (13 pt semibold) and the text "The camera cannot see enough to confirm presence. Protection waits for the light to return." (caption, secondary text). It has 10 pt padding and a fill of system orange at 14 % opacity with the card radius, and it is one accessibility element.
4. **One card per display.** The built-in screen's card is listed first, when it is protectable and available, on both platforms. Each card has a 14 pt radius and the card fill from the palette, with no stroke. The popup shows up to three cards and scrolls beyond that. Inside a card:
   - The name row: a 26 pt circular icon, the name (13 pt semibold) and, under it on an external monitor, one caption (`MonitorCardStatus.subtitleKey`, the same rules as the Windows card): "Follows the MacBook screen" while the built-in screen sets its brightness; "Follows a sensor"; "Manual level until the light changes" while a sensor level is held after a manual change; "Waiting for the sensor"; or "Sensor unavailable, following the MacBook screen" or "Sensor unavailable, manual control" while a sensor falls back. A card that is not ready shows its status caption instead of a sensor caption, but the built-in screen's caption still wins. Otherwise the first reason that applies, in this order: identical monitors, display asleep, controls not supported, not responding. A followed monitor has no brightness row. The protect control, when shown, sits at the right of this row.
   - The protect control, only when presence or screensaver protection is on: a shield glyph, the "Protect" label and the system mini switch. The board's 24 pt hit area is not applied.
   - The brightness row: a 28 pt capsule slider with the sun symbol inside the track and the percentage at the right. External displays also have a volume row, with the speaker symbol in the same capsule. The built-in screen card has no volume row. A monitor that does not report a value shows "Brightness unavailable" or "Volume unavailable" in its place.
   - The protection brightness row, while protection is on for that display: the caption "Protection brightness" with its value, over a small system slider from 1 to 50 %.
   - Lines under a slider: a locked built-in slider is dimmed and followed by "Locked while the screen is protected." A monitor whose write was rejected shows "Could not apply; showing confirmed value" in red with its icon (the error kind). The built-in card shows its notice, with an orange triangle, at its foot.
5. **Footer.** Two full-width menu-style rows: "TelaViva Settings…" with the ⌘, shortcut and the gear symbol, and "Quit TelaViva" with the ⌘Q shortcut and the power symbol.

**Motion.** The popup opens and closes with a short transition, and it appears and disappears at once when the system asks for less motion. On macOS it is the system `NSPopover` animation, turned off with Reduce Motion. On Windows the whole flyout window fades in over 150 ms and out over 100 ms, linear in opacity and with no movement, turned off with Animation effects. The flyout also fades out when Settings opens, and it hides at once when the icon menu opens. See [ADR 0058](../adr/0058-popup-show-and-hide-transition.md).

### Icon menu

On both platforms, a right-click on the icon (also Control-click on macOS) opens a menu with Settings, About TelaViva OLED and, after a separator, Quit. A left-click opens the popup.

With a sensor in the presence source (Sensor or Camera and sensor), the presence label speaks of presence, not of a face. On Windows the tray tooltip reads "TelaViva OLED: presence detected" or "TelaViva OLED: no presence detected" (`tray.tooltip.sensorDetected`, `tray.tooltip.sensorAbsent`); off and unknown read as no presence. The macOS status item has no visible tooltip: its VoiceOver label uses the same two texts (`statusItem.presence.sensorDetected`, `statusItem.presence.sensorAbsent`). A sensor never shows the low-light icon or wording.

### Windows flyout

The Windows flyout is 360 DIP wide (`PopupWindow.xaml`). Its placement, corner radius and backdrop are not changed by the Windows layout work. From top to bottom, in DIP:

- **Header.** Padding 16 12 12 16. A 32 DIP app icon, the title "TelaViva OLED" (14 px, semibold), and under it the camera line: an 8 DIP dot and "Camera: <status>" in 12 px. The dot is `#5EC8F2` when a face is detected, `#F0B429` in low light and secondary text otherwise. With a sensor-only source the line is the presence text, as on macOS; with Camera and sensor, a sensor problem line sits under the camera line when there is one. A 32 x 32 DIP refresh button is at the right. The camera line is in the header, not the footer.
- **Low-light banner.** Under the header, with margin 0 12. It is a custom banner (`CameraBanner`) with the system caution background, a 16 DIP warning line icon, the title "Low light" (14 px, semibold) and the text "The camera cannot see enough to confirm presence. Protection waits for the light to return." (12 px). It shows while the camera is in low light. Other attention states keep the generic notice.
- **Cards.** Margin 0 12 at the sides, 8 apart; radius 8; padding 12 16; 6 between the items inside. Row 1: a 20 DIP display icon (the laptop icon for the Laptop screen), the name (14 px, semibold), an optional 12 px subtitle, the "Protect" label (12 px) and the ToggleSwitch. The Laptop screen card comes first. The subtitle is the follow caption (`followSubtitleKey`, `Platform/SensorStatusText.cpp`): "Follows the Laptop screen", "Follows a sensor", "Manual level until the light changes", "Waiting for the sensor", or "Sensor unavailable, following the laptop screen" or "Sensor unavailable, manual control" while a sensor falls back. A card that is not ready shows its status text instead, except that the Laptop screen's caption wins. Slider rows are 32 high: a 20 DIP column with a 16 DIP icon, the slider, and a 36 DIP right-aligned 14 px value (for example "41%"). Order: brightness (hidden while the monitor follows the Laptop screen), volume, the 12 px caption "Protection brightness" indented 32, then the protection slider with the shield icon. A locked protection slider (the Laptop screen while protection holds it) is dimmed to 50 %. Its note, "Laptop screen brightness is controlled by protection while it is active.", comes last, with a 14 DIP info icon and 12 px text.
- **Footer.** 48 high, with padding 0 8 0 12 and 12 above it. Fill `TelaVivaFlyoutFooterBrush` (see [Palette](#palette)) with a 1 DIP top border in `ControlStrokeColorDefaultBrush`. At the left, a "Settings" text button with a gear icon (32 high, padding 0 10, 8 gap). At the right, a 32 x 32 DIP power button for Quit.

## Settings page anatomy

- **Window.** 1100 x 800 by default and 760 x 560 minimum on both (see [Spacing and radii](#spacing-and-radii) and [Windows Settings](#windows-settings)). On macOS, a sidebar on the left is 240 pt wide by default; the user can drag it between 200 and 320 pt. The window uses a unified toolbar, and the page title is the system navigation title in it, not the 52 pt title bar with 15 pt text of the board (a design target, not applied). Content that does not fit scrolls.
- **Sidebar.** Seven tiles, in this order: General, Protection, Keyboard, Automatic brightness, Sensors, Advanced, About. Each tile is a 20 pt rounded square filled with its tile color from the palette, with a white SF Symbol: `gearshape.fill`, `shield.fill`, `keyboard.fill`, `sun.max.fill`, `antenna.radiowaves.left.and.right`, `cpu.fill` and `info.circle.fill`.
- **Page.** A grouped `Form` (`.formStyle(.grouped)`) with no outer padding, so the scroll view fills the detail pane edge to edge, the scrollbar sits on the window edge and content scrolls under the toolbar; the grouped style supplies the inset of the cards. Section headings and row titles use the system styles. Help that applies to a whole section goes in the section footer; help for one row is a caption under it or a tooltip.
- **Rows.** A switch, a stepper row, a picker, a slider or a button, with a status line (`StatusLabel`) where a state is shown.
- **Permission rows.** Each permission row shows a status line, "Granted" or "Not granted". Its request button appears only until the permission is granted. Its Open Settings button stays, and is disabled once the permission is granted.
- **Pages.** Both platforms have the same pages and sections, in the same order ([ADR 0056](../adr/0056-common-settings-structure.md)).
  - General: the language picker (system language, English, Português) and the "Launch at login" switch.
  - Protection: "OLED protection" (the dim switch, "Dim when no face is detected", or "Dim when nobody is detected" with a sensor source; dim while the screensaver is active), then, under the presence switch, the "Presence source" picker with its help (Camera, Sensor, Camera and sensor). For a sensor source, the "Presence sensor" picker (or a link to the Sensors page when no yes-or-no sensor exists; a button on macOS) and the "Absence wait" field, 0 to 600 s. "Presence checks" (the presence threshold number field, which says which display the value belongs to, the monitored display picker, the battery switch, and the check and return interval number fields; with the Sensor source these are disabled under the caption "Only used with the camera"), "Keep awake" (its switch, titled "Keep awake while a face is detected" or, with a sensor source, "Keep awake while presence is detected"; a status line; and the permission buttons only while permission is missing), "Absence" (the switch; an action picker, a default-style `Picker` on macOS or a `ComboBox` on Windows; and the wait, a stepper row on macOS or a number box on Windows, 1 to 300 s; the switch is enabled only while presence protection is on, and the picker and the wait only while the switch is also on) and "Monitors in protection" (a switch per monitor and, when protectable, the MacBook screen with its option and notice).
  - Keyboard: "Keyboard controls" (the routing switch, its status line, and stepper rows for the brightness and volume key steps, 1 to 15 pt). "On-screen indicator" (macOS: two switches, brightness with the sun symbol and volume with the speaker symbol, each with its help text, and a footer; Windows: the volume switch only; the switches are disabled while keyboard routing is off and keep their values). A "Permissions" section, with Accessibility and Input Monitoring rows, appears only while routing is on.
  - Automatic brightness: the "Brightness source" picker (Off, Laptop screen (MacBook screen on macOS) when it is offered, and Sensor) with its help. With Laptop screen, "External monitors" lists each monitor with its follow status line (Calibrated, Not calibrated and so on). A monitor that can be calibrated also shows its calibration points, with Calibrate and Remove, and an add row with a stepper row in percent. Calibration runs in a sheet with a slider. With Sensor, each external monitor has a "Light sensor" picker (None or a number sensor), its "Sensor points" (one "{value} → {brightness}%" row with Remove for each point) and two buttons, "Use the current light…" and "Add a value…", which open the point dialog. Each point row has "Edit…", which opens the point dialog for that point, and "Remove". Adding the same value again also replaces the point's brightness. Its status line is positive while following the sensor, warning during a fallback and neutral otherwise. Under the picker, both platforms show the current reading ("Current reading: {0}") while the sensor reports a number, and otherwise the sensor's waiting, offline or invalid text. Without a number sensor, the page says so and offers an "Open the Sensors page" link (a button on macOS).
  - Sensors (between Automatic brightness and Advanced): "Home Assistant" (the "Connect to Home Assistant" switch, the "Address" field, the "Access token" field with its help text, a notice "With http, the token crosses your network unencrypted." while the address is http, Test connection, a status line and Remove server) and "Sensors" (one row per sensor with its friendly name, its kind, "Rename…" and "Remove", and its live value as a status line, with a caption under it that reads "Received N s ago", "Received N min ago" or "Not received yet" for the last message that carried its state; and Add sensor, which is disabled while the server is off and opens the Add sensor dialog). The value line is positive for a current value, warning when the sensor is unavailable, error when the value is unreadable and neutral while it waits. The connection line is positive when connected, and a connection error is warning. On Windows, the server card has an antenna icon, and its address, access token, Test connection and Remove server are child rows attached under the card. Each sensor row has a chip icon.
  - Point dialog (Automatic brightness): a 420 pt sheet on macOS (`SensorPointSheet`) and a `ContentDialog` on Windows (`SensorPointDialog`). Its title is "Set the point at the current light" or "Add a value", or "Edit a value" for a saved point, with its help text. At the current light it shows "The sensor reads {0}" (or "The sensor has no value yet.") and a "Monitor brightness" slider from 1 to 100 with the percentage, and the monitor follows the slider while the dialog is open. For a typed point it shows the "Sensor value" and "Monitor brightness" fields. Save is the default button and stays disabled until the point is valid; Cancel restores the monitor's earlier brightness. A full curve shows "This sensor already has 32 points for this monitor. Remove one to add another." On Windows "Add a value" is disabled at 32 points; on macOS it stays enabled and the sheet explains why it cannot save.
  - Add sensor dialog: a 600 x 520 pt sheet on macOS (`AddSensorView`, which opens at that size and shrinks to 480 x 440 pt) and a `ContentDialog` on Windows (`AddSensorDialog`, 640 DIP wide), titled "Add sensor". A "Search by name, value or ID" field filters the list, and a "Show all" checkbox reveals the numeric and on/off entities that the default list hides; by default the list shows the light, occupancy, motion and presence sensors, the people and the input booleans. The list is headed "Sensors found". Each row has three parts: the friendly name as primary text, the current value with its unit, and the entity ID as secondary text. On Windows the list is 400 DIP high while the window has room for it (160 DIP in the shortest window, where the dialog body scrolls), and each row has 8 DIP of padding above and below and a divider under it (`DividerStrokeColorDefaultBrush`). On macOS the list is a fixed 240 pt high at every sheet size, and each row has 6 pt of padding above and below and the system separator under it (`.listRowSeparator(.visible)`). A listing line says why the list is empty or incomplete: neutral while it lists ("Listing sensors…"), "No sensor found." when it is empty, and a warning when only part of the list is shown. "Type an entity ID" reveals the "Entity ID" field, which takes an ID such as `sensor.office_illuminance`. Choosing a row fills "Name" with the friendly name; the kind comes from the entity, so no type or value has to be mapped. Cancel and Add; Add stays disabled until the sensor is valid.
  - Advanced: "Camera" (the camera picker and its status line, a button to the camera privacy settings while permission is missing, the infrared rows on Windows, the Keep camera on switch with its help and warning, the face confidence rows and the camera help) and "Inference device" (the device picker, its help, the In use or not-decided line, and the notice when the chosen device is unavailable or failed).
  - About: a centered identity block (the 96 pt app icon, the name in 22 pt bold, "Version {0} · MIT License" and the copyright line); "Updates" (a switch, "Check for updates automatically", as its first row, with its help as a caption under it; then a status line, "Last checked: {0}", "Check for updates" and, when an update is available, "Open release page"); "Project" ("Project site" with "Open"); and "Licenses" ("Third-party components" with "Licenses…", which opens a sheet with the notices).

- **Windows infrared rows (Windows only).** When the camera has an infrared sensor, Advanced shows two rows under the camera status line. macOS shows neither (see the platform mapping).
  - A switch row, **Use the infrared sensor**, with its help as a caption under the switch: "When the camera has an infrared sensor, presence works in the dark. Its light may glow." The switch is shown only after the camera has been checked once with presence protection on, because that first sample is how the app learns the camera has an infrared sensor. Once known, it is shown whenever the camera has one, also while the setting is off.
  - A status line with a status dot, under the switch. It is hidden when the camera has no infrared sensor or the setting is off. Positive (`StatusKind.ok`) while the infrared sensor is in use; neutral while it is ready (the infrared sensor will be used for the next check, and color is not used); Warning (`StatusKind.warning`) for each failure: images unusable, blocked by privacy settings, in use or reserved by Windows Hello, not supported, and error. Each failure line also says that color is used. Color is used for presence only in these failure states, until the retry.
  - The flyout camera line and the Advanced status line end with the suffix "(infrared)" when the infrared sensor produced the current present or absent result, a face or an empty scene, as in "Camera: functioning (infrared)" (pt-BR "Câmera: funcionando (infravermelho)"). The code adds the parentheses around the resource value `infrared` (pt-BR `infravermelho`).

Copy pairs for these rows and the suffix, with their keys in `Resources.resw`:

| Key | en-US | pt-BR |
| --- | --- | --- |
| `infrared.toggle` | Use the infrared sensor | Usar o sensor infravermelho |
| `infrared.help` | When the camera has an infrared sensor, presence works in the dark. Its light may glow. | Quando a câmera tem um sensor infravermelho, a presença funciona no escuro. A luz dele pode brilhar. |
| `infraredStatus.ready` | Infrared sensor ready | Sensor infravermelho pronto |
| `infraredStatus.active` | Infrared sensor in use | Sensor infravermelho em uso |
| `infraredStatus.unusable` | Infrared images unusable, using color | Imagens infravermelhas inutilizáveis, usando cores |
| `infraredStatus.permission` | Infrared sensor blocked by privacy settings, using color | Sensor infravermelho bloqueado pelas configurações de privacidade, usando cores |
| `infraredStatus.busy` | Infrared sensor in use or reserved by Windows Hello, using color | Sensor infravermelho em uso ou reservado pelo Windows Hello, usando cores |
| `infraredStatus.unsupported` | Infrared sensor not supported, using color | Sensor infravermelho não suportado, usando cores |
| `infraredStatus.error` | Infrared sensor error, using color | Erro no sensor infravermelho, usando cores |
| `cameraSensor.infrared` (suffix; the code adds the parentheses) | `infrared` | `infravermelho` |

Copy pairs for the Sensors page and the Add sensor dialog, with their keys in `Resources.resw` (the keys are the same on both platforms):

| Key | en-US | pt-BR |
| --- | --- | --- |
| `sensors.server.toggle` | Connect to Home Assistant | Conectar ao Home Assistant |
| `sensors.address.label` | Address | Endereço |
| `sensors.address.insecure` | With http, the token crosses your network unencrypted. | Com http, o token trafega pela rede sem criptografia. |
| `sensors.token.label` | Access token | Token de acesso |
| `sensors.token.help` | Create a long-lived access token in Home Assistant, in your profile under Security. A token can do everything its user can: use a non-administrator user made for this app. | Crie um token de acesso de longa duração no Home Assistant, no seu perfil, em Segurança. O token pode tudo o que o usuário dele pode: use um usuário sem administração criado para este app. |
| `sensors.add.search` | Search by name, value or ID | Buscar por nome, valor ou ID |
| `sensors.add.showAll` | Show all | Mostrar todos |
| `sensors.add.entities` | Sensors found | Sensores encontrados |
| `sensors.add.typeEntity` | Type an entity ID | Digitar um ID de entidade |
| `sensors.add.entityId.invalid` | Enter an ID such as sensor.office_illuminance. | Informe um ID como sensor.office_illuminance. |
| `sensors.add.listing` | Listing sensors… | Listando sensores… |
| `sensors.add.empty` | No sensor found. | Nenhum sensor encontrado. |
| `sensors.add.truncated` | Only part of the list is shown. Type the entity ID to add one that is missing. | Só parte da lista é mostrada. Digite o ID da entidade para adicionar o que faltar. |

### Windows Settings

Windows follows the board's Windows Settings boards. Values are in DIP. The controls are system controls; the code builds only the row chrome, the attached group, the number box with its unit, the percent slider (`MakePercentSlider`), the note bar, the expander and the chevron row (`Host/SettingRow.cpp`).

- **Window.** 1100 x 800 DIP by default, clamped to the work area, with a 760 x 560 DIP minimum (`SettingsWindow.xaml.cpp`). A 320 DIP navigation pane (`OpenPaneLength`), with its collapse button, and a 16 DIP app icon in the title bar. With the pane collapsed, the line icons stay centered under the collapse button (`NavigationViewCompactItemContentPresenterMargin` override in `SettingsWindow.xaml`). The board's 36 px navigation items, 3 px selection bar and `#272727` content area with an 8 DIP corner are design targets, not applied: the system NavigationView draws them.
- **Page.** Scroll padding 36 DIP at the sides and the bottom, 28 at the top. Page title 28 px semibold (`TitleTextBlockStyle`) with 16 DIP below it. Section headings have 20 DIP above them (none above the first section) and 4 DIP below. Rows are 4 DIP apart (`RowsPanel`).
- **Row.** Minimum height 68 DIP, padding 12 16, radius 4, the system card fill and a 1 DIP stroke. A 20 DIP icon column holds a decorative line icon (see Icons in [Platform mapping](#platform-mapping)), 20 DIP before the text. Title 14 px; description 12 px in secondary text; an optional status line 4 DIP below the description. The control sits at the right.
- **Attached row.** No icon, 58 DIP left padding, joined to the row above. The first row of a group has corners 4 4 0 0, the middle rows 0, the last row 0 0 4 4, and the shared border is drawn once. A disabled attached row is dimmed to 45 %.
- **Controls.** `ToggleSwitch` at the right, 40 x 20 DIP (template size). `ComboBox` with a minimum width of 160 DIP and a height of 32. Number boxes are 120 x 32 DIP with one compact spin button; the unit is a 14 px label 8 DIP after the box (`%`, `s`, `pt`). Buttons are 32 DIP high; the Add point button uses `AccentButtonStyle`.
- **Dialogs.** On Windows, a dialog's width limits are set through the `ContentDialogMinWidth`/`ContentDialogMaxWidth` resources, never as `Width`/`MaxWidth` on the `ContentDialog` itself, which would move the dialog off center.
- **Note bar.** `MakeNoteBar`: a card (card fill and stroke, radius 4, padding 16 12) with a 16 DIP accent circle holding an "i", a 14 px semibold title, a 12 px description in secondary text and one action button at the right. On About, the note "Keep TelaViva visible" has the button "Open taskbar settings", which opens the local `ms-settings:taskbar` page and makes no network request.
- **Expander.** `MakeSettingExpander`: on Automatic brightness, one per external monitor, with its display icon, name and status line in the header and a chevron at the right. Its children are the calibration rows. It starts expanded, and its expanded state is kept when the page is rebuilt.
- **Chevron row.** `MakeChevronRow`: one full-width subtle button with a 12 DIP down chevron line icon (`chevron-down`) at the right, in place of a button. About uses it for "Third-party components".
- **About.** Identity card: a 40 DIP app mark drawn as vector (`MakeAppMark`, `Host/LineIcon.{h,cpp}`), the name (20 px, bold), the version line (`about.versionLicense`) and the copyright line. Then the note bar; then the Updates section (the automatic-check switch first, then the status row with "Last checked", Check for updates and Open release), the Project section (Project site, Open) and the Licenses section (the chevron row).
- **Per-monitor protection.** The Settings pages have no per-monitor protection brightness slider. That slider is only in the flyout (see [Windows flyout](#windows-flyout)).
- **Not applied.** The board's Keyboard brightness switch and brightness indicator. See [On-screen indicator](#on-screen-indicator-anatomy).

Implemented in code.

### Allowed differences

A row, text or control that exists on both platforms is the same on both. These differences are allowed:

- **Native look.** System controls, fonts, colors, materials, sidebar (240 pt and 320 DIP), sidebar tiles on macOS only, and keyboard shortcuts in the popup footer on macOS only.
- **Platform features.** macOS only: brightness keys, the brightness indicator and the Permissions section. Windows only: the infrared rows and the taskbar note on About.
- **Names.** macOS says MacBook and Mac; Windows says Laptop and PC (pt-BR Notebook and computador).
- **Texts.** Only texts that name the platform, its hardware, its inference device or the system's own setting may differ. Each one is listed with its reason in `ALLOWED` in `crates/telaviva-core/tests/ui_parity.rs`.

The test fails on a different page order, on a shared text that differs without being listed, and on a listed text that no longer differs. It does not see spacing, control kinds or popup content: check those by hand against this file.

## On-screen indicator anatomy

The on-screen indicator shows the new brightness or volume of an external monitor after a hardware key changed it. Each platform has one window, created on first use and reused for every change. These rules apply to both platforms unless a bullet names one:

- **Where it appears.** On the monitor that changed, and only for hardware keys. It never appears for the popup, for the built-in screen or for a switch that is off. The [user guide](user-guide.md#on-screen-indicator) describes the switches and the behavior.
- **Timing.** The indicator fades out 1.5 s after the last change, and each change to the shown value restarts that wait. Screen readers announce the new value after 0.4 s without a change.
- **Motion and transparency.** On macOS: no animation under Reduce Motion, and an opaque fill under Reduce Transparency; high contrast does not change the macOS indicator. On Windows: no animation when the Windows animation effects setting is off, and an opaque fill with high contrast, with transparency effects off, or when the acrylic cannot be created.
- **Appearance.** Light and dark follow the system. The indicator adds no brand color. Its material is the system's (glass or visual effect on macOS, acrylic on Windows), and its track, fill, icon circle and opaque fill are the palette rows above, which are adaptive system colors or the active theme's resources.
- **Muted.** A slashed speaker and an empty bar. The muted look shows whenever the value is 0, which covers mute and a volume key pressed down to 0.
- **macOS.** A borderless, non-activating `NSPanel` that ignores the mouse, at the status-bar level, on all Spaces and over full-screen apps. It is 300 pt wide, with 18 pt corners and the glass material (`glassEffect` on macOS 26 and later, `NSVisualEffectView` with `.hudWindow` before). Its padding is 14 pt at the top and 16 pt at the sides and bottom.
  - Fade: 0.1 s in on show and 0.2 s out on hide, both skipped under Reduce Motion.
  - Row 1: a 30 pt icon circle (`sun.max`, `speaker.wave.2` or `speaker.slash`), the title at 13 pt semibold with the monitor name at 11 pt secondary under it, and the percentage at 13 pt with tabular digits at the right.
  - Row 2, 12 pt below: a bar of 16 segments, 6 pt high, with 3 pt gaps and rounded ends. The partial segment is filled in proportion.
  - Placement: top right, 12 pt from the right edge and 10 pt below the menu bar. On a screen with no menu bar, top center.
- **Windows (volume only).** The window is meant to be click-through and never take focus, and is hidden from the taskbar and Alt+Tab. It is 300 DIP wide, with DWM rounded corners (`DWMWCP_ROUND`; the app sets no radius of its own) and acrylic. Its margins are 10 DIP at the top, 16 DIP at the sides and 12 DIP at the bottom. It is centered on the work area of the monitor, 16 DIP above its bottom edge, and scaled to pixels by the monitor DPI. It fades out over 150 ms and has no fade in.
  - Row 1: a 12 DIP secondary caption, `<monitor> · Volume`.
  - Row 2: an 18 DIP line icon (`speaker`, or `speaker-muted` when muted), a display-only slider with no segment bar, and the value as a bare number (no percent sign) in 14 DIP, in a 32 DIP wide right-aligned column. The row's spacing is 12 DIP between the icon, the slider and the value, and the caption sits 4 DIP above it. The board's 32 DIP value column and 4 DIP caption gap are applied.
  - Not applied: the board's brightness indicator and its Keyboard switch. ADR 0049 records that the Windows shell cannot tell a follow change from other brightness writes, so the Keyboard page has no brightness switch and no brightness indicator is built.

## Copy rules

- Use sentence case for labels, headings, buttons and status text: "Keep awake", "Automatic brightness".
- Every string exists in en-US and pt-BR with the same meaning; the two key sets in `Localization.swift` match. The pt-BR wording from the board is used as written.
- A button that opens a window, panel, sheet or list inside the app, or that needs more input, ends with an ellipsis (the single character …, not three dots): "TelaViva Settings…". A button that hands off to another app or to System Settings uses a plain verb without an ellipsis: "Open Settings", "Open", "Open release page". "Licenses…" opens a sheet inside the app, so it follows this rule too.
- Units follow the number as a suffix: "5 s", "10 pt", "40%".
- Status text states the fact: "Granted", "Not granted", "Calibrated", "Last checked: {0}".

Reference pairs:

| en-US | pt-BR |
| --- | --- |
| Protect | Proteger |
| Protection brightness | Brilho na proteção |
| OLED protection | Proteção OLED |
| Keep awake | Manter ativo |
| Permissions | Permissões |
| TelaViva Settings… | Ajustes do TelaViva… |
| Quit TelaViva | Encerrar o TelaViva |
| Licenses… | Licenças… |
| Last checked: {0} | Última verificação: {0} |
| Third-party components | Componentes de terceiros |
| Project site | Site do projeto |
| Locked while the screen is protected. | Bloqueado enquanto a tela está protegida. |
| Presence checks | Verificação de presença |
| Open release page | Abrir página da versão |
| On-screen indicator | Indicador na tela |
| Low light | Pouca iluminação |
| The camera cannot see enough to confirm presence. Protection waits for the light to return. | A câmera não enxerga o suficiente para confirmar presença. A proteção espera a luz voltar. |
| Between 1 and 60 seconds (for example, 5 s). | Entre 1 e 60 segundos (por exemplo, 5 s). |

## Accessibility rules

- A custom control keeps the label, hint and keyboard path of the system control it replaces. The capsule slider's label names the control and its monitor (for example `Brightness, <monitor name>`), and its hint is `control.brightness.help` or `control.volume.help`. The protection brightness slider is a system slider with the hint `control.protectionBrightness.help`. The stepper row uses the row title as the label of its number field and of its stepper, and the stepper announces its value with the unit.
- The capsule slider exposes a VoiceOver adjustable action that steps by 1.
- The custom controls are at least 28 pt high: the capsule slider, the refresh button and the footer rows. The system mini switch is not padded to 24 pt; the board's 24 pt hit area is a design target, not applied.
- Color is never the only signal. `StatusLabel` draws every status dot with its text, and VoiceOver reads the two as one element; the dot itself is hidden from accessibility.
- Standard controls stay in use wherever SwiftUI or AppKit provides them. Custom drawing is the last resort.
- The on-screen indicator speaks through one announcement that does not move focus: an `NSAccessibility` announcement on macOS and a UIA notification on Windows. On macOS the whole indicator is hidden from accessibility. On Windows only the icon and the slider use the Raw accessibility view, so the caption and the value stay in the UIA tree.
- Windows: the decorative icons use the `Raw` accessibility view, and every status keeps its text beside the dot.
- Motion follows the system setting: Reduce Motion on macOS and Animation effects on Windows turn off the popup transition and the fade of the on-screen indicator.

## Platform mapping

The macOS column names the Swift types. The Windows column names the WinUI 3 types that implement each row.

| Token or pattern | macOS implementation | Windows implementation |
| --- | --- | --- |
| Window, sidebar, card and divider | System `Form` grouping and sidebar style; popup card fill in `MonitorPopup` and `BuiltInCardView` | Implemented: each Settings row is a card with the system card brushes (`CardBackgroundFillColorDefaultBrush`, `CardStrokeColorDefaultBrush`, 4 px radius; `Host/SettingRow.cpp`), and attached rows share one border (`MakeSettingGroup`). The sidebar is the system NavigationView, 320 DIP wide; its 36 px items and 3 px selection bar are not applied |
| Primary and secondary text | System label colors (`.primary`, `.secondary`) | Secondary text uses `TextFillColorSecondaryBrush` (`Host/SettingRow.cpp`); primary text uses the system default |
| Accent | System accent on `Toggle` and `Slider`, and on the selected calibration point; the `CapsuleSlider` fill is near-white, not the accent | Implemented with the system accent: `ToggleSwitch`, `Slider` and `AccentButtonStyle` use the system accent resource. The board's fixed `#4CC2FF` is a design target, not applied |
| Positive status | `StatusDot` with `Theme.statusOK` (`#5EC8F2`), kind `StatusKind.ok` | Implemented: `StatusKind::Ok` in `MakeStatusLine` (`Host/SettingRow`), an 8 px dot in `#5EC8F2` |
| Warning and error | `StatusKind.warning` (system orange) and `StatusKind.error` (system red) | Implemented: `SystemFillColorCautionBrush` for warning and `SystemFillColorCriticalBrush` for error, in the status dot (`statusDotBrush`, `Host/SettingRow.cpp`) and in the brightness failure line of `MonitorCard.xaml`. The low-light dot of the flyout header is the token `#F0B429` (see [Palette](#palette)) |
| Status line | `StatusLabel(kind:text:)` | Implemented: `MakeStatusLine` (`Host/SettingRow`), with one automation element; used by the Keyboard, Advanced, Automatic brightness and Protection pages |
| Type scale | System font at the sizes in this file | The page title, row title and row description use the system text styles (`TitleTextBlockStyle`, `BodyTextBlockStyle`, caption); the other sizes are in [Type scale](#type-scale) |
| Icons | SF Symbols | Implemented with the design board's own line icons. `MakeLineIcon(name, size, strokeWidth)` (`Host/LineIcon.{h,cpp}`) draws each 24 x 24 board icon as stroked vector paths in the primary text color, so the icons follow the light, dark and high-contrast themes. Stroke 1.4 at 20 px, 1.5 at 16 to 18 px and 1.6 at 12 to 14 px. The set is gear, keyboard, sun, chip, info, speaker (and a muted variant), refresh, laptop, shield, monitor, power, lock, camera, globe, rocket, face, monitor-moon, battery, timer, antenna, eye, coffee, update, link, code, warning, close and the chevrons. |
| Pill button | System `Button` | Implemented with the system `Button` (About, Automatic brightness and the flyout footer). On Windows the board's 32 DIP height is the system default; the pill shape is not applied |
| Number field with stepper | `StepperRow` and `DecimalStepperRow` (`StepperRow.swift`), using the rules in `StepperValue` | Implemented with a `NumberBox`. One `MakeNumberBox` (`Host/SettingRow.cpp`) serves every number field, with compact spin buttons, 120 x 32 DIP and the unit as a 14 px label 8 DIP after the box |
| Percent slider | System `Slider` with the value beside it (`SettingsView.faceConfidenceRows`) | `MakePercentSlider` (`Host/SettingRow.cpp`), a 160 DIP `Slider` with the value beside it |
| Settings switch | System `Toggle` | Implemented with `ToggleSwitch` on the General, Keyboard, Advanced, Automatic brightness, Protection and About pages; `Host/SettingRow.cpp` right-aligns it in the row (ADR 0028) |
| Popup mini switch | System `Toggle` with `.controlSize(.mini)` | Implemented with `ToggleSwitch` (`ProtectionToggle` in `MonitorCard.xaml`); the mini size is not applied, and the flyout keeps the Fluent template size |
| Secondary slider | System `Slider` | Implemented with `Slider` in the flyout cards (`MonitorCard.xaml`), for the brightness, volume and Protection brightness rows. The Settings pages have no per-monitor protection slider |
| Popup capsule slider | `CapsuleSlider`, with the geometry in `CapsuleSliderMath` | Not used on Windows: the flyout card keeps the system `Slider` (`MonitorCard.xaml`). The capsule styling is macOS only |
| Popup footer rows | Menu-style rows in `MonitorPopup` | Implemented in the flyout footer (`PopupWindow.xaml`): a `Button` for Settings with a gear icon, and a 32 x 32 DIP power button for Quit, on `TelaVivaFlyoutFooterBrush` |
| Sidebar tile colors | `SettingsTab.tileColor`, drawn by `SettingsSidebarTile` | Not applied on Windows: the Windows boards show no tiles, and the navigation items keep the system look |
| Popup panel | `NSPopover` with the system shape and material; `Theme.popupWidth` | Implemented: a 360 DIP wide flyout (`PopupWindow.xaml`) with the header, low-light banner, cards and footer. Its placement, corner radius and backdrop are unchanged |
| Popup transition | `NSPopover.animates`, set from `PopupLayout.animates(reduceMotion:)` in `MenuBarController.swift` | Implemented: an opacity fade of the whole window (`Platform/PopupFade.h`, `PopupWindow.xaml.cpp`) |
| Low-light banner | `PopupNoticeBanner` in `MonitorPopup.swift`: the orange warning triangle, the title and the text, on system orange at 14 % opacity with the card radius; shown while `AppText.cameraInLowLight` is true | Implemented: `CameraBanner` in the flyout (`PopupWindow.xaml`), with the system caution background, a 16 DIP warning icon, the title and the text. The board's `#433519` is not set in code (see [Palette](#palette)) |
| Settings window | `NSWindow` with a unified toolbar; `SettingsWindowLayout` | Implemented: a WinUI window at 1100 x 800 DIP by default and 760 x 560 DIP minimum (`SettingsWindow.xaml.cpp`), a 320 DIP navigation pane and a 16 DIP app icon in the title bar. |
| Notices sheet | Sheet opened by "Licenses…" on the About page: 600 x 460 pt; title 13 pt bold; caption 11 pt; read-only monospaced 11 pt text on a quaternary rounded rectangle, radius 8; Close is the default button | Implemented: `ThirdPartyNoticesDialog`, a `ContentDialog` 600 DIP wide with a read-only Consolas 11 `RichEditBox`, a find row with Previous and Next, Close as the default button, and Ctrl+F to focus the find field |
| On-screen indicator window | `OsdPanel` (`NSPanel`) and `OsdController` in `OsdPanel.swift` | Implemented: `OsdWindow`, a WinUI window with extra Win32 styles (tool window, no activation, topmost, click-through) and acrylic, and `OsdController` (`Host/OsdWindow.cpp`, `Host/OsdController.cpp`). |
| Indicator segment bar | `OsdSegmentBar` in `OsdPanel.swift` | Not used on Windows: the Windows indicator has a display-only `Slider` and no segment bar (`Host/OsdWindow.cpp`) |
| Windows infrared rows (switch and status line) on Settings > Advanced | Not applicable: Windows only. macOS keeps color-only detection and shows nothing new | Implemented: a switch row (`makeSwitch` in `MakeSettingRow`) and a status line (`MakeStatusLine`, updated by `UpdateStatusLine`) under the camera status line in `AdvancedPage.xaml.cpp`, with the copy pairs above |
| Sensors page and Add sensor dialog on Settings > Sensors | Implemented: `SensorsView.swift` (a grouped `Form` with the same sections, checks and texts as the Windows page), `AddSensorView.swift` (a sheet with the search field, the Show all checkbox, the entity list and the Entity ID field), `SensorService.swift` (the driver, the token cache and the Keychain), and the tile `SettingsTab.sensors` with the antenna symbol | Implemented: `SensorsPage.xaml.cpp` (rows built in code with `MakeSettingRow`, `MakeSectionHeader` and `MakeStatusLine`, and a `ToggleSwitch` for the connection); `AddSensorDialog.xaml.cpp`, a `ContentDialog` with the search box, the Show all checkbox, an entity `ListView` (each row with its name, value and entity ID), an `InfoBar` for the listing state, and the Entity ID and Name fields; the Remove confirmation is a `ContentDialog`; the antenna line icon is in `Host/LineIcon.cpp` |
| Sensor rows and point dialog on Automatic brightness | Implemented: `SensorMappingView` (the sensor part of the page, with its rows, status line and `SensorPointSheet`, a 420 pt sheet) in `SensorMappingView.swift` | Implemented: `buildSensorMonitors`, `buildSensorRows` and `buildSensorAddRow` (`AutomaticBrightnessPage.xaml.cpp`), inside the monitor expanders, and `SensorPointDialog` (`SensorPointDialog.xaml.cpp`), a `ContentDialog` |

## How to add or change a screen

1. Build the screen from the tokens and patterns in this file. Use the system control whenever one exists. A custom piece is allowed only for the ones named here: `StatusDot` and `StatusLabel`, `StepperRow`, `CapsuleSlider`, `SettingsSidebarTile`, the popup chrome (card surface, icon circle, refresh button and footer rows), and the on-screen indicator views in `OsdPanel.swift` (`OsdView`, `OsdSegmentBar`, `OsdSegment` and `OsdBackground`). The Windows indicator uses only system controls.
2. Change this file and the decision record in the same change. A new color, size or pattern gets a row in its table. A change to the decisions in [ADR 0046](../adr/0046-visual-language-and-styleguide.md) needs a new ADR.
3. Apply the change to both platforms in the same change, with en-US and pt-BR strings and tests on each, unless the owner scopes the task to one platform. If the owner scopes it, mark the other platform's column as pending and record the handoff in the ADR.
4. Keep the accessibility rules. Do not record a visual or VoiceOver check as done until it has been run.
5. Update the [user guide](user-guide.md) where it describes a screen that changed, and add the change to [CHANGELOG.md](../CHANGELOG.md) under Unreleased.

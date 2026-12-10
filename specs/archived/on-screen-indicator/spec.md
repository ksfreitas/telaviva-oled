# Feature: On-screen indicator (OSD) for external monitor brightness and volume

## Feature Description

When TelaViva OLED changes the brightness or the volume of an external monitor from a hardware key, it shows a small floating indicator on that monitor, styled like the native indicator of each system (macOS 27.2 and Windows 11). Many monitors draw their own volume bar but not a brightness bar, so the user adjusts brightness blind. The indicator is optional and has one switch for brightness and one for volume. It lives in a new "On-screen indicator" section on the Keyboard page of Settings, on both platforms.

## User Story

As a person who adjusts an external monitor with the keyboard, I want to see the new brightness or volume on that monitor right away, so that I know what the key did without opening the popup or guessing.

## Problem Statement

Today a consumed volume or brightness key changes the monitor and shows nothing. The key is swallowed (`consume: true`), so the system's own indicator does not appear either (`HardwareKeyRouter.swift:515`; `AppController.cpp:1013-1016`). There is no OSD code on either platform, no `NSPanel`, no non-activating Win32 surface, no read of Reduce Motion, Reduce Transparency, transparency effects or animation settings, and no screen-reader announcement anywhere in the shells.

The Windows side has a second problem. The Windows shell does not route brightness keys (ADR 0021; `KeyboardPage.xaml.cpp:128`), and the follow, dim and restore writes of external monitors all use one untagged `pending_actions` path in the core (`core.rs:1496-1560`). The shell cannot tell a user change followed from the laptop panel from a change made by the laptop's adaptive brightness, by presence protection or by a restore.

## Solution Statement

Each shell owns a single reusable indicator window (ADR 0015: no text in the core) and a small, UI-free logic layer that is unit-tested on its own. The core only stores the two settings.

- **Settings.** `osd_brightness_enabled` (default `true`) and `osd_volume_enabled` (default `false`) in the core `Settings`, validated by serde, persisted in `settings.json` and exposed in the snapshot like `hardware_keys_enabled`. No ABI function, header or ABI version changes: settings travel as JSON.
- **Trigger by call site, not by an origin field.** The controls queue has no origin field (`slider`, `key`, `set_*` carry none), and adding one would change the core and both shells together for no gain. The origin of a change is already known where it enters the shell: only the key path (`HardwareKeyRouter.route` on macOS, `runKeyConsumer` on Windows) calls the indicator. Popup sliders, calibration, follow, adaptive brightness, protection dimming and restores never reach it. A pure `OsdTriggerPolicy` still takes the origin, so the rule is tested as the full table (origin x feature x switch).
- **Value.** After the core accepts the key (`consume: true`), the shell reads the requested value with `queryDraft` and shows it. While the indicator is visible, each `draft_changed` effect and each snapshot re-resolves the value with one pure rule: a draft that exists wins (requested value); with no draft, the confirmed value from the snapshot (`monitors[].brightness|volume.normalized`) is shown; a failed draft falls back to the confirmed value. No new core event is needed.
- **Mute.** The core emulates mute as volume 0 with a remembered level (ADR 0021, ADR 0029). The indicator shows the muted look (slashed speaker, empty bar) whenever the shown volume is 0, which covers mute and volume pressed down to 0, and shows the restored level when the key is pressed again.
- **One instance, no idle work.** One window per platform, created on first use and reused. Each change updates the value and restarts one one-shot hide timer of 1.5 s. A hidden indicator has no timer, no observer and no polling. Reduce Motion and the transparency settings are read at show time, not observed.
- **Windows has no brightness indicator.** Decided by the owner and recorded in the ADR: the Windows shell does not route brightness keys, and follow, dim and restore changes cannot be told apart from adaptive brightness, so there is nothing explicit to show. The Windows Keyboard page therefore has only the volume row, and the Windows shell draws no brightness indicator. `osd_brightness_enabled` stays in the shared core settings (one schema for both platforms, used by macOS); the Windows shell reads it and writes it back unchanged in every full settings save, and never shows or uses it. The ADR names the follow-up that would add it later (a `reason` tag on core `pending_actions` plus a shell check that Windows adaptive brightness is off).

## Relevant Files

Read first: `AGENTS.md`, `ARCHITECTURE.md` (CodeAdvisor Conventions, line 83; sections "External monitor hardware keys and fluid controls" and "core-command-queue"), `docs/styleguide.md`, `adr/0004`, `adr/0005`, `adr/0015`, `adr/0021`, `adr/0029`, `adr/0046`, `adr/0048` (template and why it kept its preference out of the core).

Core and docs:

- `crates/telaviva-core/src/settings.rs` (`Settings`, `deny_unknown_fields` at :21, `hardware_keys_enabled` at :55-57, `yes()` at :215, `Default` at :261-293): add the two fields.
- `crates/telaviva-core/src/core.rs` (`update_settings` arm for `hardware_keys_enabled` at :722-724; `settings_changed` and `bump_camera_generation` at :816-849): add two arms and exclude the OSD fields from the camera-generation bump, as the monitored-display fields already are.
- `crates/telaviva-core/tests/core_contract.rs` (defaults :20-95, old file without a field :206-217, persistence :275-302) and `tests/ffi_contract.rs` (:103-131).
- `api.md` (:36 settings list, :260 hardware-keys paragraph), `ARCHITECTURE.md`, `CHANGELOG.md` (Unreleased), `docs/user-guide.md` (:196-215), `docs/styleguide.md` (new OSD anatomy, tokens and mapping rows), `README.md` (Highlights, Hardware keys line).
- Not touched: `include/telaviva_core.h`, `ABI_VERSION`, `schema_version`, `controls/`, version files.

macOS shell (`native/macos/TelaViva/`):

- `HardwareKeyRouter.swift` (`route` :520-531, `HardwareKeyControlling` :181-184, `processForTesting` :405-413, `HardwareKeyDisplay` :19-33): add an `onKeyHandled` callback after a consumed key. Must not reference `CoreSettings` (ADR 0005; `test-hardware-key-router.sh` compiles it alone).
- `ControlsDriver.swift` (`queryDraft` :166-170, `onDraftChanged` :63-72), `ControlsBridge.swift`, `ManualMonitorControls.swift` (reference only: the popup path that must stay silent).
- `MenuBarController.swift` (`hardwareKeyDisplays` :107/:267, snapshot sink :182-214, `onDraftChanged` wiring :273, `applicationDidFinishLaunching`): owns the OSD controller and feeds it.
- `CoreBridge.swift` (`CoreSettings` :515-597), `SettingsView.swift` (`keyboardTab` :335-383, `load` :404-421, `save` :423-440, `@State` :36), `Localization.swift` (:5-6), `StatusLabel`/`Theme.swift` for tokens.
- `MacDDCController.swift` (:19, :145-171, :235-253): `displayID` per `monitorID`; there is no `NSScreen` mapping today.
- Packaging and tests: `packaging/macos/build-app.sh` (`SOURCES`), `native/macos/TelaViva.xcodeproj/project.pbxproj`, `native/macos/Tests/*.swift`, `tools/tests/test-*.sh`, `.github/workflows/macos.yml` (:43-107).

Windows shell (`native/windows/`):

- `Platform/KeyHook.cpp`, `Platform/KeyRoute.h` (reference only; the hook callback must never call the core or the UI, `IKeyHook.h:16-17`).
- `TelaViva/Host/AppController.cpp` (`runKeyConsumer` :953-1016, draft observer :1193-1205, `routeKeys` :864-909, `onFlyoutState` pattern at `App.xaml.cpp:195`), `Platform/ControlsDriver.{h,cpp}` (`queryDraft` `ControlsDriver.h:55`, `key` :71-75).
- `Platform/DisplayCatalog.{h,cpp}` (`CatalogEntry.hmonitor` :19, set at :290/:299), `Platform/DdcController.cpp` (:153 enumeration on the DDC executor): source of the id-to-`HMONITOR` map.
- `TelaViva/PopupWindow.xaml.cpp` (:119-141, :79-99, :131-132: presenter, `DesktopAcrylicBackdrop`, DWM corners, high contrast) and `TelaViva/Host/PlatformWindow.cpp:16-33`: patterns for the new window.
- `Platform/JsonCodec.{h,cpp}` (:42-66, :900-930), `Platform/SettingsModel.{h,cpp}` (:14-38, :190, :276), `TelaViva/KeyboardPage.xaml.cpp` (:116-174), `TelaViva/Host/SettingRow.{h,cpp}`, `TelaViva/Strings/{en-US,pt-BR}/Resources.resw`, `TelaViva/TelaViva.vcxproj` (:243 compiles `Host\*.cpp`).
- Tests: `Tests/settings_payload.cpp` (:162-230, :195 count 19, :462-491), `Tests/json_codec.cpp` (:294-306, :509-517), `Tests/strings_keys.cpp` (:156, :179, :136 parity), `Tests/TestHarness.h`; `Tests.vcxproj` picks up `*.cpp`; `scripts/build-windows.ps1` runs `tests.exe`.

### New Files

- `adr/0049-on-screen-indicator.md`: the decisions below, the alternatives, the downgrade consequence and why Windows has no brightness indicator and the follow-up that would add one.
- macOS: `native/macos/TelaViva/OsdLogic.swift` (pure: `OsdTriggerPolicy`, `OsdSegments`, `OsdValueResolver`, `OsdPlacement`, `OsdScreenPicker`, `OsdModel` with an injected scheduler; no SwiftUI, AppKit, `Theme` or `CoreSettings`), `native/macos/TelaViva/OsdPanel.swift` (`NSPanel`, SwiftUI content, `OsdController`), `native/macos/Tests/OsdLogicTests.swift`, `tools/tests/test-osd.sh`.
- Windows: `native/windows/Platform/Osd{Policy,Placement,Model}.{h,cpp}` (pure, in the UI-free static library; the slider fraction is in `OsdModel`, since Windows has no segment bar), `native/windows/Platform/MonitorHandles.{h,cpp}` (id to `HMONITOR` map), `native/windows/TelaViva/Host/OsdWindow.{h,cpp}` and `OsdController.{h,cpp}`, `native/windows/Tests/osd_*.cpp`.

## Implementation Plan

### Phase 1: Foundation

Write ADR 0049 first. Add the two settings to the core with tests, then the shell parsers and the Keyboard page rows with strings in both locales. After this phase the switches work and persist but nothing is drawn. Put the pure logic of each platform under test before any window exists: trigger table, value resolver, segments, placement, screen picker and the model with a fake scheduler.

### Phase 2: Core Implementation

Build the window of each platform and the controller that connects the pure model to it: macOS `NSPanel` with glass (`glassEffect` on macOS 26 and later, `NSVisualEffectView` `.hudWindow` before that), Windows WinUI window with extra Win32 styles and acrylic. Add the fade, the single 1.5 s timer, Reduce Motion and Reduce Transparency, the screen reader announcement and the screen or `HMONITOR` choice.

### Phase 3: Integration

Hook the key paths: `onKeyHandled` from `HardwareKeyRouter.route` on macOS, `runKeyConsumer` on Windows, both followed by `queryDraft`. Feed `draft_changed` and the snapshot into the visible indicator. Update the docs, the styleguide and the CHANGELOG, then validate. The Windows work is written here but cannot be built or run on this Mac: mark it as not built here, as earlier Windows work was.

## Step by Step Tasks

### 1. Write ADR 0049

- Create `adr/0049-on-screen-indicator.md` in the layout of ADR 0048. Decisions: settings in the core `Settings`; trigger by call site (no origin field, why); value rule (draft, then confirmed, failed falls back); mute shown as value 0; one reused window and one one-shot timer; macOS panel behavior and glass; Windows WinUI window with extra styles and acrylic driven with `IsInputActive = true`; screen choice by monitor identity with the primary fallback; no brightness indicator and no brightness row on Windows (reason: no brightness key routing, and the follow, dim and restore path is untagged while adaptive brightness is not identifiable), with the follow-up written out; the volume row disabled while keyboard routing is off.
- Alternatives rejected: shell-only preference as in ADR 0048 (the owner asked for core settings; it would avoid the downgrade quarantine, so state this trade-off openly); an `origin` field in the controls queue; a system HUD API (none exists for third-party displays); showing on every change including follow.
- Consequence to state plainly: `Settings` has `deny_unknown_fields`, so a build older than this change renames `settings.json` to `settings.json.corrupt` and resets every setting when it reads a file saved by this one. This is the same note as in CHANGELOG 0.1.5 and 0.1.3 and ADR 0012; repeat it in the CHANGELOG.
- No new network use, no new dependency.

### 2. Core settings and tests

- `settings.rs`: `#[serde(default = "yes")] pub osd_brightness_enabled: bool` and `#[serde(default)] pub osd_volume_enabled: bool`, after `hardware_keys_enabled`; set both in `Default` (`true`, `false`). No `validate()` change (serde enforces the type).
- `core.rs`: two `update_settings` arms with `"setting must be boolean"`; add both keys to the exclusion list beside the monitored-display fields so toggling them does not call `bump_camera_generation()`.
- Tests in `core_contract.rs`: defaults (`true`, `false`); a `settings.json` written without the fields loads with those defaults (old file); persistence round trip through `update_settings` and the file; a non-boolean value is rejected; toggling either field does not change the camera generation. `ffi_contract.rs`: both fields in the snapshot round trip.
- `api.md`: add both to the settings list and a short paragraph under the hardware keys section.

### 3. Shell settings plumbing

- macOS: `CoreSettings` gets `osd_brightness_enabled: Bool?` and `osd_volume_enabled: Bool?`, in `CodingKeys` and always emitted in `json` with `?? true` and `?? false` (ADR 0005 rule). Tests in `CoreBridgeTests.swift`: decode with and without the keys, JSON always contains both, old snapshot gives `true` and `false`. Register the new test functions in its run list.
- Windows: `SettingsSnapshot` and `SettingsDraft` fields, `boolOr(..., true)` and `boolOr(..., false)` in `parseSnapshot`, `draftFromSnapshotSettings`, and both keys in `buildSettingsPayload` (always emitted). Update `settings_payload.cpp` (key list, count 19 to 21, defaults, expected round-trip string in emitted order) and `json_codec.cpp` (basic snapshot, and a snapshot without the fields gives `true` and `false`).

### 4. Strings and Keyboard page rows

- Add to `Localization.swift` (both locales) and both `Resources.resw` files, with the same keys on both platforms:

| Key | en-US | pt-BR |
| --- | --- | --- |
| `osd.title` | On-screen indicator | Indicador na tela |
| `osd.brightness.toggle` (macOS only) | Show when brightness changes | Mostrar ao mudar o brilho |
| `osd.brightness.help` (macOS only) | Most monitors do not show brightness on their own screen. | A maioria dos monitores não mostra o brilho na própria tela. |
| `osd.volume.toggle` | Show when volume changes | Mostrar ao mudar o volume |
| `osd.volume.help` | Leave this off if the monitor already shows the volume on its own screen. | Deixe desligado se o monitor já mostra o volume na própria tela. |
| `osd.footer` (macOS) | Appears on the adjusted monitor. The built-in screen keeps the system indicator. | Aparece no monitor ajustado. A tela integrada continua com o indicador do sistema. |
| `osd.footer` (Windows) | Appears on the adjusted monitor. The laptop screen keeps the Windows indicator. | Aparece no monitor ajustado. A tela do notebook continua com o indicador do Windows. |
| `osd.label.brightness` (macOS only) | Brightness | Brilho |
| `osd.label.volume` | Volume | Volume |
| `osd.caption` (Windows) | {0} · {1} | {0} · {1} |
| `osd.announce.brightness` (macOS only) | Brightness of {0}: {1}% | Brilho do {0}: {1}% |
| `osd.announce.volume` | Volume of {0}: {1}% | Volume do {0}: {1}% |
| `osd.announce.muted` | Volume of {0}: muted | Volume do {0}: mudo |

- macOS `keyboardTab`: a `Section` after "Keyboard controls" and before "Permissions", with two `Toggle` rows (SF Symbols `sun.max` and `speaker.wave.2`), each with its help as a caption, and the footer. `@State`, `load`, `save` and `.onChange` follow `hardwareKeys`. Both rows are disabled while keyboard routing is off (the macOS indicator is only fed by keys); the stored values are kept.
- Windows `KeyboardPage.xaml.cpp`: the same section with `MakeSectionHeader`, one `MakeSettingRow` card for volume with a right-aligned `ToggleSwitch` (Segoe Fluent `E767`) and a `MakeCaption` footer, saving through `draftFromSnapshotSettings` and `buildSettingsPayload`. There is no brightness row (owner decision). The volume row is disabled while keyboard routing is off. `draftFromSnapshotSettings` keeps `osdBrightnessEnabled` from the snapshot and `buildSettingsPayload` emits it unchanged, so a Windows save never changes the macOS-used value. The `osd.brightness.*` strings are not added to the Windows resource files, and the Windows "no Mac wording" and parity tests keep passing.
- Strings parity: add the new keys to the required lists in `strings_keys.cpp` and to the macOS localization test, and check that no Mac wording appears in the Windows file (existing test).

### 5. Pure logic, macOS (`OsdLogic.swift`) with tests

- `OsdTriggerPolicy.shouldShow(origin:feature:displayIsExternal:brightnessEnabled:volumeEnabled:)`: origins `key`, `popup`, `follow`, `adaptive`, `protection`; features `brightness`, `volume`, `mute`. True only for origin `key` on an external display with the matching switch on (`mute` uses the volume switch). The table is the test.
- `OsdSegments.fill(percent:muted:count:)`: 16 segments, each a fraction 0...1. 0% gives none, 41% gives 6 full, one at 0.56 and 9 empty, 100% gives 16 full, muted gives none. Clamp to 0...100.
- `OsdValueResolver.value(draft:draftFailed:confirmed:)`: draft present and not failed gives the draft; otherwise the confirmed value; both absent gives `nil` (do not show).
- `OsdScreenPicker.pick(displayID:available:main:)`: the display ID when it is among the connected displays, else the main display, else `nil`. `OsdController` then maps the number to the `NSScreen` whose `NSScreenNumber` equals it.
- `OsdPlacement.frame(screenFrame:visibleFrame:size:)` in Cocoa coordinates: normal case top right, 12 pt from the right edge of `visibleFrame` and 10 pt below its top (below the menu bar); when `screenFrame.maxY - visibleFrame.maxY < 1` (no menu bar, full screen), centered horizontally on the screen, 10 pt from the top.
- `OsdModel`: `show(_ content: OsdContent)`, `update(value:)`, `hide()`, with an injected `OsdSchedule` (a function of delay and action that returns a cancel closure). `OsdContent` carries the monitor, the kind, the value and the display ID. At most two one-shot timers are armed: the hide timer and the announce timer. Each `show` cancels and re-arms both. Each `update` that changes the value restarts the 1.5 s hide timer and re-arms the announce timer. Firing hides; `hide` leaves no timer; a different monitor or feature reuses the same instance.
- Tests (`OsdLogicTests.swift`, `tools/tests/test-osd.sh`, one CI step in `macos.yml`): the trigger table, segments (0, 41, 100, muted, out of range), resolver (draft, none, failed), placement (top right, full screen, two screen sizes, a screen whose origin is not 0,0), screen picker (found, missing gives main), model (single instance, hide timer restarted on each value change, at most two timers, hide cancels, hidden model schedules nothing).

### 6. Panel and controller, macOS (`OsdPanel.swift`)

- `NSPanel`: `.borderless` and `.nonactivatingPanel`, `ignoresMouseEvents = true`, `hidesOnDeactivate = false`, `level = .statusBar`, `collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .stationary, .ignoreCycle]`, no shadow beyond the glass, `canBecomeKey` and `canBecomeMain` false. Created on first use, reused, `orderOut` after the fade.
- Size 300 pt wide, 18 pt corners, padding 14 top and 16 sides and bottom. Row 1: 30 pt icon circle (`sun.max`, `speaker.wave.2`, `speaker.slash`), title 13 pt semibold with the monitor name under it in 11 pt secondary, percentage at the right in 13 pt with `monospacedDigit()`. Row 2, 12 pt below: 16 segments, 6 pt high, 3 pt gaps, rounded, the partial segment filled proportionally. SwiftUI content in an `NSHostingView`.
- Material: on macOS 26 and later `glassEffect` (or `NSGlassEffectView`); before that `NSVisualEffectView` with `.hudWindow`. With `NSWorkspace.shared.accessibilityDisplayShouldReduceTransparency` true, a solid `windowBackgroundColor` fill instead. Light and dark follow the system appearance.
- Fade: 0.1 s `alphaValue` animation in on show and 0.2 s out on hide, both skipped when `accessibilityDisplayShouldReduceMotion` is true. Both settings are read when the panel is shown.
- Announcement: one `NSAccessibility.post(element: NSApp, notification: .announcementRequested, userInfo: [.announcement: text, .priority: .high])` after 400 ms without a change (a second one-shot timer, alive only while visible), so a held key announces the final value once. No focus change.
- `OsdController`: given the settings (from `core.snapshot.settings`, read at trigger time), the `HardwareKeyDisplay` list and `queryDraft`, it applies the trigger policy, resolves the screen with `OsdScreenPicker` through `displayID`, sets the model and shows the panel. While visible, `onDraftChanged` (hop to main) and each snapshot call `update` with `OsdValueResolver`; when hidden both return at once.
- Add the files to `build-app.sh` `SOURCES` and to `project.pbxproj`. Add `onKeyHandled` to `HardwareKeyRouter` (called on main after `controls.key` returns `consume == true`, with `monitorID`, `displayID`, the feature and whether it was mute) and test it through `processForTesting` in `HardwareKeyRouterTests.swift`: called once per consumed key, not called for a declined key, nothing for the built-in screen.

### 7. Pure logic, Windows (`Platform/Osd*`) with tests

- Same contracts as step 5 in C++, under the names the code uses: `osdShouldShow` (`Platform/OsdPolicy`), `osdResolveValue` and `osdSliderFraction` (`Platform/OsdModel`; Windows has no 16-segment bar, the display-only slider takes the 0...1 fraction, and muted gives 0), `osdPlace(workArea, dpi, sizeDip)` (`Platform/OsdPlacement`), and `OsdModel` (`show(const OsdContent&)`, `update(double)`, `hide()`) with an injected `OsdSchedule`.
- `osdPlace`: width 300 DIP, centered on the work area (`rcWork`, so the taskbar edge is already excluded), bottom edge 16 DIP above the work-area bottom, all scaled by `dpi / 96` and rounded to whole pixels.
- Value shown as a plain number with no `%`; the muted look when the value is 0.
- `MonitorHandles`: a mutex-guarded map `monitorId -> HMONITOR`, replaced after each enumeration in `DdcController` (`refreshOnExecutor`), read by the controller. `resolve(id, isValid, primary)` returns `primary` when the id is unknown, the handle is `0`, or `isValid` is false for it (`GetMonitorInfo` fails in the shell). The validity check is injected so it can be tested.
- Tests `osd_policy.cpp`, `osd_placement.cpp` (100%, 125% and 175% scale, a work area with a taskbar on the left, one that starts at a negative x, auto-hide taskbar meaning a full work area), `osd_model.cpp` (including the slider fraction), `osd_monitor_handles.cpp` (known id, unknown id gives primary, stale handle gives primary). Not built or run on this Mac.

### 8. Window and controller, Windows (`Host/OsdWindow`, `Host/OsdController`)

- `OsdWindow`: a WinUI `Window` created once, with `OverlappedPresenter` (not resizable, no border or title bar, always on top, `IsShownInSwitchers(false)`), then `SetWindowLongPtr` adds `WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TRANSPARENT`. Show with `ShowWindow(SW_SHOWNOACTIVATE)` and `SetWindowPos(HWND_TOPMOST, SWP_NOACTIVATE)`. The window never takes focus.
- 300 DIP wide, DWM rounded corners (`DWMWCP_ROUND`, as `PopupWindow`; the app sets no radius of its own), margins 10, 16 and 12 DIP. Row 1: 12 DIP secondary caption `osd.caption` ("<monitor> · Volume"). Row 2: 18 DIP Segoe Fluent icon (`E767` speaker, `E74F` muted), a display-only `Slider` (`IsHitTestVisible=false`, `IsTabStop=false`, and the Raw accessibility view for the glyph and the slider only, so the caption and the value stay in the UIA tree) and the value in 14 DIP. Height from measured content, converted with the monitor DPI (`GetDpiForMonitor`; the app is PerMonitorV2).
- Backdrop: drive `DesktopAcrylicController` with a `SystemBackdropConfiguration` whose `IsInputActive` stays `true`, because the stock `DesktopAcrylicBackdrop` falls back to a solid color on a window that is never active. Opaque fill when high contrast is on, when `UISettings.AdvancedEffectsEnabled` is false (transparency effects off), or when the controller cannot be created. Dark and light follow the system theme, as in `PopupWindow`.
- Fade-out through a `Storyboard` on the root opacity, 150 ms, skipped when `UISettings.AnimationsEnabled` is false. There is no fade-in: the window appears at once. Both settings are read at show time.
- Screen reader: `FrameworkElementAutomationPeer::FromElement(caption).RaiseNotificationEvent(ActionCompleted, ImportantMostRecent, text, L"osd")` after the same 400 ms debounce. No focus change.
- `OsdController` (UI thread): applies the trigger policy and the settings, resolves the `HMONITOR` through `MonitorHandles`, positions with `osdPlace`, and updates the model. It is created lazily on the first trigger. Marshal from the key consumer with the `onFlyoutState` pattern (`App.xaml.cpp:195`). The hide timer is a one-shot `DispatcherQueueTimer`, stopped while hidden.
- `runKeyConsumer`: after `controls->key` returns `consume == true` with an owner, call `queryDraft(owner)` on the consumer thread (confirm in `ControlsDriver.cpp` that it is safe there, like `key`) and post the result to the controller. The draft observer (`AppController.cpp:1193-1205`) and `publish` also post an update, but only while the controller reports visible (an atomic flag), so nothing runs while hidden.
- No brightness path: the Windows `OsdController` handles the volume feature only (volume up, down and mute). `OsdPolicy` still takes a feature argument so the shared trigger table is tested the same way on both platforms, and returns false for brightness on Windows.
- Add the files to `TelaViva.vcxproj` and `Platform.vcxproj` where globs do not already cover them.

### 9. Documentation

- `docs/styleguide.md`: a new "On-screen indicator" anatomy section for both platforms (sizes, corners, margins, rows, segments, timing, placement, reduced motion and transparency, announcement); a palette note that the OSD uses system materials and no new color; platform mapping rows for the indicator (macOS `NSPanel` and `OsdController`, Windows `OsdWindow` and acrylic), and the Keyboard page description (section, rows, disabled state). The styleguide is updated with every UI change on both platforms (AGENTS.md).
- `docs/user-guide.md` (Keyboard and hardware keys): what the indicator is, the two switches and their defaults, when it appears, what it never shows for (popup, built-in screen, switch off), mute, per-platform screen placement, and that Windows has the volume indicator only, with the reason.
- `CHANGELOG.md` Unreleased > Added, with the downgrade note. `README.md` highlights, `ARCHITECTURE.md` section, `api.md` (step 2).

### 10. Run the Validation Commands

Run everything below, then record in this spec which checks were only automated and which are the hardware checks. Closed by the owner on 2026-12-08; the check was not run by the assistant.

## Testing Strategy

### Unit Tests

Both platforms, the same cases (Swift standalone `swiftc` tests, C++ `tests.exe`):

- Settings: defaults `true` and `false`; persistence; a snapshot or file without the fields; wrong type rejected (core); `json` always emits both (macOS), `buildSettingsPayload` emits both (Windows).
- Trigger table: origin (key, popup, follow, adaptive, protection) x feature (brightness, volume, mute) x switch (on, off) x display (external, built-in). Only key on an external display with the matching switch is true; mute follows the volume switch.
- Segments (macOS, `OsdSegments.fill`): 0%, 41% (6 full and one partial at 0.56), 100%, muted, out-of-range clamp. Windows has no segment bar; its slider fraction (`osdSliderFraction`: 0...1, muted gives 0, out-of-range clamp) is tested in `osd_model.cpp`.
- Value resolver: draft wins, no draft uses the confirmed value, failed draft uses the confirmed value, nothing known gives no indicator.
- Placement: macOS top right 12 pt from the edge and 10 pt below the menu bar, full screen centered at the top, a screen with a non-zero origin; Windows centered above the work area at 100%, 125% and 175%, taskbar on another edge, negative-origin monitor.
- Screen or `HMONITOR` choice: known monitor, unknown id or stale handle gives the primary or main screen.
- Model: one instance reused, each change to the value restarts the 1.5 s hide timer, at most the hide and announce timers, hide cancels them, a hidden model schedules nothing.
- Router hook (macOS): callback fires once per consumed key and never for a declined key.

### Integration Tests

- Existing `test-core-bridge.sh`, `test-hardware-key-router.sh`, `test-update-checker.sh` and the other standalone scripts still pass; the Windows `key_route`, `json_codec`, `settings_payload`, `strings_keys` tests still pass (CI or a Windows machine only).
- Rust: full `cargo test` including the contract tests.

### Edge Cases

- Key held down: dozens of repeats update the same window and give one announcement, one hide timer.
- Volume key on a monitor that is not the default output: the key passes through, no indicator (macOS and Windows both).
- Mute and unmute: slashed speaker and empty bar, then the restored level; volume pressed down to 0 looks the same.
- A DDC write that fails: the indicator returns to the confirmed value.
- The monitor is unplugged or its handle is stale while the indicator is up: falls back to the primary screen, no crash.
- Reduce Motion, Reduce Transparency, transparency effects off and high contrast: no animation, opaque fill.
- Switch turned off while the indicator is visible: it finishes its normal hide; no new one appears.
- Settings from an older file (no fields): brightness on, volume off.
- Display asleep (`display_awake` false): the key is not routed, so nothing shows.

## Acceptance Criteria

- Two persisted settings, `osd_brightness_enabled` (default `true`) and `osd_volume_enabled` (default `false`), reach both shells through the snapshot, with an old file giving those defaults.
- The Keyboard page of both apps has the "On-screen indicator" section after the keyboard controls, in en-US and pt-BR, with the texts of the table in step 4.
- On macOS, a brightness, volume or mute key routed to an external monitor shows the indicator on that monitor's screen when its switch is on, and never for the popup, the built-in screen, the other origins or a switch that is off.
- On Windows, the volume and mute keys do the same on the monitor's `HMONITOR`. Windows has no brightness row and no brightness indicator, and a Windows save leaves `osd_brightness_enabled` unchanged.
- The indicator is a single reused window; it fades out 1.5 s after the last change, without animation under Reduce Motion, and opaque under Reduce Transparency or with transparency effects off.
- The value shown is the requested value, then the confirmed one, and returns to the confirmed value after a failed write.
- A screen reader hears "Brightness of <monitor>: 41%" (or the pt-BR text) without focus moving.
- Nothing runs while the indicator is hidden: no timer, no polling, no observer.
- ADR 0049 exists; the styleguide, user guide, `api.md`, `ARCHITECTURE.md`, README and CHANGELOG are updated; the CHANGELOG states the downgrade effect.
- All automated checks pass on macOS; the Windows code and tests are written and flagged as not built or run here.

## Validation Commands

```sh
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
export PATH="/opt/homebrew/opt/rustup/bin:$PATH"
cargo fmt --all -- --check
cargo clippy --workspace --all-targets --locked -- -D warnings
cargo test --workspace --all-targets --locked -- --skip bundled_runtime_executes_pinned_model_on_cpu
cargo test --offline -p telaviva-core --test version_consistency
for t in tools/tests/test-*.sh; do /bin/sh "$t" || echo "FAIL $t"; done
scripts/build-macos.sh
```

Typecheck every app source with `swiftc -typecheck` as `packaging/macos/build-app.sh` does. Windows, on a Windows 11 machine only: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-windows.ps1` (builds the app and runs `tests.exe`).

Manual checks on the built macOS app, to run by the owner: both switches off and on; a brightness key and a volume key on an external monitor; mute and unmute; the indicator on the correct screen of two monitors; popup slider changes show nothing; dark and light; Reduce Motion and Reduce Transparency; VoiceOver announcement. Closed by the owner on 2026-12-08; the check was not run by the assistant.

## Clarification Needed

1. **Windows brightness (decided by the owner).** Windows has no brightness row and no brightness indicator: the shell cannot tell follow, adaptive brightness, protection and restore apart, and no explicit brightness action exists. The setting stays in the core for macOS. The follow-up (a `reason` tag on `pending_actions` plus an adaptive-brightness check) is left to a later change.
2. **Downgrade effect (accepted by the owner).** The fields are in the core `Settings`, so an older build resets all settings on reading a newer file (`deny_unknown_fields`). Stated in the ADR and the CHANGELOG.
3. **Rows while keyboard routing is off.** The indicator only follows keys the app routes, so its rows are disabled while "Keyboard controls" is off, with the values kept. Default: disable. Alternative: leave them enabled.
4. **Mute announcement and look at volume 0.** Muted and volume 0 look the same, and the announcement says "muted" at 0. Default: as written. The core does not expose a separate mute flag to the shell.
5. **Full-screen detection on macOS.** The panel treats a screen with no menu bar inset as full screen. A menu bar set to hide automatically gets the same top-center placement. Default: accept, since the system indicator does the same. Needs a check on hardware. Closed by the owner on 2026-12-08; the check was not run by the assistant.

## Implementation Status

- [x] 1. ADR 0049 written.
- [x] 2. Core settings and tests (fmt, clippy and 642 workspace tests pass).
- [x] 3. Shell settings plumbing: macOS tested by test-core-bridge.sh; Windows written, not built or run here. Closed by the owner on 2026-12-08; the check was not run by the assistant.
- [x] 4. Strings and Keyboard page rows: macOS typechecked; Windows written, not built or run here (volume row only). Closed by the owner on 2026-12-08; the check was not run by the assistant.
- [x] 5. Pure logic, macOS: OsdLogic.swift, 31 standalone test scripts pass including test-osd.sh.
- [x] 6. Panel and controller, macOS: OsdPanel.swift, onKeyHandled hook and MenuBarController wiring; app typechecks and scripts/build-macos.sh builds; the built app was not opened. Closed by the owner on 2026-12-08; the check was not run by the assistant.
- [x] 7. Pure logic, Windows: 29 tests of osd_policy, osd_placement, osd_model and osd_monitor_handles compiled with clang on macOS and passed; the Windows build itself was not run. Closed by the owner on 2026-12-08; the check was not run by the assistant.
- [x] 8. Window and controller, Windows: OsdWindow, OsdController, AppController hook and the monitor handle map written; not built or run here. Closed by the owner on 2026-12-08; the check was not run by the assistant.
- [x] 9. Documentation.
- [x] 10. Hardware checks (see the list in the ADR and in Notes). Closed by the owner on 2026-12-08; the check was not run by the assistant.

Deviations from the plan: the hook passes only key-down events (including autorepeat) to the indicator, never key-up; OsdDependencies has no displays member because the screen comes from the key's display ID; OsdController is created at launch on the main thread; the Windows window uses GetDpiForMonitor with a pragma link to Shcore.lib.

Names and details as built. macOS: the value rule is `OsdValueResolver.value(draft:draftFailed:confirmed:)`, the screen choice is `OsdScreenPicker.pick(displayID:available:main:)`, the segments are `OsdSegments.fill(percent:muted:count:)`, and the model has `show(_ content:)`, `update(value:)` and `hide()`. Windows: the trigger is `osdShouldShow` (`Platform/OsdPolicy`), the value rule is `osdResolveValue` and the slider fraction is `osdSliderFraction` (both in `Platform/OsdModel`), and the placement is `osdPlace` (`Platform/OsdPlacement`). There is no `Platform/OsdSegments` and no `Tests/osd_segments.cpp`: Windows has no segment bar, so the segment fill exists on macOS only. Windows font sizes and margins are DIP, and its corners are DWM's rounded corners, not a radius the app sets. Fades: macOS 0.1 s in and 0.2 s out; Windows 150 ms out, with no fade in.

## Notes

- No new dependency, no new network use. No change to the C header, the ABI version or the settings schema version.
- The Windows `DesktopAcrylicBackdrop` shortcut is deliberately not used (see step 8): on a window that never becomes active it paints a solid fallback.
- `glassEffect` needs the macOS 26 SDK at build time; the `NSVisualEffectView` branch keeps macOS 14 and 15 working. Both branches need a look on real hardware. Closed by the owner on 2026-12-08; the check was not run by the assistant.
- Held-key repeats can arrive faster than the display refresh; the model only stores the last value and the view redraws from it, so no queue builds up.
- Hardware checks, not covered by any test: monitors with different scales on Windows; full-screen apps on macOS and Windows; a taskbar on another edge or set to hide automatically; a monitor unplugged while the indicator is visible; acrylic and glass actually rendering on a never-active window; two external monitors with one default audio output; VoiceOver and Narrator speech; light appearance and Increase Contrast. Also: click-through on Windows (WS_EX_TRANSPARENT without WS_EX_LAYERED), the acrylic backdrop during the fade, and whether a never-activated WinUI window renders through ShowWindow alone. Closed by the owner on 2026-12-08; the check was not run by the assistant.

# Chore: Create the styleguide and apply the macOS 27 / Windows design (macOS now, Windows done on 2026-12-08)

## Chore Description

The owner supplied a design board, `/Users/cassio/Downloads/TelaViva OLED — macOS 27 e Windows.html`, with 15 mock-ups in pt-BR: macOS (Settings pages General, Protection, Keyboard, Automatic brightness, Advanced, About; the menu-bar popup, and the popup while the built-in screen is protected) and Windows (flyout, flyout in low light, Settings pages General, Keyboard, Automatic brightness, Advanced, About). The request has two parts:

1. **Update the project styleguide.** The repository has no styleguide today (no file, and no mention in `AGENTS.md`, `ARCHITECTURE.md`, `docs/` or `adr/`; the only visual record is the palette in `assets/branding/README.md`). This chore creates `docs/styleguide.md` as the single written source for the visual language the board defines, and links it from `README.md`, `AGENTS.md` and `ARCHITECTURE.md`.
2. **Implement the design.** The owner scoped the work: the macOS and Windows tasks both stay listed in this plan, but **only the macOS tasks are implemented on this Mac**; the Windows tasks were done later, on 2026-12-08 (section 6). Closed by the owner on 2026-12-08; the check was not run by the assistant. This follows AGENTS.md ("applies to both platforms ... unless the owner explicitly scopes a task to one platform") and the ADR 0044 handoff precedent: the Windows work is recorded as a handoff, not dropped.

What the board defines (decoded from the file: each board is a nested bundle, so the real markup was read after unpacking its manifest):

- **Palette.** Dark surfaces: window `#1E1E20`, sidebar `#262629`, grouped card `rgba(255,255,255,.045)` with a 1 px `rgba(255,255,255,.07)` inner stroke and 12 pt radius, row dividers `rgba(255,255,255,.07)`. Accent (switches, selected sidebar row, protection slider fill) `#0A84FF`. Primary text `rgba(255,255,255,.9)`, secondary text `rgba(235,235,245,.62)`. **Positive status** (detected, granted, up to date, calibrated, in use) is the cyan dot `#5EC8F2`, 8 pt, with text; it replaces the green checkmark symbols used today. Sidebar tile colors are unchanged from `SettingsTab.tileColor` (`#8E8E93`, `#FF4D6A`, `#8E8E93`, `#E39A0B`/`#FFB224`, `#7B3FF2`, `#636366`).
- **Type.** SF Pro (Inter in the mock): 15 pt semibold page title in a 52 pt bar, 13 pt semibold section headings indented 12 pt, 13 pt row title, 11 pt secondary description under the title, 22 pt bold app name on About, tabular digits for values.
- **Controls.** Pill buttons 24 pt high; text field plus stepper (44 pt field, 16 pt stepper) with a unit suffix for bounded whole numbers; 38 x 22 pt switch in Settings, 26 x 15 pt mini switch in the popup; 4 pt slider with a 22 x 14 pt thumb for secondary sliders.
- **Popup (macOS).** A 344 pt wide, 18 pt radius material panel. Header: app icon, "TelaViva OLED", a status dot with the camera state, a 28 pt circular refresh button. One 14 pt radius card per display: 26 pt circular display icon, name (13 pt semibold) with an optional 11 pt subtitle ("Segue a tela do MacBook"), a "Proteger" label with a shield glyph and the mini switch, then a **28 pt capsule slider** with the symbol drawn inside the track and the percentage at the right, then the "Brilho na proteção" caption with its value over a thin slider. A locked built-in slider is dimmed and followed by a line "Bloqueado enquanto a tela está protegida."; a failed write shows "Não foi possível aplicar; exibindo o valor confirmado." Footer: menu-style rows "Ajustes do TelaViva…" (⌘,) and "Encerrar o TelaViva" (⌘Q) instead of the two icon buttons; the camera state moves to the header.
- **Settings structure (macOS).** Page content already matches the board in order and wording for General, Advanced and Automatic brightness. Differences to apply: Protection is regrouped into five sections (OLED protection; Presence check; Keep awake; Lock; Monitors in protection); the lock wait and the two key steps become number field + stepper with a unit instead of sliders; Keyboard gets a separate "Permissions" section whose rows show a status dot, "Granted"/"Not granted" and an "Open Settings" button; About gets the centered identity block (icon, name, version, copyright and license line), an Updates row with a status dot and "Last checked", and an About section with "Third-party components" (Licenses…) and "Project site" (Open) rows; status text elsewhere uses the cyan dot.

Decisions and limits, so the implementer does not have to guess:

- **System controls stay system controls.** The board is an HTML rendition of how macOS 27 draws a grouped `Form`. The Settings pages keep `Form` with `.formStyle(.grouped)`, `Picker`, `Toggle`, `Slider`, `Stepper` and `Button`; macOS draws the pills, cards and switches. Only what SwiftUI does not provide is drawn: the status dot, the number-field-plus-stepper row, and the popup's capsule slider and card chrome.
- **Request-permission buttons are kept.** The board shows only the granted state, with a disabled "Open Settings". The existing "Request permission" button stays while a permission is not granted (it is the only way to trigger the macOS prompt); once granted both buttons are disabled, as today.
- **"Licenses…" opens the bundled folder, not a web page.** `packaging/macos/build-app.sh` already copies the notices to `Contents/Resources/ThirdPartyLicenses/`. The button reveals that folder in Finder with `NSWorkspace`. AGENTS.md allows no network use besides the update check, so no link is fetched.
- **"Last checked" needs the check time.** `UpdateChecker` keeps `lastAttempt`/`settledAt` privately; the About page needs the time of the last settled check, exposed read-only.
- **Behavior does not change.** No setting, core, C ABI, `api.md`, dependency or network change. Value ranges stay 1...60 s (lock wait), 1...15 pt (key steps), 1...100 % (new calibration point), 1...50 % (protection brightness).
- **Strings.** All new text goes into `Localization.swift` in en-US and pt-BR, with the pt-BR text taken from the board.

## Relevant Files

macOS (implemented in this chore):

- `native/macos/TelaViva/SettingsView.swift`: regroups the Protection page (:175-289), replaces the lock-wait slider (:240-243) and key-step sliders (:328-335) with the stepper row, moves permissions into their own section (:337-351, `permissionRow` :359-378), swaps the green/`xmark` permission symbol for the status dot, restyles the camera and inference status lines (:300, :519-526).
- `native/macos/TelaViva/SettingsNavigation.swift`: unchanged colors; only touched if the board's Automatic brightness tile `#E39A0B` is chosen over the current `#FFB224` (see Notes).
- `native/macos/TelaViva/AmbientBrightnessView.swift`: monitor status row (:68-74) uses the status dot; calibration points indented under the monitor row (`CalibrationPanel` :98-224); the add row keeps its `Stepper`, now through the shared stepper row with a "%" unit.
- `native/macos/TelaViva/AboutView.swift`: new identity block, Updates row with status dot and last-check line, About section (third-party components, project site); removes the old project link and architect rows (the author moves into the copyright line).
- `native/macos/TelaViva/UpdateChecker.swift`: exposes the time of the last settled check.
- `native/macos/TelaViva/MonitorPopup.swift`: new header, footer rows and card chrome (:27-223).
- `native/macos/TelaViva/BuiltInCardView.swift`: same card chrome and capsule slider for the built-in card; keeps its notice and locked-slider line (:34, :74-75).
- `native/macos/TelaViva/PopupLayout.swift`: popup width, card spacing, `chromeHeight` and `estimatedCardHeight` constants updated to the new layout.
- `native/macos/TelaViva/Localization.swift`: new keys, en-US and pt-BR (list under Step 4).
- `native/macos/TelaViva/MenuBarController.swift`: the popover content size follows the new popup width (check where it reads 360).
- `native/macos/Tests/PopupLayoutTests.swift`, `native/macos/Tests/UpdateCheckerTests.swift`, `native/macos/Tests/SettingsNavigationTests.swift`: updated for the new constants, the exposed time, and the tile colors if they change.
- `packaging/macos/build-app.sh`: the `SOURCES=(...)` list at :46 names every Swift file; add each new file or the build fails.
- `.github/workflows/macos.yml`: one step per `tools/tests/test-*.sh`; add the new test steps.
- `native/macos/TelaViva.xcodeproj/project.pbxproj`: confirm with `grep -c SettingsView native/macos/TelaViva.xcodeproj/project.pbxproj`; add the new files only if the project lists Swift files by name.

Documentation:

- `README.md`, `AGENTS.md` (Project map), `ARCHITECTURE.md` (new dated section; the sections at :312 and :439 describe the old popup and Settings layout and gain a pointer), `docs/user-guide.md` (screenshots or descriptions of the popup and Settings that change), `CHANGELOG.md` (`Unreleased`, Changed), `assets/branding/README.md` (point to the styleguide for the palette).

Windows (listed; done on 2026-12-08, see section 6):

- `native/windows/TelaViva/GeneralPage.xaml`, `KeyboardPage.xaml`, `AutomaticBrightnessPage.xaml`, `AdvancedPage.xaml`, `AboutPage.xaml` (+ `.xaml.cpp/.h`): the five Settings boards.
- `native/windows/TelaViva/PopupWindow.xaml`, `TrayMenuWindow.xaml`, `MonitorCard.xaml`: the flyout boards, including the low-light variant.
- `native/windows/TelaViva/Strings/en-US/*.resw`, `Strings/pt-BR/*.resw`: any new text.
- `native/windows/Platform/SettingsModel.cpp/.h` and `native/windows/Tests/`: only if the new Windows pages need model or test changes.

### New Files

- `docs/styleguide.md`: the styleguide (tokens, type, controls, popup and Settings patterns, per-platform mapping, accessibility rules, how to add a screen).
- `adr/0046-visual-language-and-styleguide.md`: records the decision (system controls kept, custom pieces limited to the list above, positive status color, macOS first, with the Windows handoff closed on 2026-12-08).
- `native/macos/TelaViva/Theme.swift`: `Theme` tokens (status colors, popup metrics), `StatusDot`, `StatusLabel`, `StepperRow` (number field + stepper + unit) and the pure clamp/parse helper it uses.
- `native/macos/TelaViva/CapsuleSlider.swift`: the popup's 28 pt capsule slider (drag, keyboard arrows, VoiceOver adjustable action, disabled look).
- `native/macos/Tests/ThemeTests.swift` and `tools/tests/test-theme.sh`: stepper clamp/parse tests, in the pattern of `test-popup-layout.sh`.
- `native/macos/Tests/CapsuleSliderTests.swift` and `tools/tests/test-capsule-slider.sh`: value-from-position, step and clamp tests for the slider's pure math.

## Step by Step Tasks

Create a branch first: the working tree already holds 48 uncommitted files from the `masked-face-detection-and-lock-on-absence` work, which this chore must not mix with (`git switch -c` from a clean commit, or stash, with the owner's agreement).

### 1. Styleguide, ADR and index links (documentation first)
- [x] Write `docs/styleguide.md` in en-US from the board: palette table (token, hex, use), type scale, spacing and radii, control specs, status colors and when each applies, popup anatomy, Settings page anatomy, copy rules (sentence case, pt-BR/en-US pairs, ellipsis on buttons that open a window), accessibility rules (every custom control keeps the label, hint and keyboard path of the system control it replaces; minimum 24 pt hit target; color never the only signal, the status dot always has text). Include a "Platform mapping" table: token, macOS implementation, Windows implementation (Windows column first a placeholder, filled in on 2026-12-08).
- [x] Write `adr/0046-visual-language-and-styleguide.md` (Status Accepted, Date 2026-12-08, Feature this chore): Context (no styleguide; board delivered), Decision (list under "Decisions and limits" above), Alternatives (draw every control by hand to match the board pixel for pixel: rejected, breaks system appearance, Dynamic Type and accessibility; keep the old green/`xmark` status: rejected, board specifies the cyan dot), Consequences (macOS first, Windows handoff below).
- [x] Link the styleguide from `README.md`, `AGENTS.md` Project map, `assets/branding/README.md` and `ARCHITECTURE.md`; add the `ARCHITECTURE.md` section "Visual language - 2026-12-08" and a pointer from :312 and :439.

### 2. macOS foundation: `Theme.swift` and `CapsuleSlider.swift`
_Done 2026-12-08. Deviation: `swiftc` from the Command Line Tools cannot expand the SwiftUI `@State` macro, so the pure helpers moved to `StepperValue.swift` and `CapsuleSliderMath.swift` (SwiftUI-free) and the two test scripts compile only those; the four files are in `SOURCES` and in `project.pbxproj`._
- [x] `Theme`: `statusOK = 0x5EC8F2`, `statusWarning` (system orange), `statusError` (system red), popup metrics (width 344, card radius 14, panel radius 18, capsule height 28, mini switch 26 x 15), a `Color(hex:)` helper (reuse the conversion now inline in `SettingsSidebarTile`).
- [x] `StatusDot(kind)` and `StatusLabel(kind, text)` (8 pt dot, text always present, `accessibilityElement(children: .combine)`).
- [x] `StepperRow`: `LabeledContent` with a right-aligned numeric `TextField` (44 pt, `.monospacedDigit()`), a `Stepper` without label, and the unit text; a pure `StepperValue.clamp(_:range:)` and `StepperValue.parse(_:range:fallback:)` that keep the last valid value on bad input and clamp out-of-range input; accessibility label is the row title, value announced with the unit.
- [x] `CapsuleSlider`: `Binding<Double>`, range, symbol, step, `isLocked`; draws track, fill, symbol inside the left end and the value label outside; drag sets the value from the pointer position; arrow keys and `accessibilityAdjustableAction` step by 1; `isLocked` dims to 55 % and ignores input; calls `onEditingChanged` exactly like `Slider` so `ManualMonitorControls.setEditing` keeps working.
- [x] Add both files to `SOURCES=(...)` in `packaging/macos/build-app.sh`.

### 3. macOS Settings pages
- [x] Protection: sections in this order with these headers: "OLED protection" (presence toggle with its help line, screensaver toggle), "Presence check" (threshold slider with the monitored-display caption, monitored display picker with its help, battery toggle, check and return interval sliders, threshold help as the section footer), "Keep awake" (toggle, status lines with `StatusLabel`, permission buttons while needed), "Lock" (toggle, wait as `StepperRow` 1...60 s, help as footer), "Monitors in protection" (as today). Keep every `.disabled` rule and the `save()`/direct-write paths unchanged.
- [x] Keyboard: "Control by keyboard" section keeps the toggle and status line; brightness and volume steps become `StepperRow` 1...15 pt, still disabled while the toggle is off, with the footer "The step goes from 1 to 15 points per press."; a separate "Permissions" section with one row per permission: `StatusLabel` (granted = `statusOK`, not granted = secondary), Request and Open Settings buttons, both disabled once granted; footer "macOS asks for both permissions the first time the routing is turned on."
- [x] Automatic brightness: monitor status via `StatusLabel`; calibration points indented, point text with tabular digits and "→"; add row through `StepperRow` (1...100 %) plus the Add button.
- [x] Advanced: camera state via `StatusLabel` instead of the `camera` symbol; "In use" line for the inference device via `StatusLabel`; warning notice keeps the orange triangle.
- [x] About: identity block (96 pt icon with shadow, 22 pt bold name, version, 11 pt "© 2026 Cássio de Freitas e Silva. MIT License."), Updates section (status dot row from `statusLine`, "Last checked: ..." line, Check now and Open release buttons), About section ("Third-party components" with the subtitle "ONNX Runtime, YuNet and RetinaFace models" and a "Licenses…" button that reveals `Bundle.main.resourceURL/ThirdPartyLicenses` in Finder, "Project site" with `github.com/ksfreitas/telaviva-oled` and an "Open" button). Expose the last settled check time from `UpdateChecker` and format it relative ("today, 22:15") with `RelativeDateTimeFormatter`/`DateFormatter` in the app locale.

### 4. macOS popup
- [x] Rebuild `MonitorPopup` header (icon, title, camera state with `StatusDot` using `statusOK` for "face detected", secondary for the other states; circular refresh button 28 pt with the existing help and `core.refresh(); refreshDisplays()`), footer menu rows (`gearshape` + "Settings…" + ⌘, ; `power` + "Quit TelaViva" + ⌘Q, same shortcuts and actions), width 344.
- [x] Rebuild the card chrome shared by `MonitorControls` and `BuiltInCardView` (14 pt radius, 26 pt circular icon, name and optional subtitle, "Protect" label with shield and the mini switch only when presence or screensaver protection is on, as today), `CapsuleSlider` for brightness and volume (symbols `sun.max` and `speaker.wave.2` inside the track), the thin protection-brightness slider with its caption and value (1...50), the locked line for the built-in card (`builtin.slider.disabledWhileProtected`) and the failure line (`controlFailed`). Keep `reportPopupCardHeight`, the 3-card scroll rule, the unavailable `Label` and the `ContentUnavailableView` empty state.
- [x] Update `PopupLayout` constants (`chromeHeight`, `estimatedCardHeight`) to the measured heights, and `MenuBarController` popover width.
- [x] New and changed string keys (en-US / pt-BR): `popup.protect` "Protect"/"Proteger", `popup.footer.settings` "TelaViva Settings…"/"Ajustes do TelaViva…", `popup.footer.quit` "Quit TelaViva"/"Encerrar o TelaViva", `protection.section.oled` "OLED protection"/"Proteção OLED", `protection.section.keepAwake` "Keep awake"/"Manter ativo", `settings.permissions.title` "Permissions"/"Permissões", `hardwareKeys.openSettings` "Open Settings"/"Abrir Ajustes", `about.copyright`, `about.update.lastChecked` "Last checked: {0}"/"Última verificação: {0}", `about.section.title` "About"/"Sobre", `about.thirdParty.title` "Third-party components"/"Componentes de terceiros", `about.thirdParty.detail`, `about.thirdParty.licenses` "Licenses…"/"Licenças…", `about.site.title` "Project site"/"Site do projeto", `about.site.open` "Open"/"Abrir". Reuse existing keys where the wording already matches the board; do not rename existing keys.

### 5. macOS tests, build and manual check
_Done; the manual check was not run. The whole app type-checks with Xcode's `swiftc` (only the existing `Sendable` warning) and every `tools/tests/test-*.sh` passes. `scripts/build-macos.sh` could not run here (no `cargo` on this Mac), and the visual, VoiceOver and keyboard checks were not run. Closed by the owner on 2026-12-08; the check was not run by the assistant. The stale `SettingsWindowLayoutTests` (760) was updated to 900 x 720 with the sidebar. The popup tooltips (ADR 0038) were restored after review._

Sidebar widened to 240 pt by default (min 200, max 320) after review, because 'Brilho automático' was truncated at 144 pt.

- [x] Write `ThemeTests.swift` (clamp at both ends, parse of "", "abc", "007", "99" with range 1...15, fallback kept on bad input) and `CapsuleSliderTests.swift` (value from x for 0, 50, 100 %, clamp outside the track, step by arrows, locked ignores input); add `tools/tests/test-theme.sh`, `tools/tests/test-capsule-slider.sh` and the steps in `.github/workflows/macos.yml`.
- [x] Update `PopupLayoutTests`, `UpdateCheckerTests` (exposed time) and `SettingsNavigationTests` (only if tile colors change).
- [x] Build with `scripts/build-macos.sh`, open the app, and check each page against its board in light and dark appearance, at the fixed 900 x 720 window, with VoiceOver on the popup sliders and the stepper rows, keyboard-only through the popup, and with Increase Contrast and Reduce Transparency on. Record what was and was not checked in the ADR consequences (hardware-style checks are recorded as not run, as AGENTS.md requires). Closed by the owner on 2026-12-08; the check was not run by the assistant.
- [x] `CHANGELOG.md`: add under `Unreleased` > Changed: new styleguide, macOS popup and Settings visual refresh; Windows done on 2026-12-08 (section 6).

### 6. Windows tasks (done 2026-12-08 by specs/archived/windows-layout-from-design-board/spec.md)
Each item mirrors a macOS item above with Windows 11 Fluent controls (WinUI 3 `ToggleSwitch`, `Slider`, `NumberBox` with spin buttons, `ComboBox`, `Button`), using the board's Windows boards as the reference (accent `#4CC2FF` thumb on the Windows sliders in the board, 8 pt radius cards, 1100 pt wide pages).
- [x] General page: `GeneralPage.xaml` to the "Windows - Geral (rolagem inteira)" board (full-scroll page, section order and wording). Done 2026-12-08 on Windows: the status dot on the General status lines. Done 2026-12-08 by specs/archived/windows-layout-from-design-board/spec.md. Visual hand checks were not run. Closed by the owner on 2026-12-08; the check was not run by the assistant.
- [x] Keyboard page: volume key step as `NumberBox` 1...15 pt (Windows does not route brightness keys, so it has no brightness step); permissions section is not applicable on Windows, keep the status lines on the status-dot pattern. Done 2026-12-08 on Windows: the volume key step is a `NumberBox` 1 to 15 pt; the status lines use the status dot. Windows has no Permissions section, so none was added.
- [x] Automatic brightness page: Laptop wording on Windows (called Notebook in pt-BR), status dot per monitor, calibration points and add row. Done on Windows (checked in the code on 2026-12-08): the Laptop/Notebook wording, the status dot on the Automatic brightness status lines, the calibration points (a recalibrate and a remove button per point) and the add row (`NumberBox` 1 to 100 % with an Add button).
- [x] Advanced page: camera and inference device rows, status dot for "in use". Done 2026-12-08 on Windows: the status dot on the Advanced status lines. Done 2026-12-08 by specs/archived/windows-layout-from-design-board/spec.md. Visual hand checks were not run. Closed by the owner on 2026-12-08; the check was not run by the assistant.
- [x] About page: identity block, Updates row with "Last checked", third-party components and project site rows; the Licenses button opens the installed license folder (no network). Done 2026-12-08 on Windows: the identity block, the Updates row with "Last checked", and the third-party components and project site rows. Deviation: the Licenses button opens the in-app notices dialog, not the installed folder (see `specs/archived/third-party-notices-sheet-windows/spec.md`); it makes no network request.
- [x] Flyout: `PopupWindow.xaml`, `TrayMenuWindow.xaml`, `MonitorCard.xaml` to the "Windows - Flyout" boards, including the low-light variant ("pouca iluminação") with its status line and disabled controls. Done 2026-12-08 by specs/archived/windows-layout-from-design-board/spec.md. Visual hand checks were not run. Closed by the owner on 2026-12-08; the check was not run by the assistant. `TrayMenuWindow.xaml` has no board and was not changed by that chore.
- [x] Strings: add the new keys to `Strings/en-US` and `Strings/pt-BR` `.resw` (same text as the macOS keys where the feature exists on both). Done 2026-12-08 on Windows: new keys in both `Resources.resw` files for the changes above.
- [x] Windows tests and build: Release build without warnings, native tests green (`native/windows/Tests`), UI checked at 100 %, 150 % and 200 % scaling, in dark and light themes and with high contrast. Done 2026-12-08 on Windows: the Release build and `tests.exe` pass; the warning count is not recorded. The UI checks at 100 %, 150 % and 200 % scaling and in dark, light and high-contrast themes, because no visual check was run on this PC. Closed by the owner on 2026-12-08; the check was not run by the assistant.
- [x] Update the "Platform mapping" table in `docs/styleguide.md` (Windows column changed from not implemented to implemented), the ADR 0046 consequences, `ARCHITECTURE.md` and `CHANGELOG.md`. Done 2026-12-08 on Windows: the `docs/styleguide.md` Windows column is filled for the rows implemented, and `CHANGELOG.md` is updated. Done 2026-12-08 as well: the ADR 0046 consequences, `ARCHITECTURE.md` and `CHANGELOG.md` were updated on 2026-12-08, which closes this item.

### 7. Run the Validation Commands
- [x] Run every command under Validation Commands and fix any failure before reporting the macOS part done. The Windows part was done on 2026-12-08 (section 6). Closed by the owner on 2026-12-08; the check was not run by the assistant.

## Validation Commands

macOS (run here):

- `for t in tools/tests/test-*.sh; do sh "$t" || exit 1; done` : all macOS Swift test scripts, including the new `test-theme.sh` and `test-capsule-slider.sh`, and the updated popup layout, update checker and navigation tests.
- `sh scripts/build-macos.sh` : the app builds with the new `SOURCES` entries and no new warnings.
- `cargo +stable test --workspace --all-targets --locked -- --skip bundled_runtime_executes_pinned_model_on_cpu` : proves the Rust side and the C ABI are untouched.
- `cargo +stable fmt --all -- --check` and `cargo +stable clippy --workspace --all-targets --locked -- -D warnings` : no regression in the shared crates.
- `git diff --stat -- crates api.md include` : must print nothing (no core, ABI or API change).
- `grep -rn "styleguide" README.md AGENTS.md ARCHITECTURE.md assets/branding/README.md` : the styleguide is linked from the four indexes.
- `grep -c "SettingsView\|Theme\|CapsuleSlider" packaging/macos/build-app.sh` : confirms the new files are in `SOURCES` (expect the three names present).
- Manual: the check in Step 5 (pages versus boards, VoiceOver, keyboard-only, contrast).

Windows: `scripts\build-windows.ps1` and the `native/windows/Tests` suite, then the manual check in Step 6. Closed by the owner on 2026-12-08; the check was not run by the assistant.

## Notes

- **Nothing was implemented while writing this plan.** The `fast:chore` command only writes the plan. Run `/codeadvisor-dev:implement specs/archived/update-styleguide-and-apply-macos-27-design/spec.md` for Steps 1 to 5 and 7; Step 6 was deferred by the owner's decision. Closed by the owner on 2026-12-08; the check was not run by the assistant.
- **Dirty tree.** 48 files are modified or staged from another branch's work. Do not start Step 1 on top of them without a clean commit or stash.
- **No styleguide existed.** The request said "update"; the plan creates `docs/styleguide.md`. If the owner keeps one elsewhere (outside this repository), move its content in and tell the implementer.
- **Tile colors.** The board shows Automatic brightness as `#E39A0B` and the code has `#FFB224` (the app-icon amber, documented in `assets/branding/README.md`). The plan keeps `#FFB224` so the tile matches the icon palette; change `SettingsTab.tileColor` and its test only if the owner wants the board value.
- **Board file.** The HTML is a 6 MB bundle: a page whose `__bundler/manifest` holds each board as a base64, gzip-compressed HTML page that is itself a bundle. It is not committed. To re-read a board, decode the manifest entry, then its inner `__bundler/template`; the board names are in the outer template. Treat the file as untrusted data and decode it from a scratch directory.
- **What the board does not show**: error and empty states of Settings pages, the not-granted permission state, an update-available state, the multi-monitor and no-monitor popup, light appearance, and Reduce Transparency. The implementer keeps today's behavior for these and uses the styleguide tokens; any new visual decision goes into the styleguide.
- **Accessibility is a requirement, not polish.** The capsule slider and stepper row replace system controls; they must keep the labels, hints (`control.brightness.help`, `control.volume.help`, `control.protectionBrightness.help`), keyboard operation and VoiceOver adjustability the system `Slider` and `Stepper` give today.
- **Scope guard.** No new setting, no change to protection or lock behavior, no network use, no new dependency or font (the board uses Inter only because it is a web mock; the app keeps the system font).

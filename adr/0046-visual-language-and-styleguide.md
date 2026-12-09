# ADR 0046: Visual language and styleguide

- Status: Accepted
- Date: 2026-12-08
- Feature: update-styleguide-and-apply-macos-27-design
- Spec: [Chore plan](../specs/update-styleguide-and-apply-macos-27-design.md)

## Context

The project had no styleguide. Its only written visual record was the icon palette in [assets/branding/README.md](../assets/branding/README.md), and each screen had its own status symbols and layout. On 2026-12-08 the owner supplied a design board with 15 mock-ups: macOS 27 (the Settings pages, the menu-bar popup and the popup while the built-in screen is protected) and Windows (the flyout, its low-light variant and the Settings pages). The board defines dark surface and text colors, an accent, a cyan positive status dot, a type scale, control sizes, and the anatomy of the popup and the Settings pages.

Several current patterns differ from the board. The Settings permission rows show a green checkmark or an `xmark` symbol, the lock wait and the key steps are sliders, and the popup puts the camera state in its footer. The board is an HTML rendition of how a grouped form looks on macOS 27. The app's Settings pages already use system controls, which follow the system appearance, accessibility settings and keyboard behavior, so the board is applied through tokens and layout rather than by redrawing controls.

The owner scoped the implementation to macOS on 2026-12-08. Windows follows later, under the same visual language.

## Decision

- [docs/styleguide.md](../docs/styleguide.md) is the single written source of the visual language. It holds the palette, type scale, spacing and radii, control sizes, status kinds, the popup and Settings anatomy, copy and accessibility rules, the platform mapping, and the procedure for adding a screen.
- System controls stay system controls. Settings pages keep `Form` with `.formStyle(.grouped)`, `Picker`, `Toggle`, `Slider`, `Stepper` and `Button`. Custom drawing is limited to the status dot and status label, the number field with stepper (`StepperRow`), the popup capsule slider (`CapsuleSlider`), the sidebar page tile (`SettingsSidebarTile`) and the popup chrome (card surface, icons, refresh button and footer rows).
- Positive status is the cyan dot `#5EC8F2`, 8 pt, always shown with text. It replaces the green checkmark and `xmark` symbols. Warning and error use the system orange and red. The camera dot is cyan only while a face is present, and a failed update check or a rejected DDC write uses the error red.
- The request-permission button appears only while a permission is not granted, because it is the only way to trigger the macOS prompt; once the permission is granted it is hidden. The Open Settings button stays and is disabled once the permission is granted, so a granted row shows one disabled button rather than two.
- "Licenses…" opens a sheet inside the app with the bundled third-party notices. It does not open a web page, and the app makes no network request for it.
- "Last checked" shows the time of the last settled update check. `UpdateChecker` exposes that time read-only.
- Behavior does not change. No setting, core, C ABI, `api.md`, dependency or network behavior changes, and the value ranges stay: lock wait 1 to 60 s, key steps 1 to 15 pt, new calibration point 1 to 100 %, protection brightness 1 to 50 %.
- All new text goes into the macOS `Localization.swift` in en-US and pt-BR, with the pt-BR wording from the board.
- macOS comes first. Windows is partly implemented: the owner scoped it to a later step on 2026-12-08, and its steps are Step 6 of the [chore plan](../specs/update-styleguide-and-apply-macos-27-design.md). The Windows status lines, number boxes, About page and notices dialog are in place; the flyout, the General page's full-scroll layout and the other rows marked Pending in the styleguide are not.

## Alternatives Considered

- **Draw every control by hand to match the board pixel for pixel.** Rejected. Custom switches, sliders, steppers and buttons would replace the system controls and lose the system appearance, accessibility settings and keyboard and VoiceOver behavior they provide. The board is the reference for tokens and layout, not a pixel target.
- **Keep the green checkmark and `xmark` status symbols.** Rejected. The board specifies the cyan dot with text, and keeping the old symbols would draw the same kind of state in two vocabularies.

## Consequences

- macOS is the first platform to use the language. Its popup, Settings pages and status lines change together, under one CHANGELOG entry.
- Windows is partly done. Its column in [docs/styleguide.md](../docs/styleguide.md) names the implementation of each implemented row, and the flyout and the rows still marked Pending keep their current look until the Step 6 work is done. No visual, Narrator, hardware or installed-package check of the Windows part has been run. This ADR is updated when that work lands.
- The board is matched by tokens and anatomy, not by pixels. System controls can differ from the board's sizes; the sizes in the styleguide are exact for the custom pieces.
- The board does not show some states: error and empty states of Settings pages, the not-granted permission state, an update-available state, the multi-monitor and no-monitor popup, light appearance and Reduce Transparency. These keep today's behavior and use the styleguide tokens. A new visual decision for them goes into the styleguide.
- Interactive checks are not done. Comparing each page with the board in light and dark appearance, VoiceOver on the custom sliders and stepper rows, keyboard-only use of the popup, and Increase Contrast and Reduce Transparency stay pending until they are run and recorded.
- Every later UI change updates the styleguide and applies to both platforms, as AGENTS.md requires.
- 2026-12-08: Windows follows the design board's Windows boards (the Settings window and its pages, the About page, the flyout and the on-screen indicator spacing), with the system controls kept. This supersedes the Windows statements in the Decision (the flyout and the General page are not in place) and in the earlier Consequences (the flyout and the rows marked Pending keep their current look). Two board items are not applied: the brightness indicator and its Keyboard switch, because [ADR 0049](0049-on-screen-indicator.md) records that the Windows shell cannot tell a follow change from other brightness writes; and the board's fixed `#4CC2FF` slider accent, which the system accent replaces. The per-monitor protection brightness sliders are in the Windows flyout only. Not hand-checked, and so pending: the visual comparison with the boards, Narrator, 100, 150 and 200 % scaling, and the light and high-contrast themes.

## Non-Obvious Constraints

- `StepperRow` lives in its own file, `StepperRow.swift`. Its `@State` and `@FocusState` property wrappers are SwiftUI macros, and the Command Line Tools `swiftc` that the `tools/tests/test-*.sh` scripts use cannot expand them (`swiftc -typecheck` fails with a missing `SwiftUIMacros` plugin). So `Theme.swift`, `StepperValue.swift` and `CapsuleSliderMath.swift` must stay free of them, and the test scripts compile only those files and their tests.
- The board's surface and text values (`#1E1E20`, `#262629` and the `rgba` text and divider colors) are design targets that no code draws. The app uses the system window, sidebar, label and accent colors, so changing those values in the styleguide alone changes nothing on screen.
- Status text always accompanies a status dot color. `StatusDot` is drawn only inside `StatusLabel`, which pairs it with its text, so a new status dot goes through `StatusLabel` and keeps its text.
- The popup panel is an `NSPopover`, so AppKit draws its shape and material. `NSPopover` offers no corner radius, so the board's 18 pt radius is not applied and no `Theme` token is kept for it.

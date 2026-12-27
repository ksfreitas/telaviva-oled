# Feature: popup transition

## Feature Description

Give the popup the same show and hide transition as the sibling app `vitalis` (`..\vitalis`, ADR 0023, branch `popup-open-transition`).

| Platform | `vitalis` | `telaviva-oled` today | Change |
|---|---|---|---|
| macOS | System `NSPopover` animation, off with Reduce Motion | System `NSPopover` animation, Reduce Motion not read | Read Reduce Motion. The look does not change. |
| Windows | Window opacity fade, 150 ms in, 100 ms out, linear, no movement, off when system animations are off | No transition | Add the same fade. |

The visible change is on Windows.

Reference state on 2026-12-26: the Windows fade model is committed in `vitalis` (`4ba5b72`), but its window wiring is uncommitted work, and its hardware gate (R1) has no record. It is a design reference, not proven code.

## Version and Release

- The Windows change ships as **v0.1.9**, the current version. No version bump, no new tag and no new GitHub Release.
- The copies of the version (`Cargo.toml`, `Info.plist`, `app.manifest`) do not change.
- v0.1.9 is already published (2026-12-26) with `TelaVivaOLED-0.1.9-win-x64.zip`. Delivering the change means rebuilding that zip and replacing the asset, only when the owner asks. The `v0.1.9` tag is not moved, so it does not contain this code.
- Installations that already run 0.1.9 are not offered an update, because the update check compares versions. They get the change only by installing the new zip by hand.
- The macOS asset of v0.1.9 is not rebuilt. The Reduce Motion rule ships with the next version.
- The rebuilt zip also carries the fix for the camera capture light that stayed on (see [popup-transition-validation.md](validation.md)). The published asset has that defect until it is replaced.

## User Story

As a TelaViva OLED user, I want the popup to fade in and out, so that it does not appear and disappear in one frame.

## Problem Statement

The Windows flyout is shown and hidden in one frame. The macOS popover animates, but the app never reads Reduce Motion for it. The plan of the Windows version asked for entrance motion that honors `UISettings.AnimationsEnabled` (`specs/archived/windows-version/plan.md`, T047), and it was not built.

## Solution Statement

**Windows.** Fade the whole flyout window with `WS_EX_LAYERED` and `SetLayeredWindowAttributes(LWA_ALPHA)`, so that the acrylic backdrop, the frame and the content fade together. A XAML `Storyboard` on the root (as in the on-screen indicator) would fade only the content.

- A pure model, `Platform/PopupFade.h`, holds the timing. A `DispatcherQueueTimer` of 16 ms runs only during a fade. Progress comes from `std::chrono::steady_clock`.
- `PopupWindow` owns the whole transition through four methods: `PrepareShow`, `StartShow`, `Dismiss` (fade out) and `HideNow`.
- While fading out, the window has `WS_EX_TRANSPARENT`, so clicks reach what is under it.
- The system setting is read at each show and hide. With animations off, the popup shows and hides at once.

**macOS.** Set `popover.animates` from Reduce Motion before `show`, and again in `popoverShouldClose`, which covers every close path.

**Which events animate (Windows):**

| Event | Transition |
|---|---|
| Click on the tray icon (open) | Fade in |
| Click outside (deactivation), Esc | Fade out |
| Settings opens | Fade out (in `vitalis` the deactivation does this) |
| Tray icon menu opens | None: two light-dismiss surfaces never overlap |
| Show requested during a fade out | Fade in from the current opacity, with no blink |
| Animations turned off in Windows | None |

The risk is that a layered window may break the WinUI 3 acrylic backdrop, corners or shadow. Nothing in either repository proves it works, so step 1 is a gate.

## Relevant Files

- `native/windows/TelaViva/PopupWindow.xaml.h`, `PopupWindow.xaml.cpp`: the Escape handler and the `Deactivated` handler hide the window directly. The transition lives here.
- `native/windows/TelaViva/App.xaml.cpp`: `showFlyout`, `showTrayMenu` and `openSettings` show or hide the flyout.
- `native/windows/TelaViva/Host/OsdWindow.cpp`: has `animationsEnabled()`, which moves to a shared header.
- `native/windows/Platform/OsdPlacement.h`, `PopupLayout.h`: the pattern for pure header-only logic.
- `native/windows/Tests/`: `TestHarness.h`; `Tests.vcxproj` compiles `*.cpp` by wildcard.
- `native/macos/TelaViva/MenuBarController.swift`: popover creation, `togglePopover`.
- `native/macos/TelaViva/PopupLayout.swift`, `native/macos/Tests/PopupLayoutTests.swift`, `tools/tests/test-popup-layout.sh`: the place for the macOS rule, already built and run in CI.
- `docs/styleguide.md`, `docs/user-guide.md`, `CHANGELOG.md`: documentation.
- `..\vitalis\native\windows\Platform\PanelFade.cpp`, `..\vitalis\native\windows\Vitalis\Panels\PanelWindow.cpp`: reference only.

### New Files

- `native/windows/Platform/PopupFade.h`: pure fade model.
- `native/windows/TelaViva/Host/SystemMotion.h`: `animationsEnabled()`, shared by the indicator and the flyout. `Host\*.h` is a wildcard in `TelaViva.vcxproj`.
- `native/windows/Tests/popup_fade.cpp`: tests of the model.
- `adr/0058-popup-show-and-hide-transition.md`: the decision.
- `specs/popup-transition-validation.md`: gate and hands-on results.

## Implementation Plan

### Phase 1: Foundation

Pass the layered window gate on Windows. Then add the pure model and the shared system motion helper.

### Phase 2: Core Implementation

Wire the Windows fade into `PopupWindow` and `App`. Add the macOS Reduce Motion rule.

### Phase 3: Integration

Documentation, ADR, validation on both platforms.

## Step by Step Tasks

Status (2026-12-26): steps 1 to 6 are done, on branch `feat/popup-transition`, not committed. Step 7 is partly done: the automated Windows checks pass; the macOS commands and all hands-on checks have not run. See [popup-transition-validation.md](validation.md).

Finalized on 2026-12-27 and archived with step 7 still open. The open checks are listed in [validation.md](validation.md). The macOS CI passed later that day; the hands-on checks are still open.

### [x] 1. Gate: layered flyout on Windows

Done differently: the style was applied from outside to the running 0.1.9, so no temporary code change was needed. It passed with the style on permanently.


- Temporary change in the `PopupWindow` constructor: add `WS_EX_LAYERED` with `GetWindowLongPtrW`/`SetWindowLongPtrW`, then call `SetLayeredWindowAttributes(hwnd_, 0, 128, LWA_ALPHA)`.
- Build and run `TelaViva.exe --show-flyout`.
- Check: acrylic, content, rounded corners, border and shadow all follow the opacity; at 255 the flyout looks as before; sliders and buttons work; no white or black frame on the first show; light and dark themes.
- If 255 does not look as before, repeat with the style set only during a fade and removed after it.
- If both fail, stop and ask the owner: fade of the XAML content only, or no transition on Windows.
- Record the result in `specs/popup-transition-validation.md` and revert the temporary change.

### [x] 2. Fade model and tests

- `PopupFade.h`, namespace `telaviva`, no OS headers:
  - `kInMs = 150`, `kOutMs = 100`, linear.
  - `reset(opacity)`, `startIn(nowMs)`, `startOut(nowMs)`, `alpha(nowMs)` (ends the run when the time is up), `active()`.
  - Both runs start from the current opacity, and their duration is proportional to the distance left.
- `Tests/popup_fade.cpp`, with names starting with `popup_fade_`: end values, midpoint, finished run, interrupted fade in, interrupted fade out, zero distance, time before the start.

### [x] 3. Shared system motion helper

- Move `animationsEnabled()` from `OsdWindow.cpp` to `Host/SystemMotion.h`, with the same behavior (true when the read fails).

### [x] 4. Windows transition

- `PopupWindow`: add `fade_`, the timer, `closing_` and:
  - `PrepareShow()`: stop the timer, clear `closing_` and `WS_EX_TRANSPARENT`; set opacity 0 if hidden and animations are on, keep the current opacity if visible, and 255 if animations are off.
  - `StartShow()`: do nothing if `closing_`; otherwise fade in when the opacity is below full.
  - `Dismiss()`: return if hidden or already closing; `HideNow()` if animations are off; otherwise set `closing_` and `WS_EX_TRANSPARENT` and fade out, then `HideNow()`.
  - `HideNow()`: stop the timer, reset the state, `AppWindow().Hide()`.
  - If the timer cannot be created or started, show at full opacity or hide at once. The window never stays invisible or half faded.
- Escape and `Deactivated` call `Dismiss()`.
- `App::showFlyout`: `PrepareShow()` before `Move` and `Show`; `StartShow()` after `SetForegroundWindow`.
- `App::showTrayMenu`: `HideNow()`. `App::openSettings`: `Dismiss()`.

### [x] 5. macOS Reduce Motion

- `PopupLayout.swift`: `static func animates(reduceMotion: Bool) -> Bool`.
- `MenuBarController.swift`: set `popover.delegate = self`; set `popover.animates` before `show`; add `NSPopoverDelegate.popoverShouldClose`, which sets `animates` and returns true.
- `PopupLayoutTests.swift`: cover both values.

### [x] 6. Documentation

- `docs/styleguide.md`: motion rule in "Popup anatomy" (both platforms), a motion line in the accessibility rules, and a row in the platform mapping table.
- `docs/user-guide.md`: one paragraph under "The popup or flyout".
- `CHANGELOG.md`, `### Changed`: the Windows fade under the `0.1.9` heading, the macOS Reduce Motion rule under Unreleased.
- `adr/0058-popup-show-and-hide-transition.md`.

### [ ] 7. Run the Validation Commands

- Then the hands-on checks of "Edge Cases", recorded in `specs/popup-transition-validation.md`. A check that did not run is recorded as not run.

## Testing Strategy

### Unit Tests

- Windows: `popup_fade_*` on the pure model.
- macOS: the `animates(reduceMotion:)` rule.

### Integration Tests

None automated: neither project drives the UI in CI. The window behavior is checked by hand.

### Edge Cases

- Open, then close with a click outside, Esc, Settings and the tray menu.
- Click the tray icon while the flyout is open.
- Fast repeated clicks: the flyout never stays invisible, half faded or click-through.
- Click something under the flyout while it fades out.
- Animation effects off in Windows, and Reduce Motion on in macOS: no transition.
- Taskbar at the bottom and, if possible, on another edge; 100% and 150% scale; two monitors.
- High contrast theme.
- A monitor connects while the flyout fades (the flyout resizes).
- macOS: click the status item again within half a second of a close.

## Acceptance Criteria

- Windows: the whole flyout fades in over 150 ms and out over 100 ms, linear, with no movement.
- Windows with animation effects off: the flyout shows and hides as it does today.
- macOS: the system popover animation is unchanged, and Reduce Motion turns it off.
- At rest, the flyout looks as before and no fade timer runs.
- The on-screen indicator behaves as before.
- The version stays 0.1.9, and the Windows build produces `TelaVivaOLED-0.1.9-win-x64.zip`.
- All validation commands pass, and the macOS CI job passes.

## Validation Commands

Windows, from the repository root:

```powershell
cargo fmt --all -- --check
cargo clippy --workspace --all-targets --locked -- -D warnings
cargo test --workspace --all-targets --locked
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-windows.ps1 -Configuration Release
native\windows\build\x64\Release\tests.exe popup_fade
dist\TelaVivaOLED\TelaViva.exe --smoke-test
```

macOS (a Mac or CI):

```bash
tools/tests/test-popup-layout.sh
tools/tests/test-status-item-menu.sh
scripts/build-macos.sh
```

## Clarification Needed

1. macOS already has the same transition as `vitalis`. **Default:** only add the Reduce Motion rule.
2. On Windows, a click on the tray icon while the flyout is open reopens it; `vitalis` closes it. **Default:** out of scope, because it is toggle behavior and not the transition.
3. Should the tray icon menu fade too? **Default:** no, only the popup.
4. If the gate of step 1 fails both ways. **Default:** stop and ask.

## Notes

- No new dependency. No new user-facing strings.
- Differences from the `vitalis` code: the flyout window is reused, not destroyed; a show during a fade out continues from the current opacity; the timer is a `DispatcherQueueTimer`.
- After Esc, the flyout keeps the keyboard for up to 100 ms more.
- macOS may already ignore a click on the status item during the close animation, because `popover.isShown` stays true then (measured in `vitalis`). This change does not alter it.
- Suggested branch: `feat/popup-transition`.

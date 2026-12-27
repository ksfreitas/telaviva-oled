# Popup transition: validation

Feature: [spec.md](spec.md). Date: 2026-12-26. One PC: Windows 11, 125 % scale, dark theme, transparency effects and animation effects on.

## Gate: layered flyout (step 1) - passed

Run from outside against the flyout of the installed 0.1.9, with no code change: `WS_EX_LAYERED` and `SetLayeredWindowAttributes` over a striped backdrop, with captures of that area. The flyout was active, so the acrylic was in its active state.

| Check | Result |
|---|---|
| Alpha 255 looks like the window without the style | Pass |
| Alpha 128: acrylic, content, corners and border follow | Pass |
| Alpha 0: nothing is visible | Pass |
| Hit test at 255 reaches the flyout | Pass |
| Hit test with `WS_EX_TRANSPARENT` reaches the window below | Pass |
| Shadow | Not applicable: the flyout shows none |

The layered style can stay on for the life of the window.

## Automated

| Check | Result |
|---|---|
| `scripts\build-windows.ps1 -Configuration Release` | Pass, 1144 native tests, 0 failed (2026-12-27, with the camera fix below) |
| `tests.exe popup_fade` | Pass, 9 tests |
| `TelaViva.exe --smoke-test` (built folder) | Pass |
| `cargo fmt`, `cargo clippy -D warnings`, `cargo test --workspace` | Pass |
| macOS CI (`macos.yml`): Swift test scripts, Rust checks, app packaging and smoke test | Pass, run 52132220136 on `main` (2026-12-27) |

The build of 2026-12-27 wrote `dist\TelaVivaOLED-0.1.9-win-x64.zip` with the transition and the camera fix (SHA-256 `F8065814D64585EC4614CB5D81352DF4BF2BD5FBA1162D677657CF5603E331B0`). It replaced the Windows asset of the v0.1.9 release on 2026-12-27, built from commit 6aac95d, and the release notes were updated. The macOS asset and the tag are unchanged.

## Hands-on, Windows - not run

These take window focus, so they wait for the owner's go-ahead. The published build was installed on 2026-12-27; none of the checks below has been made.

- Fade in from the tray icon, with no opaque frame before it on the first show.
- Fade out with a click outside, with Esc and when Settings opens. The first Settings window takes time to create on the UI thread, so look for a flyout that stays half faded.
- Tray icon menu: the flyout goes at once.
- Click on the tray icon while the flyout is open, and fast repeated clicks.
- Click something under the flyout while it fades out.
- Sliders, switches and buttons work after a fade in.
- Animation effects off: no transition.
- Light theme, high contrast, 100 % scale, two monitors, another taskbar edge.
- A monitor connects while the flyout fades.
- The flyout loses activation while it is being shown (click elsewhere right after the tray icon): it goes away and does not stay half visible.

## Fixed: camera capture light stayed on (2026-12-27)

With the popup build installed, the color capture light stayed on and went off only when TelaViva closed, with `always_on_camera` false. The popup change was not the cause: the published 0.1.9 has the same race. Camera opens and closes are decided under the driver's lock and run outside it, on different threads. At launch the published 0.1.9 opened the color camera and the infrared sensor group 43 ms apart, so one stream could replace the other without being closed, and a close could run before the open it was meant for.

The fix runs opens one at a time, skips or closes again an open whose session has ended, and ends a replaced session in the backend. A close that was already under way when a newer open started restarts that session (found in code review).

macOS needs no change: `PresenceCamera.swift` decides and runs `startRunning` and `stopRunning` on one serial queue, and `startCapture` returns early while a session exists. Read in the code, not run on a Mac; no macOS test covers the order.

| Check | Result |
|---|---|
| Overlap and overtaking-close tests before the fix | Both failed |
| Late-close test before its fix | Failed |
| All `lifecycle_driver_` tests after the fixes, 20 runs | Pass |
| Windows camera events at the launch of the installed fixed build | The color stream stops before the sensor group opens |
| Capture light off between checks, observed on the PC | Not confirmed yet |

## Hands-on, macOS - not run

- Reduce Motion on and off.
- Click on the status item again within half a second of a close.

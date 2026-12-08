# ADR-0049: On-screen indicator for external monitor brightness and volume

**Status:** Accepted
**Date:** 2026-12-08
**Feature:** on-screen-indicator
**Spec:** [Spec](../specs/on-screen-indicator.md)

## Context

A volume or brightness key that TelaViva OLED consumes changes the external monitor and shows nothing. The core consumes the key (`consume: true`), so the system indicator does not appear either. Many monitors draw a volume bar on their own screen but not a brightness bar, so the user adjusts brightness without seeing the value. Neither shell has on-screen indicator code.

The Windows shell does not route brightness keys. Its key hook covers volume and mute only ([ADR 0021](0021-windows-volume-key-hook-and-route.md)). Its follow, dim and restore writes of external monitors all use one untagged `pending_actions` path in the core. The shell cannot tell a change followed from the laptop panel from a change made by the laptop's adaptive brightness, by presence protection or by a restore.

## Decision

- Two settings are added to the core `Settings`: `osd_brightness_enabled` (default `true`) and `osd_volume_enabled` (default `false`). serde validates them, and the snapshot carries them, as it does for `hardware_keys_enabled`. Changing either one does not bump the camera generation, as the monitored-display fields do not. No ABI function, header, ABI version or schema version changes.
- The call site decides when the indicator shows, not an origin field in the controls queue. Only the key paths call it: `HardwareKeyRouter.route` on macOS, through an `onKeyHandled` callback that runs after the core consumes the key, and `runKeyConsumer` on Windows. Popup sliders, calibration, follow, adaptive brightness, protection dimming and restores never reach it. A pure trigger policy still takes the origin, the feature, the switch and whether the display is external, so its full table is tested.
- The shown value comes from the core. After the core consumes the key, the shell reads the requested value with `queryDraft`. While the indicator is visible, each `draft_changed` effect and each snapshot resolves the value by one rule: a draft that exists wins; without a draft, the confirmed value from the snapshot is shown; a failed draft falls back to the confirmed value. No new core event is needed.
- Mute is shown as volume 0, with a slashed speaker and an empty bar. Volume pressed down to 0 looks the same. Pressing the key again shows the restored level. A key-up never shows the indicator.
- One window per platform is created on first use and reused. Each change updates the value and restarts one one-shot hide timer of 1.5 s. The screen reader announcement waits 0.4 s after the last change, so a held key is announced once with its final value. A hidden indicator has no timer, no observer and no polling. Reduce Motion and Reduce Transparency on macOS, and the animation and transparency effects settings on Windows, are read when the indicator is shown, not observed.
- macOS: the indicator is a borderless, non-activating `NSPanel` that ignores mouse events, uses the `statusBar` window level and joins all Spaces and full-screen Spaces. Its material is `glassEffect` on macOS 26 and later, and `NSVisualEffectView` with `hudWindow` before that. It is placed on the screen whose `NSScreenNumber` equals the display ID of the monitor whose key was pressed, or on the main screen when none matches. On that screen it sits at the top right, 12 pt from the edge and 10 pt below the menu bar. A screen without a menu bar gets the top center instead. This is a heuristic: a menu bar that hides automatically also gets the top center.
- Windows: the indicator is a WinUI `Window` with the extra Win32 styles `WS_EX_TOOLWINDOW`, `WS_EX_NOACTIVATE`, `WS_EX_TOPMOST` and `WS_EX_TRANSPARENT`, so it never takes focus. Its backdrop is a `DesktopAcrylicController` with `IsInputActive` set to true, because the stock `DesktopAcrylicBackdrop` paints a solid fallback on a window that is never active. The window is opaque when high contrast is on, when transparency effects are off, or when the controller cannot be created. It is centered on the work area of the monitor's `HMONITOR`, 16 DIP above the bottom. The `HMONITOR` comes from a map filled after each DDC enumeration. An unknown or stale handle falls back to the primary monitor. The announcement uses UI Automation `RaiseNotificationEvent`.
- Windows has no brightness indicator and no brightness row. The owner decided this. The Windows shell does not route brightness keys, and its follow, dim and restore writes cannot be told apart from adaptive brightness, so there is no explicit brightness change to show. `osd_brightness_enabled` stays in the core for macOS. The Windows shell reads it, never uses it, and writes it back unchanged on every full settings save, so a save from Windows keeps the value it read. The follow-up that would add a Windows brightness indicator is a `reason` tag on the core `pending_actions` and a shell check that Windows adaptive brightness is off.
- The indicator section sits on the Keyboard page after the keyboard controls, on both platforms. macOS has two rows, brightness and volume. Windows has the volume row only. The rows are disabled while keyboard routing is off, and their stored values are kept.

## Alternatives Considered

- Shell-only preferences, as in [ADR 0048](0048-automatic-update-check.md). Rejected. It would avoid the downgrade effect described below, which is its one advantage here. The owner asked for core settings and one settings schema for both platforms.
- An `origin` field in the controls queue. Rejected. The core and both shells would change together, and only the key path needs the origin.
- Showing the indicator for follow changes on Windows. Rejected. A follow change cannot be told apart from adaptive brightness.
- The stock `DesktopAcrylicBackdrop`. Rejected. It paints a solid fallback on a window that is never active.
- A system HUD API. None exists for external displays.

## Consequences

- Downgrade, in plain words: `Settings` has `deny_unknown_fields`. A build older than this change that reads a `settings.json` saved by this one renames the file to `settings.json.corrupt` and resets every setting to its default. The owner accepted this. Earlier additive fields had the same effect (see [ADR 0012](0012-invert-macbook-calibration-direction.md) and the CHANGELOG). Anyone who switches back to an older build loses their settings.
- Existing users: after upgrading, the brightness indicator is on and the volume indicator is off, because the missing fields take their defaults. No migration is needed.
- No new network use and no new dependency.
- The windows and panels have no automated test. The pure logic does: the trigger table, segment fill, the value rule, placement, the screen or handle choice, the timer model and the router callback. Window behavior rests on the hardware checks below.
- Hardware checks are open, and none is recorded: monitors with different scales on Windows; full-screen apps on macOS and Windows; a taskbar on another edge or hidden automatically; a monitor unplugged while the indicator is shown; glass and acrylic on a window that is never active; two external monitors that share one default audio output; VoiceOver and Narrator speech; light appearance and Increase Contrast; click-through on Windows, where `WS_EX_TRANSPARENT` is set without `WS_EX_LAYERED` and may not let clicks pass through a WinUI window (if it does not, the fix is `WS_EX_LAYERED` or a `WM_NCHITTEST` handler returning `HTTRANSPARENT`); the acrylic backdrop during the Windows fade, which animates the content opacity only and may leave the backdrop at full strength until the window is hidden; and whether the XAML content of the Windows window renders through `ShowWindow` alone, which is unverified because the window is never activated.
- The Windows code was written but not built or run in the environment that produced it.

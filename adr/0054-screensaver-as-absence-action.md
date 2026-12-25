# ADR 0054: Screensaver as an alternative absence action

- Status: Accepted; implemented on macOS and Windows; released in 0.1.8
- Date: 2026-12-21
- Feature: [Screensaver as an alternative absence action](../specs/archived/screensaver-on-absence/spec.md)

> Note (2026-12-25): the two-miss confirmation mentioned here is replaced by the absence confirmation of [ADR 0057](0057-confirm-absence-on-one-camera-session.md). The text below is kept as recorded.

## Context

[ADR 0041](0041-lock-session-on-confirmed-absence.md), amended by [ADR 0053](0053-infrared-presence-detection-on-windows.md), locks the session after a confirmed absence. The stage arms on the absent sample that dimmed a display, and it requests the lock on a later absent sample taken at least `lock_delay_s` seconds after arming, under the light gate and the two-miss confirmation. Locking is the strongest response, and every return costs a password or biometric prompt. Some users only want the desktop covered while they are away: the screen hidden from passers-by, the static content off the OLED panel, and a return by moving the mouse. Until now the choices were lock or nothing. The operating system's own screensaver timer is idle-based and does not know about presence.

The wait was limited to 60 seconds. The archived specification records no rationale for that limit beyond its being a design choice made when the setting was added. Users who leave for short periods want a longer grace period before anything happens, and 5 minutes covers that.

Before this change the core and both shells only observed the screensaver. The core received the `screensaver` state and could dim displays for it. Nothing started the screensaver, and nothing read the operating system's screensaver configuration.

## Decision

- **Setting.** `lock_on_absence` and `lock_delay_s` keep their names. A new setting `absence_action` takes `"lock"` or `"screensaver"`, and its default is `"lock"`. A file without the key, or with an unknown value, loads as `"lock"`, and `update_settings` rejects any other value. Both actions share one wait, which accepts whole seconds from 1 to 300, with a default of 5. The user does not pick a screensaver in the app: the screensaver is the one configured in the operating system.
- **Trigger.** The screensaver action uses the same trigger conditions as the lock: the feature is on, presence protection has dimmed, the absence is confirmed, light is sufficient, the camera is in face mode, the session is active and the wait has elapsed. It issues at most one request per absence episode and does not retry after a failure.
- **Action per token.** The action is fixed when the stage enters `Requested{token, action}` and is carried through `Locked` and `Failed`. The snapshot `lock` block gains `action`. The shells take the executor from the action of the snapshot that carries the token, never from their own settings draft, so a settings change during a request does not change that request's action.
- **Stage meaning.** The stage names stay `idle`, `armed`, `requested`, `locked` and `failed`. `locked` now means that the absence action is in effect: the session is locked, or the screensaver the app requested is running.
- **Hold and release.** `LockFacts` gains `saver_active`, which is true when the core's `saver_state` is `active`. For the screensaver action, `Locked` holds the camera while `saver_active || !session_active`, and it returns to `idle` when `!saver_active && session_active`, or on the existing exits: the presence dim cleared, the feature disabled, or presence protection inactive. The lock action keeps its existing rule. A screensaver that the user or the operating system started never enters `Locked`, so it never holds the camera.
- **Dim.** Presence dimming is kept while the camera is held, and nothing clears it under the hold. The screensaver action also requires a `dim_settled` fact before `Armed` moves to `Requested`. The fact is true when every presence-dimmed display has no queued `set_brightness` action and its brightness status is neither `pending` nor `verifying_ownership`. The built-in display counts as settled. So do `read_required` and error statuses, so a write that failed does not hold the request. The gate waits at most `DIM_SETTLE_GRACE_MS` (10 s) beyond the lock delay, and then the request goes ahead. The screensaver action is not requested while a screensaver already runs; the stage stays `armed`.
- **Ordering.** For a screensaver request, the shell submits `{"type":"screensaver","state":"active"}` before `lock_result` with `ok:true`. A `lock_result` with `ok:true` that arrives while the saver state is not `active` leaves the stage in `Locked`, and the next sync releases it. This fails safe: the camera resumes, and the brightness stays dimmed until a face is seen.
- **macOS.** A `ScreensaverStarter` (protocol `ScreensaverStarting`) opens `/System/Library/CoreServices/ScreenSaverEngine.app` through the public `NSWorkspace.openApplication` call. A missing bundle is reported as unavailable at once. The start is confirmed by `com.apple.screensaver.didstart` or by polling `screenSaverIsRunning` every 0.1 s for 3 s, whichever comes first. While the core reports `locked` with the screensaver action, a 1 s backstop timer (`ScreensaverBackstop`) polls `screenSaverIsRunning` and submits `inactive` when the screensaver is gone. The end is also signalled by `com.apple.screensaver.didstop`. On `com.apple.screenIsUnlocked`, the shell submits `inactive` unless the probe reports the screensaver as running.
- **Windows.** `ScreensaverStarter` (interface `IScreensaverStarter`) in `Platform/` reads `SCRNSAVE.EXE` and `ScreenSaveActive` under `HKCU\Control Panel\Desktop`, read-only. When `ScreenSaveActive` is `1` and `SCRNSAVE.EXE` names an existing file, it posts `WM_SYSCOMMAND` with `SC_SCREENSAVE` to the app's hidden window. The handler of that window passes the message to `DefWindowProc`, so Windows starts the configured screensaver and applies its own resume setting. Otherwise it launches `scrnsave.scr /s` from the system directory with `CreateProcessW` and keeps the process handle; this is the blank screensaver that ships with Windows. With no screensaver configured, the app does not fall back to locking and does not report a failure. `CompositeScreensaverProbe` confirms the start: it reports running when `SPI_GETSCREENSAVERRUNNING` is true or the owned process is alive. `LockCoordinator` polls the probe every 250 ms within the existing 3 s window. The screensaver monitor also runs while the screensaver action is on, and it polls the composite probe every 2 s. A thread-pool wait on the owned process triggers an immediate poll, so the end of a blank screensaver is reported promptly. Keep-awake keeps the plain probe.
- **Interface.** The change is additive JSON on the existing `update_settings`, snapshot and `lock_result` paths, plus the existing `screensaver` input. `ABI_VERSION` stays 1, and `include/telaviva_core.h` is unchanged. No dependency is added.
- **Wait range.** The range of 1 to 300 s replaces 1 to 60 s in five places: the core validation and load clamp (`settings.rs`), the macOS `SettingsView`, the Windows `SettingsModel` and `GeneralPage` constants, and the Windows help string. A stored value above 300 loads as 300.
- **Settings UI.** The "Lock" group becomes "Absence" (pt-BR "Ausência"), with the switch, then the action choice, then the wait. The action choice and the wait are enabled only when the feature is on. macOS uses a `Picker` and Windows a `ComboBox`. Labels and help text are in en-US and pt-BR.
- **Platforms.** Both actions ship on macOS and Windows in the same change, with the same behavior, strings and tests on each platform.

## Alternatives

- A separate setting for the screensaver, with its own picker in the app or its own wait. Rejected by the owner's decision D1: the user chooses only the action, both actions share one wait, and the app uses the operating system's screensaver.
- Renaming `lock_on_absence` and `lock_delay_s` to `absence_*` keys. Rejected: the rename makes the upgrade lossy and needs a migration. Adding one key keeps existing files intact.
- A second, independent state machine for the screensaver. Rejected: it would repeat the trigger logic, and the two machines could both fire in the same absence episode.
- A new `pending_actions` kind. Rejected by [ADR 0041](0041-lock-session-on-confirmed-absence.md).
- A dedicated `saver_running` input in `lock_result`. Rejected: it duplicates state that the core already receives through `screensaver`.
- A core timeout for the end of the screensaver. Not needed, because the end is observed.
- On Windows, falling back to the lock when no screensaver is configured, or reporting that case as a failure. Rejected by decision D2.
- On Windows, launching the configured `.scr` file directly. Not chosen, because it may bypass the secure-resume behavior of `SC_SCREENSAVE`. Sending the message to the desktop window with `SendMessage` is the recorded fallback if posting to the app's window fails.
- On macOS, running `/usr/bin/open -a` through a process, which starts a shell tool for the same result. Not chosen.
- On macOS, starting the screensaver through `ScreenSaverController` with runtime selectors. Not chosen, because it adds private-API exposure that the public launch call does not need.
- Restoring the brightness while the screensaver runs, or dismissing the screensaver from the app. Not chosen (decision D3): the dim stays, and the app never dismisses the screensaver.

## Consequences

- The default stays `lock`, so existing users keep the lock action after the upgrade. The lock path is unchanged.
- The wait can now reach 300 s, so short absences can be ignored.
- A screensaver request can come later than the configured wait, by up to the 10 s dim-settle grace plus one absence sample. The user guide describes this delay.
- The camera is suspended while the screensaver runs, as it is while the session is locked. Presence dimming stays applied under the screensaver, and the panels return to normal brightness only after the user is detected again. A display that goes to sleep under the screensaver clears its dim and releases the stage, as it does under the lock.
- Whether a password is asked on resume stays an operating system decision, and the app changes no operating system preference. On Windows the blank screensaver is launched directly rather than through `SC_SCREENSAVE`, so whether it asks for a logon on input is an open question.
- On Windows the screensaver monitor polls every 2 s while the screensaver action is on, the same as it already does for screensaver dimming and keep-awake. Each poll is one system call.
- On macOS, `didstart` and `didstop` are undocumented notifications, and reports for macOS 14 describe missed screensaver notifications. Confirmation and end therefore also use polling. The bundle path and the behavior on macOS 26 and 27 are unknown.
- The shells run the confirmation poll and the backstop timer, but they submit only observations. The stage logic stays in the core, as [ADR 0041](0041-lock-session-on-confirmed-absence.md) requires.
- Older builds reject the new key. `Settings` uses `deny_unknown_fields`, so a downgrade to 0.1.7 or earlier resets `settings.json`. This hazard is already documented.
- Notes:
  - The target window for `SC_SCREENSAVE` is the app's hidden window, with the desktop window as the fallback. The switch is in `Win32ScreensaverOs::postScreensaveCommand`.
  - The new pt-BR strings use "proteção de tela" for the screensaver, while older pt-BR strings use "protetor de tela".
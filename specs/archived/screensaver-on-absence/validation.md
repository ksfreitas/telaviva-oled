# Validation: Screensaver as an alternative absence action

**Status**: Not run · **Date**: 2026-12-21 · **Branch**: `feat/screensaver-on-absence`

## Scope and status

This is the hardware checklist for the screensaver absence action and for the wait of 1 to 300 seconds. It is derived from the success criteria SC-001 to SC-007 in [spec.md](spec.md), and it follows [contracts.md](contracts.md) and [architecture.md](architecture.md).

The status is **Not run**. The Result and Notes columns belong to the owner: the owner fills them in on the hardware, and no row is claimed as passed before that. The assistant has not run any row. Automated tests are not part of this list.

## Before you start

- Use the build from branch `feat/screensaver-on-absence` on each platform.
- Copy `settings.json` to a safe place before you start, and restore it at the end. Some rows edit it.
- For the screensaver rows, use the configurations recorded in `validation-phase0.md` (plan task T003).
- Start each run with your face in view, presence protection on and lock on absence on, unless a row says otherwise.
- In Result, record Pass, Fail or Not run. In Notes, record the date, the OS version and the monitor model.
- The `lock_*` diagnostic lines are described in the Screensaver action section of [api.md](../../api.md).

## Windows 11

Settings are in Settings > General, in the Absence group.

| Check | Expected | Result | Notes |
|---|---|---|---|
| Screensaver action with a configured screensaver and "On resume, display logon screen" on. Leave the camera's view and wait. | The configured screensaver starts once, after the two-miss confirmation plus the wait (±1 sample interval). The session does not lock when it starts. `lock_ok action=screensaver` is logged. Input asks for the logon, as the OS setting says (SC-001). | | |
| Same, with "On resume, display logon screen" off. | The screensaver starts once, in the same time. Input returns to the desktop without a logon. The app does not lock the session, and `lock_released action=screensaver` is logged within about 2 s of the input (SC-001). | | |
| Screensaver action with "(None)" configured, so the blank screensaver is used. | The blank screensaver starts once, after the wait, and `lock_ok action=screensaver` is logged. The session does not lock. Whether a logon is asked on input matches the OS setting recorded in `validation-phase0.md`. The app changes nothing (FR-005). | | |
| Camera while the screensaver runs, for the configured and the blank case. | The camera status shows `suspended` (the flyout camera line, or `camera.display_status`) for the whole run. It resumes after the screensaver ends with the session active (SC-006). | | |
| Brightness before the screensaver appears. | Each presence-dimmed display is at its reduced brightness before the screensaver window appears. The request may start later than the wait by the time that the pending brightness writes take (SC-007). | | |
| Brightness while the screensaver runs. | The panels stay at the reduced brightness for as long as the screensaver runs (FR-007a, SC-007). | | |
| Brightness after dismissing the screensaver. | Facing the camera, a face is confirmed again, and the brightness is restored within the usual presence-restore time. Monitoring resumes (SC-006). | | |
| Slow or unresponsive monitor. Use a monitor that is slow to answer DDC writes, or that does not answer them, and use the screensaver action. | The screensaver still starts, within the wait plus 10 s. A failed write does not block it (SC-001). | | |
| A screensaver started by the user is never the action. Start the screensaver yourself, or let the OS start it, while your face is in view. | No `lock_requested` is logged. The camera keeps running (not `suspended`), the dimming reasons are unchanged, and the keep-awake veto works as before (FR-009). | | |
| Screensaver start fails (SC-005). Not simulated on hardware unless a safe method is found; if none is found, record Not run. | `lock_failed action=screensaver error=<code>` appears within the 3 s confirmation window. The session and the desktop are untouched, and no second attempt is made in the same absence episode. | | |
| Diagnostics of one screensaver episode. | The log shows `lock_armed`, `lock_requested` and `lock_ok` with `action=screensaver`, then `lock_released action=screensaver` when the screensaver ends. | | |
| Lock action regression: `absence_action` set to `lock` (the default), wait 5 s. | The session locks after the wait through `LockWorkStation`, and `lock_ok action=lock` is logged. The camera is suspended while locked and resumes after unlock, as in 0.1.7 (SC-002). | | |
| Upgrade from 0.1.7. Replace `settings.json` with a 0.1.7 file that has `lock_on_absence: true` and `lock_delay_s: 30` and no `absence_action`. Start the app. | Lock on absence is on, the wait shows 30 seconds, and the action shows Lock the screen. The file is not renamed to `settings.json.corrupt` (SC-003). | | |
| 300 s wait. Set the wait to 300 with the screensaver action, and keep the face out of view. | 300 is accepted and kept after a restart. The screensaver starts once, after about 300 s plus the confirmation (±1 sample interval) (SC-004). | | |
| Limits. Type 0 and then 301 in the wait field, and press the stepper up and down. Then, with the app closed, set `lock_delay_s` to 500 in `settings.json` and start the app. | Out-of-range values are not kept: the control stays within 1 to 300. The stored 500 loads as 300 (SC-004). | | |
| Settings, Absence group, en-US. | A group titled Absence, with the switch "Act after confirmed absence", the choice "Action" with "Lock the screen" and "Show the screensaver", and "Wait before acting". The help text mentions 1 to 300 seconds. The action and the wait are disabled while the switch is off (FR-011, D5). | | |
| Settings, Absence group, pt-BR. | The group "Ausência", the switch "Agir após ausência confirmada", the choice "Ação" with "Bloquear a tela" and "Mostrar a proteção de tela", and "Espera antes de agir". The owner confirms that the wording is the one wanted (FR-011, D5). | | |

## macOS

Settings are on the Protection page, in the Absence group.

| Check | Expected | Result | Notes |
|---|---|---|---|
| Screensaver action with "Require password" set to immediately. Leave the camera's view and wait. | The screensaver starts once, after the two-miss confirmation plus the wait (±1 sample interval). The session does not lock when it starts. `lock_ok action=screensaver` is logged within 3 s of the start. Input asks for the password, as the OS setting says (SC-001). | | |
| Same, with "Require password" after a delay. | The screensaver starts once, in the same time. The password is asked only after the OS delay, as the OS's own screensaver does with this setting. The app does not change the setting (SC-001, FR-005). | | |
| Same, with "Require password" off. | The screensaver starts once. Input returns to the desktop with no password, and the app never locks the session (SC-001). | | |
| Ending detection. Dismiss the screensaver with input. | `lock_released action=screensaver` is logged within about 1 s. The camera resumes if the session is active. If the OS asks for the password, the camera stays suspended until unlock (SC-006). | | |
| Camera while the screensaver runs. | The camera status shows `suspended` (`camera.display_status`) for the whole run. It resumes after the screensaver ends with the session active (SC-006). | | |
| Brightness before the screensaver appears. | Each presence-dimmed display is at its reduced brightness before the screensaver window appears. The request may start later than the wait by the time that the pending brightness writes take (SC-007). | | |
| Brightness while the screensaver runs. | The panels stay at the reduced brightness for as long as the screensaver runs (FR-007a, SC-007). | | |
| Brightness after dismissing the screensaver. | Facing the camera, a face is confirmed again, and the brightness is restored within the usual presence-restore time. Monitoring resumes (SC-006). | | |
| Slow or unresponsive monitor. Use a monitor that is slow to answer DDC writes, or that does not answer them, and use the screensaver action. | The screensaver still starts, within the wait plus 10 s. A failed write does not block it (SC-001). | | |
| A screensaver started by the user is never the action. Start the screensaver yourself, for example with a hot corner, or let the OS start it, while your face is in view. | No `lock_requested` is logged. The camera keeps running (not `suspended`), the dimming reasons are unchanged, and the keep-awake veto works as before (FR-009). | | |
| Screensaver start fails (SC-005). Not simulated on hardware unless a safe method is found; if none is found, record Not run. | `lock_failed action=screensaver error=<code>` appears within the 3 s confirmation window. The session and the desktop are untouched, and no second attempt is made in the same absence episode. | | |
| Diagnostics of one screensaver episode. | The log shows `lock_armed`, `lock_requested` and `lock_ok` with `action=screensaver`, then `lock_released action=screensaver` when the screensaver ends. | | |
| Lock action regression: `absence_action` set to `lock` (the default), wait 5 s. | The session locks after the wait, and `lock_ok action=lock` is logged. The camera is suspended while locked and resumes after unlock, as in 0.1.7 (SC-002). | | |
| Upgrade from 0.1.7. Replace `settings.json` with a 0.1.7 file that has `lock_on_absence: true` and `lock_delay_s: 30` and no `absence_action`. Start the app. | Lock on absence is on, the wait shows 30 seconds, and the action shows Lock the screen. The file is not renamed to `settings.json.corrupt` (SC-003). | | |
| 300 s wait. Set the wait to 300 with the screensaver action, and keep the face out of view. | 300 is accepted and kept after a restart. The screensaver starts once, after about 300 s plus the confirmation (±1 sample interval) (SC-004). | | |
| Limits. Type 0 and then 301 in the wait field, and use the stepper up and down. Then, with the app closed, set `lock_delay_s` to 500 in `settings.json` and start the app. | Out-of-range values are not kept: the control stays within 1 to 300. The stored 500 loads as 300 (SC-004). | | |
| Settings, Absence group, en-US. | A group titled Absence, with the switch "Act after confirmed absence", the choice "Action" with "Lock the screen" and "Show the screensaver", and "Wait before acting". The help text mentions 1 to 300 seconds. The action and the wait are disabled while the switch is off (FR-011, D5). | | |
| Settings, Absence group, pt-BR. | The group "Ausência", the switch "Agir após ausência confirmada", the choice "Ação" with "Bloquear a tela" and "Mostrar a proteção de tela", and "Espera antes de agir". The owner confirms that the wording is the one wanted (FR-011, D5). | | |

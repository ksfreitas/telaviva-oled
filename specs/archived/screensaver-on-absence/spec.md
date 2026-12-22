# Feature Specification: Screensaver as an alternative absence action

**Feature Branch**: `feat/screensaver-on-absence`
**Input**: Owner request in the `/codeadvisor-dev:discover` session of 2026-12-21. The request has two parts. First, offer a configurable alternative to locking the session after confirmed absence, which starts the screensaver instead. Second, raise the maximum wait before the absence action from 60 seconds to 5 minutes.

## Context and Understanding

Lock on absence (ADR 0041, amended by ADR 0053) is opt-in. When presence protection has dimmed the displays and the camera keeps confirming that no face is present for `lock_delay_s` seconds, the core requests a lock. The shell then locks the session: `SACLockScreenImmediate` on macOS, `LockWorkStation` on Windows. The shell confirms the lock within 3 seconds and reports it back with `lock_result`. While the session is locked the camera is suspended.

Locking is the strongest response, and the user pays for it with a password or biometric prompt on every return. Some users only want the desktop covered while they are away. They want the screen hidden from passers-by, the static content off the OLED panel, and to get back in by moving the mouse. Today the only alternatives are lock or nothing. The operating system's own screensaver timer is idle-based and does not know about presence, so it does not fill the gap.

The 60-second ceiling has no recorded rationale. The archived spec says only that it was "a design choice made when the setting was added". Users who leave for short periods want a longer grace period before anything happens, and 5 minutes covers that.

Today the core and both shells only *observe* the screensaver. The core receives a `screensaver` state and can dim displays because of it. Nothing in the repository starts the screensaver, and nothing reads the OS screensaver configuration (whether one is configured, or whether a password is required on resume).

## Feature Description

The absence response gets a choice of action. The user enables it as today, then picks what happens after the wait:

- **Lock the screen**: the current behavior, unchanged. It remains the default, so existing users see no difference.
- **Show the screensaver**: the application starts the operating system's screensaver instead of locking the session. Leaving the screensaver follows the OS rules. If the user configured the OS to ask for a password after the screensaver, the OS asks for it; otherwise moving the mouse or pressing a key returns to the desktop. The application does not change that OS preference.
  - It uses the screensaver configured in the OS. On Windows, if none is configured, it uses the blank one that ships with Windows.
  - Presence protection has already reduced the brightness before the screensaver starts, and keeps it reduced while the screensaver runs.
  - The camera is paused until the user dismisses the screensaver, as during the lock.

The shared wait before either action may now be set from 1 second to 5 minutes (300 s). The default stays 5 s.

Everything else about the trigger is unchanged: it is opt-in, requires presence protection, waits for the two-miss confirmation and the light gate, runs one action per absence episode, and does not retry after a failure. Both actions ship on macOS and Windows in the same change, with en-US and pt-BR strings and tests on each platform.

## Requirements *(mandatory)*

### Proposed solution

- **US-001**: As a user who protects an OLED monitor, I want the screensaver to start when I walk away, so the screen is covered without forcing me to unlock the session when I return.
- **US-002**: As a user who already uses lock on absence, I want my current setup to keep locking after the update, so nothing changes unless I choose it.
- **US-003**: As a user who steps away briefly and often, I want to set the wait before the absence action up to 5 minutes, so short absences do not trigger it.
- **US-004**: As a user, I want to see in Settings which action will happen and how long the app waits, in my language, on both macOS and Windows.
- **US-005**: As a Windows user who never configured a screensaver, I want the screensaver action to still cover the screen, so I do not have to change OS settings first.
- **US-006**: As an OLED owner, I want the brightness to stay reduced while the screensaver runs, so the panel is protected even under a bright screensaver.

### Functional Requirements

- **FR-001**: The system MUST offer two absence actions, *lock the screen* and *show the screensaver*. The user chooses one, and the choice is persisted.
- **FR-002**: The default action MUST be *lock the screen*. A settings file written by an earlier version, which has no action field, MUST load as *lock the screen*, keeping the enable state and the wait the user already had.
- **FR-003**: The *show the screensaver* action MUST use exactly the trigger conditions of the lock: the feature is enabled, presence protection is active and has dimmed, the absence is confirmed, light is sufficient, the camera is in face mode, the session is active, and the configured wait has elapsed. It MUST issue at most one request per absence episode and MUST NOT retry after a failure.
- **FR-004**: When the *show the screensaver* action fires, the system MUST start the OS screensaver and MUST NOT lock the session itself. It starts the screensaver the user configured in the OS; the user does not pick one in the app (D1). On Windows, if no screensaver is configured, the system MUST start the blank screensaver that ships with Windows instead (D2). It MUST NOT lock in its place and MUST NOT fail silently.
- **FR-005**: The system MUST NOT change any OS preference to perform the action. This includes the screensaver choice, its idle timeout, and whether a password is required on resume.
- **FR-006**: The system MUST confirm that the screensaver actually started within a bounded window, and report success or failure in diagnostics, as the lock does today. A failure MUST leave the session and the desktop untouched.
- **FR-007**: While a screensaver started by this action is running, the camera MUST be suspended, as it is during the lock. It resumes when the screensaver ends. The application MUST NOT dismiss the screensaver itself (D3).
- **FR-007a**: The presence brightness reduction MUST be applied to the displays before the screensaver starts. It MUST stay applied while the screensaver runs, even though the camera is suspended, so the panels remain protected under the screensaver. Brightness is restored only through the normal presence path, after the screensaver ends and a face is confirmed again (D3).
- **FR-008**: When the screensaver ends (by user input, or by the OS locking the session or turning the display off), the system MUST return to its normal presence monitoring. A new absence episode MUST be needed before the action fires again.
- **FR-009**: The application MUST NOT treat a screensaver that the user or the OS started as an absence action. Existing behavior for such screensavers is unchanged: dimming reasons, keep-awake veto, and the camera keeps running.
- **FR-010**: Both actions MUST share one wait (D1). The wait MUST accept whole seconds from 1 to 300, with a default of 5, using today's seconds field and stepper (D4). The core validation, the load-time clamp, and both shells' controls MUST share the same range. A stored value above the new maximum is clamped to 300 on load.
- **FR-011**: The Settings UI on macOS and Windows MUST expose the enable switch, the action choice, and the wait. The action choice and the wait MUST be enabled only when the feature is on, following today's presence gating. Labels and help text MUST be available in en-US and pt-BR, and MUST describe the 1–300 s range. Names (D5):

| Element | en-US | pt-BR |
|---|---|---|
| Group | Absence | Ausência |
| Switch | Act after confirmed absence | Agir após ausência confirmada |
| Choice | Action | Ação |
| Options | Lock the screen / Show the screensaver | Bloquear a tela / Mostrar a proteção de tela |
| Wait | Wait before acting | Espera antes de agir |

The exact en-US wording may be polished in design; the pt-BR wording is the owner's choice.
- **FR-012**: Diagnostics MUST tell which action was requested and how it ended (started, confirmed, failed with reason).
- **FR-013**: The user guide, `api.md`, `docs/styleguide.md`, `CHANGELOG.md`, and the ADR record (ADR 0041 and a new ADR for the screensaver action) MUST describe the new action and the new range.

## Success Criteria *(mandatory)*

### Measurable Outcomes

- **SC-001**: On a macOS and a Windows machine with presence protection and the screensaver action enabled, leaving the camera's view starts the OS screensaver once, after the two-miss confirmation plus the configured wait (±1 sample interval). The session does not lock unless the OS's own resume-password setting causes it.
- **SC-002**: With the action set to *lock the screen*, behavior is identical to the current release. All existing lock tests pass unchanged, except the ones that assert the old 60 s maximum.
- **SC-003**: A settings file from version 0.1.7 with `lock_on_absence: true` and `lock_delay_s: 30` loads with lock enabled, a 30 s wait, and the *lock the screen* action.
- **SC-004**: Waits of 1, 60, 120, and 300 s are accepted on both platforms and by the core. Values 0 and 301 are rejected by validation, and a stored 500 loads as 300.
- **SC-005**: When the screensaver cannot be started, the failure appears in diagnostics within the confirmation window. No further attempt happens in the same absence episode.
- **SC-006**: After the user dismisses an app-started screensaver while facing the camera, presence monitoring resumes, and brightness is restored within the usual presence-restore time.

- **SC-007**: When the screensaver action fires, every display that presence protection manages is already at its reduced brightness before the screensaver appears. The displays stay reduced for as long as the screensaver runs.

## Clarification Needed

None open. The owner's decisions of 2026-12-21:

- **D1 — Scope of "configurable."** The user chooses only the action (lock or screensaver). Both actions share one wait. The app uses the screensaver configured in the OS and offers no picker of its own.
- **D2 — Windows without a configured screensaver.** The app starts the blank screensaver that ships with Windows. It does not fall back to locking and does not report this case as a failure.
- **D3 — Camera and brightness while the app-started screensaver runs.** The camera is suspended until the screensaver ends, as with the lock, and the app never dismisses the screensaver itself. Presence protection stays active: brightness is reduced before the screensaver starts and stays reduced under it.
- **D4 — Wait control.** It stays the whole-seconds field with a stepper, from 1 to 300 s, with a default of 5 s.
- **D5 — UI names.** The group becomes "Absence / Ausência" with a switch, an action choice, and a wait. The wording is in FR-011.

## Notes

- **Settings compatibility.** `Settings` uses `deny_unknown_fields`, so a new action key makes an older build (0.1.7 or earlier) reset `settings.json` after a downgrade. This hazard is already documented (ARCHITECTURE.md, CHANGELOG). Keeping the existing keys `lock_on_absence` and `lock_delay_s` and adding one new key, rather than renaming them, keeps upgrades lossless.
- **The 60 → 300 change touches several places that must move together**:
  - Core: `crates/telaviva-core/src/settings.rs` (the validation range and the load-time clamp).
  - macOS: `native/macos/TelaViva/SettingsView.swift`.
  - Windows: `native/windows/Platform/SettingsModel.cpp` and `native/windows/TelaViva/GeneralPage.xaml.cpp`.
  - The Windows `lock.delayHelp` string, which has the 60 hard-coded.
  - Tests: `crates/telaviva-core/tests/lock_on_absence.rs` and `native/windows/Tests/settings_payload.cpp`.
  - Documents: `api.md`, `docs/user-guide.md`, `docs/styleguide.md`, and ADR 0041/0046.
- **Confirming the screensaver differs from confirming the lock.**
  - Neither OS signals a lock when the screensaver starts. The shells must confirm the start through the screensaver state instead: the `com.apple.screensaver.didstart` notification on macOS, and `SPI_GETSCREENSAVERRUNNING` on Windows.
  - On Windows that state is polled every 2 s, and only while screensaver protection or keep-awake is on. The poll must also run while this action is pending, and the 3 s confirmation window must fit the poll interval.
- **Starting the screensaver.**
  - macOS: the likely mechanism is launching `ScreenSaverEngine.app`, a public route; the current lock call is a private-API `dlsym`.
  - Windows: the likely mechanism is `WM_SYSCOMMAND`/`SC_SCREENSAVE`.
  - Whether a password is required on resume stays an OS decision on both platforms. The design must check whether a screensaver started this way still honors that setting, especially if the blank `scrnsave.scr` is launched directly on Windows.
- **Interactions that must stay coherent.**
  - Keep-awake already treats a running screensaver as a veto.
  - Screensaver dimming (`screensaver_protection_enabled`) applies to an app-started screensaver like any other.
  - The display-sleep and session-inactive transitions of the lock stage machine need an equivalent for the screensaver stage.
  - D3 requires the presence dimming to stay applied while the camera is suspended. Design must check what happens to presence dims today while the lock stage holds the camera, and keep them for the screensaver stage. Arming already requires `dimmed`. Design must also decide whether "dimmed" means the dim was requested or that the DDC write was confirmed on the monitors before the screensaver starts (FR-007a, SC-007).
  - The user guide must explain that the panels stay dimmed under the screensaver and return to the normal brightness only after the user comes back and is detected.
- **Seams that already exist**: `SessionLocking` (`native/macos/TelaViva/SessionLocker.swift`), `ISessionLocker` (`native/windows/Platform/SessionLocker.h`), and the pure `LockStage` machine in `crates/telaviva-core/src/lock.rs`. The snapshot `lock` block and `lock_result` are the existing ABI path; ADR 0041 rejected a `pending_actions` kind for this purpose.
- **Out of scope**: unlocking the session, waking the system, and changing OS screensaver or lock preferences.

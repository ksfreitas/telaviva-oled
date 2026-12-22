# Architecture: Screensaver as an alternative absence action

**Feature**: Screensaver as an alternative absence action **Date**: 2026-12-21 **Branch**: `feat/screensaver-on-absence` **Specs**: [spec.md](spec.md), [contracts.md](contracts.md)

## Summary

The existing lock-on-absence pipeline gains an action choice. The core already decides *when* to act; it now also records *which* action it requested. The shells execute either the existing lock or a new "start the screensaver" path. The core holds the camera suspended and keeps the presence dim in place while a screensaver it requested is running.

The wait range grows from 1–60 s to 1–300 s everywhere it is enforced. No new C ABI function is added: the change is additive JSON on the existing `update_settings`, snapshot `lock` block, and `lock_result` paths.

## Technical Context

- **Language/Stack**:
  - Rust core: `crates/telaviva-core`.
  - Swift/AppKit shell: `native/macos`.
  - C++/WinRT WinUI 3 shell: `native/windows`. The UI-free logic lives in `Platform/`.
- **Key Dependencies**: no new ones.
  - macOS uses `NSWorkspace.openApplication(at:configuration:)` on `/System/Library/CoreServices/ScreenSaverEngine.app`.
  - Windows uses `WM_SYSCOMMAND`/`SC_SCREENSAVE`, `RegGetValueW` (read-only), `CreateProcessW`, and `SystemParametersInfoW(SPI_GETSCREENSAVERRUNNING)`.
- **Storage**: `settings.json`, via the core's `Settings`. One new key, `absence_action`.
- **Testing**:
  - Core: Rust unit tests in `src/lock.rs` and contract tests in `tests/lock_on_absence.rs`.
  - macOS: `swiftc`-built test binaries (`tools/tests/test-session-lock.sh`, `test-core-bridge.sh`).
  - Windows: `Tests/tests.exe`, built from `TelaViva.sln`.
  - Both platforms: a manual hardware checklist.
- **Platform**: macOS 14+ on Apple Silicon, not sandboxed; Windows 11 x64.

## Technical Decisions

### Decision 1: One absence pipeline, the action recorded per request

**What**:
- Keep `lock_on_absence` (the enable switch) and `lock_delay_s` (the shared wait).
- Add `absence_action: "lock" | "screensaver"`, default `"lock"`.
- `LockState` stores the action together with the token when it enters `Requested`, and carries it through `Locked` and `Failed`. The snapshot `lock` block gains `"action"`.

**Why**:
- Existing settings files load without migration (FR-002, SC-003).
- Upgrades stay lossless.
- Every existing trigger rule applies unchanged: two misses, light gate, one request per episode, no retry (FR-003).
- Fixing the action per token means a settings change during a request cannot make the shell run one action while the core expects the other.

**Alternatives Considered**:
- Renaming the keys to `absence_*` makes the upgrade lossy and needs a migration.
- A second, independent state machine for the screensaver duplicates the trigger logic, and the two machines could both fire in the same episode.
- A new `pending_actions` kind was already rejected by ADR 0041.

**Trade-offs**:
- The snapshot stage names stay `idle`/`armed`/`requested`/`locked`/`failed`, so "locked" now means "the absence action is in effect". This keeps the shells' stage checks unchanged; the docs and `contracts.md` state the new meaning.
- A downgrade to 0.1.7 resets `settings.json` because of the unknown key. This hazard is already documented.

### Decision 2: The screensaver hold ends on the screensaver state, not on the session

**What**: `LockFacts` gains `saver_active` (core `saver_state == "active"`). The behavior of `Locked` depends on the action:

| Action | Holds the camera while | Returns to `Idle` when |
|---|---|---|
| Lock | `!session_active` | Unchanged from today |
| Screensaver | `saver_active \|\| !session_active` | `!saver_active && session_active`, or on the existing exits (not dimmed, feature disabled, presence protection inactive) |

**Why**:
- The screensaver does not end the session, so the lock's exit rule would never release the camera.
- The core already receives the `screensaver` state from both shells.
- A screensaver that the user or the OS started never enters `Locked`, so FR-009 holds by construction.
- If the OS locks the session on resume (password), the hold continues until unlock, as with the lock.

**Ordering rule**: each shell submits `{"type":"screensaver","state":"active"}` *before* `lock_result ok:true` for a screensaver request. A `lock_result ok` that arrives while `saver_state` is not `active` leaves the stage in `Locked`, and the next sync releases it. That fails safe: the camera resumes and the brightness stays dimmed until a face is seen.

**Alternatives Considered**:
- A dedicated `saver_running` input in `lock_result`. That duplicates state the core already has.
- A core timeout. Unnecessary: the end is observed.

### Decision 3: The dim is kept, and must be settled before the screensaver starts

**What**:
- **The dim stays.** While the camera is held, nothing clears presence dims. The core report confirms that `reconcile_camera` has no lock branch and that `presence()` returns early when the camera is suspended. The design keeps it that way and adds tests for it (FR-007a).
- **New gate.** For the screensaver action only, `Armed → Requested` also requires `dim_settled`. Every display with `presence_dimmed` must have no queued `set_brightness` action, and its brightness `status` must not be `"pending"` or `"verifying_ownership"`. The built-in display counts as settled, because the shell applies its brightness synchronously from `builtin_protection`. So do `read_required` and error statuses: a write that *failed* counts as settled, so the action does not wait on a monitor that rejects DDC.
- **Grace bound.** The gate waits at most `DIM_SETTLE_GRACE_MS` (10 s) beyond the lock delay (`crates/telaviva-core/src/lock.rs`). After that the screensaver is requested even if a monitor still has a pending write, because a monitor that refuses the write is re-queued at once and would never settle.
- **Lock unchanged.** The lock action keeps today's rule, so SC-002 holds.

**Why**:
- The owner asked that brightness be reduced *before* the screensaver appears (D3, SC-007).
- With the wait set to 1 s, a slow DDC write could still be in flight. The core already tracks the write status per monitor.

**Trade-offs**: The request can come later than the configured wait, by up to the 10 s grace plus one absence sample. This is documented in the user guide.

### Decision 4: macOS starts `ScreenSaverEngine.app` and confirms by polling plus notification

**What**:
- A new `ScreensaverStarter` (protocol `ScreensaverStarting`) calls `NSWorkspace.shared.openApplication` on `/System/Library/CoreServices/ScreenSaverEngine.app`.
- **Confirmation.** Success comes from `com.apple.screensaver.didstart`, or from polling the existing `screenSaverIsRunning` fallback every 0.1 s for 3 s, whichever is first.
- **Missing bundle.** If the bundle does not exist, the starter reports `.unavailable` at once.
- **Ending.** While the core reports `locked` + `screensaver`, a 1 s timer polls `screenSaverIsRunning` as a backstop to `didstop`. It submits `inactive` when the screensaver is gone. On `com.apple.screenIsUnlocked`, the shell submits `inactive` unless the probe says the screensaver is running. `KeepAwakeController.screenSaverIsRunning` is now internal so that the unlock path can call it.

**Why**:
- This is a public launch API, with no new private-API dependency for the start.
- Research found that `didstart`/`didstop` are undocumented, and reports for macOS 14 show missed screensaver notifications. One signal alone is unsafe.

**Alternatives Considered**:
- `Process("/usr/bin/open", ["-a", ...])` spawns a shell tool for the same result.
- `ScreenSaverController` via runtime selectors as the *start* method adds private-API exposure.

**Risk**: the bundle path and the behavior on macOS 26/27 are unverified. Phase 0 of the plan checks them on hardware before production code (see Risks).

### Decision 5: Windows uses the configured screensaver, else the built-in blank one, and confirms by probe

**What**: a new `ScreensaverStarter` (interface `IScreensaverStarter`) in `Platform/`.

1. **Reads** `HKCU\Control Panel\Desktop` `SCRNSAVE.EXE` and `ScreenSaveActive` (read-only, FR-005).
2. **Configured screensaver**: if `ScreenSaveActive == "1"` and `SCRNSAVE.EXE` names an existing file, it posts `WM_SYSCOMMAND`/`SC_SCREENSAVE` to the app's hidden platform window, whose handler passes the message to `DefWindowProc`. The system then starts the configured screensaver and applies "On resume, display logon screen" itself. The target is the hidden app window. A `nullptr` window falls back to `GetDesktopWindow()`, and the switch is documented in `Win32ScreensaverOs::postScreensaveCommand`; the owner's Phase 0 run (plan T003, T004) decides which target stays.
3. **Otherwise**: it runs `<GetSystemDirectoryW>\scrnsave.scr /s` with `CreateProcessW` (D2) and keeps the process handle.
4. **Confirmation**: `LockCoordinator` polls an `IScreensaverProbe` every 250 ms within the existing 3 s window. The probe is a new `CompositeScreensaverProbe`, which reports running if `SPI_GETSCREENSAVERRUNNING` is true, or if the owned `scrnsave.scr` process is alive.
5. **Ending**: the composite probe also feeds `ScreensaverMonitor`. The monitor is now also enabled when `lock_on_absence && absence_action == "screensaver"`, so the core sees `inactive` within one 2 s poll when the user dismisses the screensaver. A threadpool wait on the owned process handle triggers an immediate poll, so the end is reported promptly in the blank-saver case. Only `ScreensaverMonitor` uses the composite probe; keep-awake keeps the plain probe. On shutdown the host resets the coordinator, disables the monitor, destroys the `Win32ScreensaverOs` object, and only then destroys the monitor.

**Why**:
- `SC_SCREENSAVE` is the documented way to run the *configured* screensaver and honor its security setting.
- Research could not confirm that `SPI_GETSCREENSAVERRUNNING` reports a directly launched `.scr`, so the owned process handle covers that case.

**Alternatives Considered**:
- Launching the configured `.scr` directly may bypass the secure-resume behavior.
- `SendMessage(GetDesktopWindow(), …)` is the documented-elsewhere variant. If posting to the own window fails in Phase 0, use it as a fallback.

**Trade-offs**: the screensaver monitor polls every 2 s whenever the screensaver action is enabled. It already does so for screensaver dimming and keep-awake, and the cost is one syscall.

### Decision 6: One coordinator per platform dispatches by action

**What**:
- macOS: `LockCoordinator.observe(requested:token:action:)` takes a `ScreensaverStarting` next to `SessionLocking`.
- Windows: `LockCoordinator` takes an `IScreensaverStarter&` and an `IScreensaverProbe&` next to `ISessionLocker&`. `LockSnapshot` gains `action`.
- Token rules, single-result rules, supersede and timeout handling, the shutdown wait, and the `lock_result` shape are shared.

**Errors**: `unavailable` (the start call failed or the bundle/executable is missing) and `not_confirmed` (not running within 3 s).

**Why**: one token tracker avoids two executors racing on one request, and the existing tests and seams stay in place.

### Decision 7: The range of 1–300 s is enforced in five places, and the UI keeps seconds

**What**: 300 replaces 60 in the following places, all together (FR-010, D4):
- Core `Settings::validate` and the load-time clamp.
- macOS `SettingsView` (`StepperRow` range and load clamp).
- Windows `SettingsModel` constants and `GeneralPage` constants.
- The Windows help string.

Whole seconds, default 5.

### Decision 8: UI regrouping and new string keys

**What**:
- The "Lock" group becomes "Absence / Ausência" with: switch → action choice → wait (D5).
  - macOS: default `Picker` (same style as the language picker).
  - Windows: `ComboBox` (same pattern as the inference device picker).
- The action choice and the wait are disabled unless the feature is on (and presence is on, on macOS, as today).
- **New string keys**, removing the old `lock*` keys so that parity tests catch omissions:
  - macOS: `absence.section`, `absence.toggle`, `absence.action`, `absence.action.lock`, `absence.action.screensaver`, `absence.delay`, `absence.help`.
  - Windows: `absence.title`, `absence.toggle`, `absence.action`, `absence.actionLock`, `absence.actionScreensaver`, `absence.delay`, `absence.delayHelp`, `absence.help`. The dotted `absence.action.lock` clashed with `absence.action` in the PRI resource scopes, so Windows uses the camel-case names.
- **Help text** covers both actions:
  - The lock needs the password.
  - The screensaver follows the OS's own resume setting.
  - Brightness stays reduced under the screensaver.
  - On Windows with no screensaver configured, the blank one is used.
  - On macOS the help text ends with "The wait is between 1 and 300 seconds."

## Architecture Overview

**Before**:
1. On confirmed absence, `LockState` arms, waits `lock_delay_s`, and enters `Requested{token}`.
2. The shell's `LockCoordinator` sees `requested`+`token` in the snapshot, locks the session, confirms the lock, and sends `lock_result`.
3. `Locked` holds the camera until the session becomes active again.
4. The `screensaver` input only affects screensaver dimming.

**After**:
1. On confirmed absence, `LockState` arms and waits `lock_delay_s`.
2. For the screensaver action it also waits for `dim_settled`. It then enters `Requested{token, action}`.
3. The snapshot carries `action`. The coordinator dispatches:
   - lock → the existing path;
   - screensaver → `ScreensaverStarter`, then probe confirmation. The shell submits `screensaver: active`, then `lock_result ok`.
4. `Locked{action: screensaver}` holds the camera while the screensaver runs, or while the session is inactive. The presence dim stays.
5. When the screensaver ends, the shell's monitor submits `screensaver: inactive`. The core releases the hold, bumps the camera generation, and resumes the camera. The first face sample restores the brightness through the normal presence path.

### Component Structure

**New Files/Modules:**
- `native/macos/TelaViva/ScreensaverStarter.swift`: the `ScreensaverStarting` protocol, `ScreensaverOutcome`, and the `ScreensaverStarter` implementation (bundle check, `openApplication`, injectable `isRunning`/`now`/poll and confirmation intervals).
- `native/macos/Tests/ScreensaverStarterTests.swift` and `tools/tests/test-screensaver-starter.sh`, or the same tests folded into `SessionLockTests.swift` and its script. The plan decides which.
- `native/windows/Platform/ScreensaverStarter.h/.cpp`:
  - `IScreensaverStarter` and `ScreensaverConfig`, read through an injectable `IScreensaverConfigReader`.
  - `ScreensaverStarter`, which reads the config and starts the saver through an injectable `IScreensaverOs` seam. `Win32ScreensaverOs` is the real seam; it also owns the blank-saver process handle and the thread-pool wait on its exit.
  - `CompositeScreensaverProbe`, which wraps the existing `SystemScreensaverProbe` (an `IScreensaverProbe`) and also checks the owned process through `IScreensaverOs`.
- `native/windows/Tests/screensaver_starter.cpp`: starter and composite-probe tests with fakes.
- `adr/0054-screensaver-as-absence-action.md`.

**Modified Files:**
- **Core**:
  - `crates/telaviva-core/src/settings.rs`: the `absence_action` field (default `"lock"`, validated like `locale`), and the 1–300 range in `validate` and the load clamp.
  - `crates/telaviva-core/src/lock.rs`:
    - an `AbsenceAction` enum;
    - the action carried in `Requested`, `Locked` and `Failed`;
    - `LockFacts.saver_active` and `LockFacts.dim_settled`;
    - `holds_camera(session_active, saver_active)`;
    - the screensaver exit rule in `sync`;
    - the `dim_settled` gate for screensaver requests;
    - `action()` for the snapshot;
    - unit tests.
  - `crates/telaviva-core/src/core.rs`:
    - the `update_settings` whitelist (`absence_action`);
    - `lock_facts()` adds `saver_active` and `dim_settled`, plus a new helper `presence_dims_settled()`;
    - `camera_mode` passes `saver_active`;
    - the `screensaver` input path calls `sync_lock()` (today it only calls `reconcile_all`);
    - the snapshot `lock` block adds `action`;
    - diagnostics `lock_armed`/`lock_requested`/`lock_ok`/`lock_failed` gain `action=`, and a new `lock_released action=` is logged on `Locked → Idle`.
  - `crates/telaviva-core/tests/lock_on_absence.rs`: range tests (1/300 accepted, 0/301 rejected, 500 → 300), action setting tests, screensaver hold and release tests, dim-kept tests, the settled gate, and a user-started screensaver that never holds.
- **macOS**:
  - `native/macos/TelaViva/LockCoordinator.swift`: dispatch by action, and the saver-active submit before the result.
  - `CoreBridge.swift`: `CoreLock.action`, the `CoreSettings.absence_action` field and its JSON, and the "1 to 300" comment.
  - `MenuBarController.swift`: wire the starter. While `lock.stage == "locked" && action == "screensaver"`, run a 1 s backstop poll that submits `inactive`.
  - `SettingsView.swift`: the Absence group with the Picker, and 1...300.
  - `Localization.swift`: the new keys in en-US and pt-BR.
  - `packaging/macos/build-app.sh` and `TelaViva.xcodeproj/project.pbxproj`: the new source file.
  - `tools/tests/test-session-lock.sh`.
  - `Tests/SessionLockTests.swift` and `Tests/CoreBridgeTests.swift`.
- **Windows**:
  - `native/windows/Platform/LockCoordinator.h/.cpp`: dispatch by action, a 250 ms probe poll in the window, and publishing `active` before the result through a new `onSaverConfirmed` callback.
  - `Platform/ScreensaverMonitor.h/.cpp`: accept the composite probe, and add `pollNow()`.
  - `Platform/JsonCodec.h/.cpp`: `LockSnapshot.action`, and the `absence_action` decode.
  - `Platform/SettingsModel.h/.cpp`: the `absenceAction` draft field with its validation and payload, and the 300 maximum.
  - `TelaViva/Host/AppController.cpp`: construct the starter and the composite probe; enable the monitor when the screensaver action is enabled; order the `active` publication before the result.
  - `TelaViva/Host/PlatformWindow.cpp` or its handler registration: let `WM_SYSCOMMAND`/`SC_SCREENSAVE` reach `DefWindowProc`.
  - `TelaViva/GeneralPage.xaml.cpp`: the Absence section with a ComboBox, and 300.
  - `TelaViva/Strings/{en-US,pt-BR}/Resources.resw`: the new keys.
  - `Platform.vcxproj` (with its filters) and `TelaViva.vcxproj`, if the files are listed explicitly.
  - Tests: `Tests/session_lock.cpp`, `screensaver_monitor.cpp`, `settings_payload.cpp` and `json_codec.cpp`.
- **Docs**:
  - `api.md`: the lock section (settings, snapshot `action`, the `locked` meaning, the ordering rule, the range), and the screensaver input.
  - `docs/user-guide.md`: lines ~50 and ~137–146.
  - `docs/styleguide.md`: line ~157, the Absence group.
  - `ARCHITECTURE.md`: line ~65–67 ("lock is otherwise not a trigger"; the app may now start the screensaver).
  - `adr/0041-…md`: a dated amendment for the range and the action.
  - `adr/0046-…md`: line 24, "1 to 300 s".
  - `CHANGELOG.md`: Unreleased.

### Component Relationships

```
Settings(absence_action, lock_on_absence, lock_delay_s)
        │
core.presence(absent) ──► LockState.observe_absent(facts{…, saver_active, dim_settled})
        │                         │ Requested{token, action}
        ▼                         ▼
   snapshot.lock {enabled, stage, requested, token, action}
        │
 shell LockCoordinator ──action=lock──► SessionLocker ──► lock_result
                      └─action=screensaver──► ScreensaverStarter ──► probe confirm
                                               ──► submit screensaver:active ──► lock_result
 shell ScreensaverMonitor (composite probe) ──► screensaver:active|inactive ──► core.sync_lock()
        │
 LockState.holds_camera(session_active, saver_active) ──► camera_mode → suspended/resumed
```

### Data Flow

**US-001: the screensaver on absence.**
1. Absent sample 2 dims the displays (presence dim requested). `LockState` arms.
2. The monitor DDC writes complete (status `ready` or an error). `dim_settled` becomes true.
3. Once `lock_delay_s` has elapsed since arming and the dim is settled (or the 10 s grace has passed), an absent sample moves the stage to `Requested{token, screensaver}`. The core logs `lock_requested action=screensaver`.
4. The shell starts the screensaver and polls the probe. On running, it submits `screensaver:active`, then `lock_result{token, ok:true}`. The core moves to `Locked{token, screensaver}`, holds the camera (`display_status: suspended`), and logs `lock_ok action=screensaver`.
5. The user returns and moves the mouse. The screensaver exits (and, if the OS requires a password, the session locks). The monitor, or the backstop poll, submits `screensaver:inactive`.
6. If the session is active, `sync` releases the stage to `Idle`. The core logs `lock_released`, bumps the camera generation, and resumes the camera. The first present sample clears the dim and restores brightness.

**US-002: existing users.** A file without `absence_action` deserializes with the default `"lock"`. Every lock path is unchanged.

**US-003: the wait.** A value from 1 to 300 is validated in the core and clamped on load. The shells clamp to the same range before they submit.

**US-005: Windows with no screensaver configured.** The config reader finds no `SCRNSAVE.EXE` (or `ScreenSaveActive != 1`), so the starter launches `scrnsave.scr /s`. The composite probe reports running while that process is alive. When the process exits, a threadpool wait triggers `pollNow`, and the monitor submits `inactive`.

**US-006: the dim stays under the screensaver.** The hold suspends the camera. No sample arrives, and no code path clears the dim while it is held. Screensaver dimming (if enabled) may reduce further: the strongest reduction wins, as today.

## Implementation Approach

### User Story Mapping

**US-001 Screensaver on absence**:
- **Files**: `lock.rs`, `core.rs`, `settings.rs`; the macOS `ScreensaverStarter.swift`, `LockCoordinator.swift`, `MenuBarController.swift`, `CoreBridge.swift`; the Windows `ScreensaverStarter.*`, `LockCoordinator.*`, `ScreensaverMonitor.*`, `AppController.cpp`, `PlatformWindow.cpp`.
- **Key components**: `LockStage` with the action, the saver exit rule, the starters, and the composite probe.
- **Dependencies**: Phase 0 hardware confirmation of the start APIs.
- **Testing**:
  - Core unit and contract tests: request, hold, release, the ordering fail-safe, display sleep, and disable.
  - Shell tests with a fake starter and probe: confirm, timeout, unavailable, supersede, and the `active`-before-result order.
  - The manual checklist.

**US-002 Default stays lock**:
- **Files**: `settings.rs`, the shells' settings models.
- **Testing**:
  - A 0.1.7 fixture file loads as lock.
  - The existing lock tests pass with the action defaulting to lock.

**US-003 Wait up to 5 min**:
- **Files**: `settings.rs`, `SettingsView.swift`, `SettingsModel.cpp`, `GeneralPage.xaml.cpp`, the resw help text.
- **Testing**:
  - Boundary tests in core, `settings_payload.cpp`, and `CoreBridgeTests`.
  - The tests that assert 60 are updated.

**US-004 Settings UI**:
- **Files**: `SettingsView.swift`, `Localization.swift`, `GeneralPage.xaml.cpp`, `Resources.resw` ×2, `docs/styleguide.md`.
- **Testing**:
  - The string-parity tests (`strings_keys.cpp`, `CameraLocalizationTests.swift`).
  - A visual check on both platforms.

**US-005 Windows with no screensaver configured**:
- **Files**: `ScreensaverStarter.*`.
- **Testing**:
  - Unit tests with a fake config reader and launcher.
  - Manual checks with "(None)" and with a configured saver, with and without "On resume, display logon screen".

**US-006 Dim kept**:
- **Files**: `core.rs` (no clearing path while held, plus the `dim_settled` gate).
- **Testing**:
  - Contract tests: the snapshot `brightness.reasons` still holds `presence` while `Locked{screensaver}`.
  - With a pending `set_brightness` the request is deferred until `hardware_result`.

## Integration Points

- **C ABI** (`tv_submit`/`tv_snapshot`): additive JSON only. `ABI_VERSION` stays 1. `include/telaviva_core.h` is unchanged.
- **Keep-awake**:
  - macOS `KeepAwakeController` and Windows `KeepAwakeController` already treat an active screensaver as a veto, and they keep the camera allowed. The camera suspension comes from the core hold, so the keep-awake gates are not modified.
  - On Windows the screensaver monitor now also runs for the screensaver action. Its existing keep-awake override (`setScreensaverActive`) stays as is.
- **Screensaver dimming**: independent and unchanged. An app-started screensaver activates the `screensaver` reason when that protection is enabled.
- **Diagnostics**: the existing line format (`diagnostics.rs`). New field `action=`, new event `lock_released`.

## Technical Constraints

- **Both platforms in one change**, with en-US and pt-BR strings (AGENTS.md).
- **No network use and no new dependencies.**
- **No OS preference written** (FR-005). Registry and preference reads only.
- **The app never unlocks the session and never dismisses the screensaver** (ADR 0041, D3).
- **`Settings` is `deny_unknown_fields`.** The new key must exist in the core before any shell sends it.
- **The Windows `settings_payload.cpp` exact-key list and the macOS `CoreSettings.json` must include `absence_action`.** The core rejects unknown keys in `update_settings`, and the payload must stay complete.

## Risks & Mitigations

| Risk | Impact | Mitigation |
|---|---|---|
| `SC_SCREENSAVE` posted to the hidden window does not start the configured screensaver on Windows 11 | Action fails with `not_confirmed` | Phase 0 spike on hardware. The fallback target is `GetDesktopWindow()`. The choice is recorded in ADR 0054. |
| `SPI_GETSCREENSAVERRUNNING` stays false for a directly launched `scrnsave.scr` | Not confirmed, or a hold that never ends | The composite probe also checks the owned process handle. A threadpool wait on process exit triggers an immediate poll. |
| `scrnsave.scr` missing on some Windows 11 SKU | No screensaver on unconfigured systems | The starter reports `unavailable` and logs `lock_failed action=screensaver error=unavailable`. The user guide says so. Phase 0 checks the presence. |
| `ScreenSaverEngine.app` path or launch behavior changed on macOS 26/27 | Action fails | Phase 0 spike. The starter checks the bundle and reports `unavailable` without crashing. |
| `didstart`/`didstop` not posted on recent macOS | Missed confirmation or end | Confirmation also polls `screenSaverIsRunning`. A 1 s backstop poll runs while the hold is active. |
| `screenSaverIsRunning` (runtime selector) unavailable | No polling fallback | It returns nil. Confirmation relies on `didstart`, and failing that reports `not_confirmed`. The backstop ignores `nil` and submits nothing, so the end relies on `didstop` alone. On `com.apple.screenIsUnlocked`, the shell also submits `screensaver: inactive` unless the probe says the screensaver is running. The hold then ends at the latest when the password prompt is passed, or on display sleep. Phase 0 records which signals work on macOS 26/27. |
| `didstop` fires at the password prompt (reported in the past) | Camera resumes at the prompt | The session then becomes inactive, and the existing session gate suspends the camera. This is harmless. |
| Displays sleep under the screensaver | Dims cleared and the stage released (existing behavior for the lock too) | The camera is off anyway while all displays sleep. On wake, the existing restore-on-wake behavior applies. Documented. |
| A DDC write never completes | Screensaver request up to 10 s past the wait | After the grace (`DIM_SETTLE_GRACE_MS`) the request goes ahead, and a failed write counts as settled. Writes in flight are bounded by the existing DDC timeouts. |

## Open Questions

None. The OS-behavior uncertainties are not design questions. They are verified in plan Phase 0, and the fallbacks are already chosen above.

## Next Steps

1. Review this architecture.
2. Run `/codeadvisor-dev:plan`.

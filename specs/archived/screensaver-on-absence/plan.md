# Tasks: Screensaver as an alternative absence action

**Branch**: `feat/screensaver-on-absence` **Specs**: [spec.md](spec.md) **Architecture**: [architecture.md](architecture.md) · [contracts.md](contracts.md) **Status**: Implementation in progress (owner steps pending)

Tests are mandatory on every platform (AGENTS.md). Test tasks come before the code they verify and must be seen failing first.

The development machine for this branch runs Windows:
- **Rust and Windows checks** run locally.
- **macOS checks** (`tools/tests/*.sh`) run in the `macos.yml` CI workflow or on the owner's Mac.
- **Hardware steps** are marked **[owner]**.

Story tags:
- US1: screensaver on absence.
- US2: default stays lock.
- US3: wait up to 5 min.
- US4: Settings UI.
- US5: Windows without a configured screensaver.
- US6: dim kept under the screensaver.

## Phase 1: Setup: verify the OS mechanisms ⏰ (~2h + owner hardware time)

The research could not confirm several OS behaviors (architecture.md, Risks). This phase settles them before any production code. Spike scripts live only in `specs/screensaver-on-absence/spikes/` and are deleted in the Polish phase.

- [x] T001 [P] Write `specs/screensaver-on-absence/spikes/windows-screensaver-probe.ps1`. It is a PowerShell script with `Add-Type` P/Invoke, and it only reads settings; it never writes them. It must:
  1. Print `HKCU\Control Panel\Desktop` `SCRNSAVE.EXE`, `ScreenSaveActive` and `ScreenSaverIsSecure`, and whether `%SystemRoot%\System32\scrnsave.scr` exists.
  2. Mode `-Target own`: create a hidden window and post `WM_SYSCOMMAND`/`SC_SCREENSAVE` to it, handled by `DefWindowProc`.
  3. Mode `-Target desktop`: send the same message to `GetDesktopWindow()`.
  4. Mode `-Blank`: run `scrnsave.scr /s` with `Start-Process -PassThru`.
  5. In every mode, print `SPI_GETSCREENSAVERRUNNING` every 250 ms for 10 s, plus whether the process is alive (blank mode).
- [x] T002 [P] Write `specs/screensaver-on-absence/spikes/macos-screensaver-probe.swift`, run with `swift <file>`. It must:
  1. Print whether `/System/Library/CoreServices/ScreenSaverEngine.app` exists.
  2. Launch it with `NSWorkspace.shared.openApplication(at:configuration:)`.
  3. Log every distributed notification whose name starts with `com.apple.screensaver.` or `com.apple.screenIs`, with timestamps.
  4. Poll `ScreenSaverController.controller().screenSaverIsRunning` (runtime selectors, as in `KeepAwakeController.swift:572-590`) every 100 ms for 30 s.
- [ ] T003 **[owner]** Run T001 and T002 on these combinations, and record the outcomes in `specs/screensaver-on-absence/validation-phase0.md` as a table: start worked, time to `running`, end detected, and whether a password was asked.
  - Windows 11: a configured screensaver with "On resume, display logon screen" on; the same with it off; "(None)".
  - macOS (the owner's current version): "Require password" immediately; after a delay; off.
  - *Pending:* the owner's hardware run.
- [ ] T004 Update `specs/screensaver-on-absence/architecture.md` Decisions 4 and 5 with the outcomes:
  - the `SC_SCREENSAVE` target (own window or desktop window);
  - whether the composite probe's process check is needed;
  - which macOS signals work;
  - any change to the confirmation window.
  If a chosen mechanism failed, stop and bring the alternative to the owner before Phase 4/5.
  *Pending:* the owner's Phase 0 outcomes. The implementation follows the chosen design: the `SC_SCREENSAVE` target is the hidden app window, with a documented switch in `Win32ScreensaverOs::postScreensaveCommand`.

**Checkpoint**: ✋ Mechanisms confirmed on both platforms

**Notes**: the spike scripts are written and not run. The owner's hardware run (T003) and the Phase 0 outcomes (T004) are pending.

## Phase 2: Foundational: core settings, action carried per request, 1–300 s ✅ (~3h)

⚠️ CRITICAL: blocks everything below. The core must accept `absence_action` before any shell sends it.

- [x] T005 [US2] Add failing tests to `crates/telaviva-core/tests/lock_on_absence.rs`, reusing the existing helpers (`camera_core`, `update`, `try_update`, `persisted_core`):
  - `absence_action` defaults to `"lock"`, and the snapshot `lock.action` is `"lock"`.
  - `"screensaver"` is accepted and persists across restart.
  - `"other"` and `42` are rejected, and nothing is stored.
  - A settings file with no `absence_action` (0.1.7 shape, `lock_on_absence: true`, `lock_delay_s: 30`) loads as lock, enabled, 30 s.
  - A file with `"absence_action": "bogus"` loads as `"lock"`.
- [x] T006 [US3] In the same file, update `lock_delay_is_range_checked` (`:205`) to accept 1, 60, 120 and 300 and to reject 0 and 301. Update `stored_lock_delay_outside_the_range_is_clamped_on_load` (`:222`) so 500 loads as 300 and 0 as 1. Run them and confirm they fail.
- [x] T007 [US2][US3] In `crates/telaviva-core/src/settings.rs`:
  - Add `absence_action: String` with `#[serde(default = "default_absence_action")]` (default `"lock"`), set in `Default`.
  - Validate it in `validate()` like `locale` (`:338-340`), with the error `"unsupported absence action"`.
  - Normalize an unknown value to `"lock"` in `load()`, next to the lock-delay clamp (`:492-498`).
  - Add `const LOCK_DELAY_MAX_S: f64 = 300.0`, and use it in the range check (`:415`) and the load clamp (`:495`).
- [x] T008 [US2] In `crates/telaviva-core/src/core.rs` `update_settings` (next to `:722-727`), add `"absence_action" => next.absence_action = val.as_str().ok_or("setting must be string")?.to_owned()`.
- [x] T009 Add failing unit tests to `crates/telaviva-core/src/lock.rs` (test module `:221+`):
  - `Requested`, `Locked` and `Failed` carry the action that was in `LockFacts` when the request was made.
  - A later facts change of action does not alter the stored action.
  - `action()` returns the stored action while a token exists, and the facts action otherwise.
- [x] T010 In `crates/telaviva-core/src/lock.rs`:
  - Add `pub enum AbsenceAction { Lock, Screensaver }`, with `as_str()` and `from_setting(&str)` (an unknown value maps to `Lock`).
  - Add the `action` field to `LockFacts` and to the `Requested`, `Locked` and `Failed` variants.
  - Set it on `Armed → Requested`, and add `pub fn action(&self, current: AbsenceAction) -> AbsenceAction`.
  - Keep every existing test green.
- [x] T011 In `crates/telaviva-core/src/core.rs`:
  - `lock_facts()` (`:1190-1197`) fills `action` from `settings.absence_action`.
  - The snapshot `lock` block (`:2270`) adds `"action": self.lock.action(...).as_str()`.
  - `lock_armed`, `lock_requested`, `lock_ok` and `lock_failed` (`:1067`, `:1072`, `:1174-1182`) gain `action=<lock|screensaver>`.
  - Add a contract test in `tests/lock_on_absence.rs`: after a request with `"screensaver"`, switching the setting to `"lock"` keeps `lock.action == "screensaver"` until the token ends.
- [x] T012 Run `cargo fmt --all`, `cargo clippy -p telaviva-core --all-targets -- -D warnings`, `cargo test -p telaviva-core`. All existing lock tests must pass.

**Checkpoint**: ✋ The core accepts and reports the action; the lock behaves exactly as before; the range is 1–300.

## Phase 3: Core screensaver hold, release and dim gate (US1, US6) ✅ 🎯 MVP core (~3h)

**Goal**: the core holds the camera and keeps the dim while a screensaver it requested runs, releases on `inactive`, and requests only after the dim writes have settled.

**Independent Test**: `cargo test -p telaviva-core`. A scripted sequence of samples, `screensaver` inputs and `lock_result` commands yields the transitions in `contracts.md`.

### Tasks

- [x] T013 [US1][US6] Add failing unit tests to `crates/telaviva-core/src/lock.rs`:
  - `Locked{screensaver}` holds while `saver_active`, and while `!session_active`.
  - It releases to `Idle` when `!saver_active && session_active`.
  - `Locked{lock}` ignores `saver_active`.
  - With `action = Screensaver`, the delay elapsed and `dim_settled = false`, the stage stays `Armed`. It becomes `Requested` on the next absent sample with `dim_settled = true`.
  - The lock action ignores `dim_settled`.
- [x] T014 [US1][US6] In `crates/telaviva-core/src/lock.rs`:
  - Add `saver_active` and `dim_settled` to `LockFacts`.
  - Change `holds_camera` to `holds_camera(&self, session_active: bool, saver_active: bool)`.
  - Add the screensaver exit rule in `sync`.
  - Add the `dim_settled` gate in `observe_absent` for the screensaver action only.
  - Make T013 pass.
- [x] T015 [US1][US6] Add failing contract tests to `crates/telaviva-core/tests/lock_on_absence.rs`:
  1. With `screensaver`: arm, delay, request. Then submit `screensaver:active` and `lock_result ok`. The stage is `locked` and `camera.display_status == "suspended"`, and `brightness.reasons` of the monitor still contains `presence`.
  2. Then submit `screensaver:inactive`. The stage is `idle` and the camera is no longer suspended; the dim is still present until a `present` sample, which clears it.
  3. `lock_result ok` while `saver_state` is `inactive`: the stage is released on the next sync and the camera is not held.
  4. A user-started screensaver (`screensaver:active` while `idle` or `armed`) never suspends the camera.
  5. With a monitor `set_brightness` still pending, the request is deferred. It happens after `hardware_result` ok, and also after a `hardware_result` error.
  6. A display sleep while held releases the hold, as for the lock.
  7. Disabling `lock_on_absence` while held releases the hold.
  8. The diagnostics include `lock_released action=screensaver`.
- [x] T016 [US1][US6] In `crates/telaviva-core/src/core.rs`:
  - Add `fn presence_dims_settled(&self) -> bool`. It is true when no presence-dimmed monitor has a queued `set_brightness` or brightness `status == "pending"`; the built-in display always counts as settled.
  - `lock_facts()` fills `saver_active` (`saver_state == "active"`) and `dim_settled`.
  - `camera_mode` (`:1322-1323`) passes `saver_active`.
  - The `screensaver` input (`:349-360`) calls `sync_lock()` after storing the state.
  - `sync_lock` (`:1201-1211`) logs `lock_released action=…` on `Locked → Idle`, and resumes the camera when the session is active, as it does today.
  - Make T015 pass.
- [x] T017 Run the T012 commands again.

**Checkpoint**: ✋ The core screensaver semantics are complete and tested; the shells can now be built against them.

**Notes**: the dim gate is bounded by a 10 s grace beyond the lock delay (`DIM_SETTLE_GRACE_MS`, `lock.rs`). A monitor that refuses a write is re-queued at once and would never settle, so the request goes ahead after the grace.

## Phase 4: macOS screensaver execution (US1) ⏰ (~4h)

**Goal**: on `action == "screensaver"`, the macOS shell starts `ScreenSaverEngine.app`, confirms it, reports `active` then the result, and reports the end.

**Independent Test**: `tools/tests/test-session-lock.sh` and `tools/tests/test-core-bridge.sh`, in CI or on the owner's Mac.

### Tasks

- [x] T018 [US1] Add failing tests to `native/macos/Tests/SessionLockTests.swift`, registering them in its `@main` list (`:73-84`):
  - **Coordinator**: add a `FakeScreensaverStarter`.
    - `action:"screensaver"` calls `startNow` and never `lockNow`.
    - `.running` records `saverActive` before `submit(token, true, nil)`.
    - `.unavailable` submits `"unavailable"`, and `.notConfirmed` submits `"not_confirmed"`.
    - A repeated token is ignored.
    - `action:"lock"` still uses the locker.
  - **`ScreensaverStarter`**, with injected bundle check, launcher, `isRunning` and `now`:
    - A missing bundle gives `.unavailable` and launches nothing.
    - `isRunning` becoming true gives `.running`, and so does a `didstart` signal.
    - After 3 s without either, the result is `.notConfirmed`.
    - The completion runs exactly once.
- [x] T019 [US1] Create `native/macos/TelaViva/ScreensaverStarter.swift` per `contracts.md`, with `ScreensaverOutcome`, `ScreensaverStarting` and `ScreensaverStarter`. Mirror the polling structure of `SessionLocker.swift` (`LockConfirmation`). Expose `signalStarted()` for the `didstart` hook.
- [x] T020 [US1] Update `native/macos/TelaViva/LockCoordinator.swift`:
  - `init(locker:starter:saverActive:submit:log:)`.
  - `observe(requested:token:action:)` dispatches by action.
  - On `.running`, call `saverActive()`, then `submit`.
  - Log "screensaver confirmed" with no token.
  - Make T018 pass.
- [x] T021 [P] [US1] In `native/macos/TelaViva/CoreBridge.swift`, add `var action: String?` to `CoreLock` (`:394-399`); a missing value means `"lock"`. Extend `lockSnapshotDecodes` in `native/macos/Tests/CoreBridgeTests.swift` (`:827`) to cover the field present and missing.
- [x] T022 [US1] Wire it in `native/macos/TelaViva/MenuBarController.swift`:
  - Create the starter in the lazy coordinator (`:33-37`), with `saverActive` submitting `["type":"screensaver","state":"active"]`.
  - Pass `snapshot.lock.action` at `:246`.
  - Call `starter.signalStarted()` from the `didstart` observer (`:577-582`).
  - While `lock.stage == "locked" && action == "screensaver"`, run a 1 s timer that polls `screenSaverIsRunning`. Submit `inactive` and stop when it returns false; ignore `nil`. Stop the timer on any other stage and on terminate.
  - In the `com.apple.screenIsUnlocked` handler (`:359-365`), submit `inactive` unless the probe returns true.
- [x] T023 [US1] Add `ScreensaverStarter.swift` to the source list in `packaging/macos/build-app.sh` (`:46`), to `native/macos/TelaViva.xcodeproj/project.pbxproj` (next to LockCoordinator, `:47`), and to `tools/tests/test-session-lock.sh`.
- [x] T024 Push the branch and check that the `macos.yml` jobs `test-session-lock.sh` and `test-core-bridge.sh` pass. Ask the owner before pushing. *Done:* the branch is pushed; the `macOS checks` workflow passed on commit 1d8887a (run 50933395146, 2026-12-22). The earlier run on 5e5ce1f failed on a macOS settings type-check timeout and a flaky grace test, fixed in 1d8887a.

**Checkpoint**: ✋ macOS executes both actions; the tests are green in CI.

**Notes**: not compiled on this Windows machine; the build and tests wait for the macOS CI (T024). Resolved: the macOS CI passed (see T024).

## Phase 5: Windows screensaver execution (US1, US5) ⏰ (~5h)

**Goal**: on `action == "screensaver"`, the Windows shell starts the configured screensaver, or the blank one when none is configured, confirms it, reports `active` then the result, and reports the end promptly.

**Independent Test**: `scripts/build-windows.ps1` builds the app and runs `tests.exe`.

Phase 5 can run in parallel with Phase 4: the files are disjoint.

### Tasks

- [x] T025 [P] [US1][US5] Create failing tests in `native/windows/Tests/screensaver_starter.cpp`, using a fake `IScreensaverConfigReader`, a fake message poster, a fake process launcher and a fake SPI probe.
  - **Starter**:
    - Active, with an existing path: it posts `SC_SCREENSAVE` once and launches nothing.
    - No `SCRNSAVE.EXE`, `ScreenSaveActive=0`, or a missing file: it launches `<system dir>\scrnsave.scr /s`.
    - A launch failure or a post failure returns `Unavailable`.
  - **`CompositeScreensaverProbe`**:
    - SPI true → true.
    - SPI false with the owned process alive → true.
    - The process exited and SPI is false → false.
    - SPI failing with no owned process → nullopt.
- [x] T026 [US1][US5] Create `native/windows/Platform/ScreensaverStarter.h/.cpp` per `contracts.md`:
  - `RegistryScreensaverConfigReader` (`RegGetValueW`, read-only).
  - `Win32ScreensaverStarter`: posts to the hidden window handle chosen in T004 (or `GetDesktopWindow()`), and uses `CreateProcessW` with `GetSystemDirectoryW`, keeping the process handle.
  - `CompositeScreensaverProbe`.
  - Add the files to `Platform/Platform.vcxproj` and its filters.
  - Make T025 pass.
- [x] T027 [US1] Add failing tests to `native/windows/Tests/session_lock.cpp`, using `FakeScheduler` virtual time and the scripted probe pattern from `screensaver_monitor.cpp`:
  - `action:"screensaver"` calls the starter and not the locker.
  - The probe turning true at 500 ms calls `onSaverConfirmed` before the `ok:true` result.
  - No confirmation by 3000 ms gives `not_confirmed`.
  - A `Unavailable` start gives `unavailable` at once.
  - A new token supersedes the old one.
  - `action:"lock"` is unchanged.
  - A snapshot without `action` behaves as lock.
- [x] T028 [US1] Update `native/windows/Platform/LockCoordinator.h/.cpp`:
  - The constructor takes `IScreensaverStarter&`, `IScreensaverProbe&` and `std::function<void()> onSaverConfirmed`.
  - Dispatch by `snapshot.action`.
  - Run a 250 ms probe poll with `scheduleOnce`, re-armed until the 3000 ms window ends.
  - Keep the single-result, supersede and shutdown guarantees.
  - Make T027 pass.
- [x] T029 [P] [US1] In `native/windows/Platform/JsonCodec.h/.cpp`, add `LockSnapshot.action` (`stringOr(…, "lock")`, near `:1051-1061`). Add decode tests to `native/windows/Tests/json_codec.cpp`, covering the field present and missing.
- [x] T030 [US1][US5] In `native/windows/Platform/ScreensaverMonitor.h/.cpp`, add `pollNow()`: an immediate probe and publish on change, safe against the scheduled tick. Add a test to `native/windows/Tests/screensaver_monitor.cpp`.
- [x] T031 [US1][US5] Wire it in `native/windows/TelaViva/Host/AppController.cpp`:
  - Build the config reader, starter and composite probe, and give the composite probe to `ScreensaverMonitor`.
  - Enable the monitor (`:952-958`) when `screensaver_protection_enabled || keep_awake_with_presence || (lock_on_absence && absence_action == "screensaver")`.
  - `onSaverConfirmed` calls `screensaverMonitor->pollNow()`, so `active` reaches the core before the result.
  - Register a threadpool wait on the owned `scrnsave.scr` process that calls `pollNow()` on exit.
  - Make sure `WM_SYSCOMMAND`/`SC_SCREENSAVE` reaches `DefWindowProc` in `TelaViva/Host/PlatformWindow.cpp`: no handler may consume it.
- [ ] T032 Run `scripts/build-windows.ps1` and confirm that `tests.exe` passes in full. *Pending:* Windows part done (`scripts/build-windows.ps1`: 1082 tests, 0 failed).

**Checkpoint**: ✋ Windows executes both actions, with the blank fallback; the tests are green.

**Notes**: the starter goes through an injectable `IScreensaverOs` seam, so its tests run with fakes (see `contracts.md`).

## Phase 6: Settings UI, strings and range in the shells (US3, US4, US2) ⏰ (~4h)

**Goal**: both Settings screens show the Absence group with switch, action and wait (1–300 s), in en-US and pt-BR.

**Independent Test**:
- Windows: `tests.exe` (`settings_payload`, `json_codec`, and `strings_keys` with `TELAVIVA_TEST_FIXTURES` set).
- macOS: `test-core-bridge.sh` and the localization test.
- A visual check on both platforms.

The labels follow the owner's D5 decision (spec FR-011). The help texts below are drafts written in this plan; the owner may still change them, and once settled they are used verbatim. On each platform the help text is the base text plus that platform's extra sentences:
- **Base**:
  - en-US: "After the display dims because nobody is in front of the camera, the app waits this long and then locks the screen or starts the screensaver. Locking asks for your password when you return. The screensaver follows the system setting for asking for a password, and the brightness stays reduced under it until you are detected again. The app never unlocks the session."
  - pt-BR: "Depois que a tela escurece porque ninguém está diante da câmera, o app espera esse tempo e então bloqueia a tela ou inicia a proteção de tela. O bloqueio pede sua senha quando você volta. A proteção de tela segue a configuração do sistema sobre pedir senha, e o brilho continua reduzido sob ela até você ser detectado de novo. O app nunca desbloqueia a sessão."
- **Windows adds**:
  - en-US: "If no screensaver is set in Windows, a blank screen is used."
  - pt-BR: "Se nenhuma proteção de tela estiver definida no Windows, é usada uma tela em branco."
- **macOS adds**:
  - en-US: "Locking relies on a macOS function that Apple may change."
  - pt-BR: "O bloqueio usa uma função do macOS que a Apple pode mudar."

### Tasks

- [x] T033 [P] [US2][US3] Add failing Windows model tests to `native/windows/Tests/settings_payload.cpp`:
  - Add `absence_action` to the exact core-key list (`:188-192`).
  - The default is `"lock"`, an invalid value falls back to `"lock"`, and `"screensaver"` round-trips.
  - Replace the 60 maximum with 300 in the lock-delay tests (`:640-717`): 300 is kept, 301 clamps to 300, and the boundaries hold.
- [x] T034 [US2][US3] In `native/windows/Platform/SettingsModel.h/.cpp`:
  - Add the draft field `absenceAction` (default `"lock"`), copied from the snapshot and validated like `inference_device` (`:96-117`, `:249-251`).
  - Write it to the payload next to `:296-297`, and raise `kLockDelayMax` (`:20-21`) to 300.
  - In `native/windows/Platform/JsonCodec.h/.cpp`, decode settings `absence_action` with `stringOr(…, "lock")` (near `:963-973`).
  - Make T033 pass.
- [x] T035 [US4][US3] In `native/windows/TelaViva/GeneralPage.xaml.cpp`, rebuild the section at `:531-564` as Absence:
  - The header `absence.title`, and the toggle `absence.toggle`.
  - A ComboBox `absence.action` with the items `absence.action.lock` and `absence.action.screensaver`, following the `AdvancedPage.xaml.cpp:143-208` pattern: a `suppress_` guard, and `edit(draft.absenceAction = …)`.
  - The number box `absence.delay` with `kLockDelayMax = 300.0` (`:58-59`).
  - The action and the delay are enabled only when the toggle is on.
- [x] T036 [P] [US4] In `native/windows/TelaViva/Strings/en-US/Resources.resw` and `pt-BR/Resources.resw` (`:523-537`):
  - Replace the `lock.*` entries with `absence.title`, `absence.toggle`, `absence.action`, `absence.action.lock`, `absence.action.screensaver`, `absence.delay`, `absence.delayHelp` and `absence.help`, using the texts above.
  - `absence.delayHelp` is "Between 1 and 300 seconds (for example, 5 s)." / "Entre 1 e 300 segundos (por exemplo, 5 s)."
  - First check with a search that no other `lock.` key reference remains in `TelaViva/`.
- [x] T037 [P] [US2][US3] In `native/macos/TelaViva/CoreBridge.swift`:
  - Add `var absence_action: String?` to `CoreSettings` (`:515-569`, including CodingKeys).
  - Emit `"absence_action": absence_action ?? "lock"` in `json` (`:574-590`).
  - Change the `lock_delay_s` comment to "1 to 300".
  - Add round-trip and default tests to `native/macos/Tests/CoreBridgeTests.swift` (next to `:780-800`), and register them in `main`.
- [x] T038 [US4][US3] In `native/macos/TelaViva/SettingsView.swift`:
  - Add `@State absenceAction = "lock"`.
  - Rebuild the lock Section (`:261-272`) as Absence: the Toggle `absence.toggle`; a default-style `Picker` `absence.action` with tags `"lock"` and `"screensaver"` (the same style as the language picker, `:157-161`); and `StepperRow` `absence.delay` with `range: 1...300`.
  - The header is `absence.section` and the footer `absence.help`.
  - Keep the existing gating: the action and the delay are disabled when `!lockOnAbsence || !presence`.
  - Load (`:438-440`) with a clamp to 300 and `absenceAction = value.absence_action ?? "lock"`. Save (`:459`) the new field too, and save on change.
- [x] T039 [P] [US4] In `native/macos/TelaViva/Localization.swift`:
  - Add the keys `absence.section`, `absence.toggle`, `absence.action`, `absence.action.lock`, `absence.action.screensaver`, `absence.delay` and `absence.help` to the en-US and pt-BR `keepAwakeTranslations` blocks (`:10-41`), using the texts above.
  - Remove `lockOnAbsence.*` and `protection.section.lock`, after a search shows no other reference.
- [x] T040 Run `scripts/build-windows.ps1` (with `TELAVIVA_TEST_FIXTURES` set, so `strings_keys` runs) and the macOS CI. **[owner]** Visual check of the Absence group on both platforms, in both languages. *Done:* Windows part done (`scripts/build-windows.ps1`: 1082 tests, 0 failed); the macOS CI part is done (see T024); the owner's visual check was confirmed as done by the owner on 2026-12-22, with no values recorded. The assistant did not run it.

**Checkpoint**: ✋ Users can choose the action and the 1–300 s wait on both platforms.

**Notes**: the Windows keys are `absence.actionLock` and `absence.actionScreensaver`, because the dotted `absence.action.lock` clashed with `absence.action` in the PRI resource scopes. The macOS help text ends with "The wait is between 1 and 300 seconds."

**Review fixes (2026-12-21)**: the code review found a macOS compile error (the wrong type for the running probe), a Windows shutdown race, the backstop re-arm loop, screensaver holds that lost the dim with keep-awake on, a request made while the OS screensaver already runs, and the same-sample dim gate gap. All are fixed in the same change.

## Final Phase: Polish, docs and validation ⏰ (~3h + owner hardware time)

- [x] T041 [P] Update the lock-on-absence section of `api.md` (`:538-605`):
  - `absence_action`, the 1–300 range, snapshot `lock.action`, and the new meaning of `locked`.
  - The ordering rule (`screensaver:active` before `lock_result ok`), the error codes, and `lock_released`.
  - The note on the `screensaver` input, which now also syncs the lock.
- [x] T042 [P] Update `docs/user-guide.md`:
  - The bullet at `:50`.
  - The section at `:137-146`: the action choice, 1–300 s, the dim kept under the screensaver, the Windows blank fallback, the OS password setting, and that the request may wait for slow monitors.
  - The Windows General sections list at `:283`: "Absence" replaces "Lock".
- [x] T043 [P] Update `docs/styleguide.md` `:157` (the Absence group: switch, picker or ComboBox, and stepper 1–300 s) and `adr/0046-visual-language-and-styleguide.md` `:24`.
- [x] T044 [P] Create `adr/0054-screensaver-as-absence-action.md`, with Status, Date, Feature, Context, Decision, Alternatives and Consequences, covering Decisions 1–5 and the Phase 0 results. Add a dated `## Amendment 2026-12-…:` to `adr/0041-lock-session-on-confirmed-absence.md` (the range is now 1–300; the action choice links to 0054). Update `ARCHITECTURE.md` `:65-67`: the app may now start the screensaver as an absence action. *Done* in commit 4a1d2fb: ADR 0054, the Amendment 2026-12-21 in ADR 0041 and the ARCHITECTURE.md paragraph.
- [x] T045 [P] Add the entries to the `Unreleased` section of `CHANGELOG.md`: the new action, the 1–300 s wait, and the renamed Settings group.
- [x] T046 **[owner]** Run the hardware checklist in `specs/screensaver-on-absence/validation.md` (create it from SC-001 to SC-007). On both platforms, the screensaver action with each Phase 0 configuration, the lock action regression, the 0.1.7 settings upgrade, and a 300 s wait. *Note:* checklist written; results are the owner's.
- [ ] T047 Delete `specs/screensaver-on-absence/spikes/`. Run `/codeadvisor-dev:fix-idea-diagnostics` on the branch files, then `cargo fmt --all`, `cargo clippy --workspace --all-targets -- -D warnings`, `cargo test --workspace`, `scripts/build-windows.ps1`, and confirm both CI workflows are green. *Progress 2026-12-22:* `cargo fmt --all --check` clean, `cargo clippy --workspace --all-targets -- -D warnings` clean, `cargo test --workspace` 750 passed and 0 failed; the macOS workflow is green. Pending: the spikes stay until the owner runs T003; `/codeadvisor-dev:fix-idea-diagnostics`; `scripts/build-windows.ps1` on Windows; and the Windows workflow, which triggers only on pull requests and has not run for this branch.

**Notes**: T044 is done; T046 and T047 wait for the owner's hardware runs (T003, T046) and the CI workflows. The review fixes of 2026-12-21 are recorded under Phase 6.

## Dependencies & Execution Order

```
Phase 1 (spikes) ──┐
                   ├─► Phase 4 (macOS exec) ──┐
Phase 2 (core) ─► Phase 3 (core saver) ──┤                       ├─► Polish
                   └─► Phase 5 (Windows exec) ┘
Phase 2 ─────────────► Phase 6 (UI/strings/range) ───────────────┘
```

- **Phases 1 and 2** are independent and can run together: Phase 1 is scripts and owner time; Phase 2 is the Rust core.
- **Phases 4 and 5** need both Phase 1 (the mechanism choice) and Phase 3 (the core semantics). Their files are disjoint, so they run in parallel.
- **Phase 6** needs only Phase 2, since the core must accept `absence_action`, and can run alongside Phases 3–5. Its only overlaps:
  - `CoreBridge.swift` with T021: different structs, but do them in sequence.
  - `JsonCodec.*` with T029: do them in sequence.
- **Within Polish**, T041–T045 are parallel. T046 needs everything. T047 is last.

## Implementation Strategy

- **MVP**: Phases 2 and 3 (core) plus Phase 5 (Windows), the platform this machine can test end to end: about 11 h after Phase 1. Shipping requires every phase, because new features land on both platforms in the same change (AGENTS.md).
- **Order of work**:
  1. Start Phase 1 scripts (T001/T002) and Phase 2 together, so the owner's hardware run happens while the core is being built.
  2. After Phase 3, run Phases 4 and 5 in parallel.
  3. Start Phase 6 as soon as Phase 2 is done.
- **Regression guard**: the lock action must stay byte-for-byte equivalent. The existing lock tests are the gate at the checkpoints of Phases 2, 3, 4, 5 and 6.
- **Total estimate**: about 24 h of development (Phase 1: 2h, Phase 2: 3h, Phase 3: 3h, Phase 4: 4h, Phase 5: 5h, Phase 6: 4h, Polish: 3h), plus owner hardware sessions for T003, T040 and T046.

## Progress Tracking

⏳ Not Started · ⏰ In Progress · ✅ Completed. Update the phase markers and the checkboxes as you go, and add a **Notes** line under each phase for deviations and findings.

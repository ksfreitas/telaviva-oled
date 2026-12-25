# Tasks: Stronger absence confirmation and new camera defaults

**Branch**: `feat/absence-confirmation-and-camera-defaults` **Specs**: [spec.md](spec.md) **Architecture**: [architecture.md](architecture.md) **Contracts**: [contracts.md](contracts.md) **Status**: Implemented, T036 pending ⏰

Times are for the coding agent. They leave out build and test runs, whose duration was not measured, the macOS CI, and the owner's hardware checks.

Line numbers refer to commit `1a36114`. Find the code by name if they have moved. Code comments, documents and commit messages are in en-US. UI texts exist in en-US and pt-BR.

## Phase 1: Setup ✅ (~1 min)

- [x] T001 Record the baseline before any change: `cargo test --workspace --locked`, `cargo clippy --workspace --all-targets --locked -- -D warnings`, `cargo fmt --all -- --check`, and `scripts/build-windows.ps1 -NoZip` (it also runs the native tests). Note existing failures under Phase 1 Notes.

**Notes**: Baseline green before any change: cargo test, clippy, fmt, and the Windows build with 1116 native tests, 0 failures.

## Phase 2: Foundational - hold a session in the lifecycle ✅ (~2 min)

⚠️ CRITICAL: blocks Phase 4

- [x] T002 In `crates/telaviva-core/tests/camera_lifecycle_contract.rs`, add tests that fail first:
  - `hold_session` returns null and adds no `state` key.
  - While held, `frame` returns `discard_warmup` before 5 s and `assessment_expired` at 5 s; the next frame after that is assessed normally.
  - A held `single_frame` session returns stop on an identical `reconcile`, and no stop when the new capture mode is `continuous_return` with the same camera and sensor, also with a new generation.
  - A held session stops on a camera, sensor or mode change.
  - `cancel_deadlines` and `begin_acquisition` end the hold.
  - Without a hold, `single_frame` to `continuous_return` on the same camera no longer stops, and `continuous_return` to `single_frame` still does.
  - A missing, negative or non-numeric `now` and an unknown field are rejected and leave the state unchanged.
- [x] T003 In `crates/telaviva-core/src/camera_lifecycle.rs`:
  - Add the private field `hold_deadline: Option<f64>` and `pub fn hold_session(&mut self, now: f64)`, which sets it to `now + ACQUISITION_TIMEOUT` when `eligible()`.
  - Add `Event::HoldSession { now }`, parsed from `"hold_session"` like `begin_dark_settle`, with a null value.
  - In `frame`, check the hold first: at or past the deadline, call `cancel_deadlines` and return `AssessmentExpired`; before it, return `DiscardWarmup`.
  - In `reconcile_with_sensor`, take the hold with `take()`. Drop the condition on the previous capture mode from `retain_return`. Count a held session as changed, so it stops unless a retain rule applies.
  - Clear the hold in `cancel_deadlines` and `begin_acquisition`. Do not add it to `state_value`.
- [x] T004 [P] In `include/telaviva_core.h`, add `hold_session {now}` to the lifecycle event list in the comment. The ABI version stays 1.

**Checkpoint**: ✋ `cargo test -p telaviva-core` passes

**Notes**: Done. One change from the plan: a negative `now` is accepted by `hold_session`, as by the other timed events (contracts.md asks for the same validation), so that test case was dropped.

## Phase 3: US-002 Look again before deciding (P1) ✅ 🎯 MVP (~5 min)

**Goal**: an absence after a presence needs three more checks, one per second. **Independent Test**: the core tests alone show the fourth no-face check dimming, and a face at any earlier point cancelling.

### Tests first

- [x] T005 [US2] Create `crates/telaviva-core/tests/absence_confirmation_contract.rs`, with helpers in the style of `keep_awake_presence.rs`. Cover:
  - After a face, no-face checks 1 to 3 do not dim, and report presence `present`, 1000 ms and `continuous_return`; the fourth dims every protected awake monitor and the built-in screen.
  - A face after 1, 2 or 3 no-face checks returns to `single_frame` and the check interval, and the next confirmation needs four again.
  - With no earlier face, the first no-face check dims. Same after `insufficient_light`, `unavailable`, a camera change, wake of the only monitor, and a brightness-gate suspension.
  - A settings save, a power event that does not suspend, and a newly connected monitor keep the earlier presence and the running count.
  - An infrared `unusable` report during a confirmation keeps the count.
  - "Keep awake" stays requested through checks 1 to 3 and is released at the fourth, also with brightness protection off.
  - The lock stage stays `idle` through checks 1 to 3 and arms at the fourth.
  - The return interval setting does not change the 1000 ms.
  - `drain_diagnostics` returns `absence_check_started`, and `absence_check_cancelled misses=2` after a face at that point.
- [x] T006 [P] [US2] Update the tests that encode the old count, cadence or status in `crates/telaviva-core/tests/core_contract.rs`: 935, 1471, 2128, 3151, 4385, 5135, 5162, 5183, 5227. Rename those whose name states two misses. Where a test is about a clean start, give it an earlier face, so it still proves something. 1471 becomes: a face, one no-face check, suspension by low brightness, resume, then one no-face check dims (D2).
- [x] T007 [P] [US2] Same in `builtin_protection_contract.rs` (188, 265) and `infrared_presence_contract.rs` (350, 377, 401, 455, 610).
- [x] T008 [P] [US2] Same in `keep_awake_presence.rs` (99, 138, 213) and `lock_on_absence.rs` (165, 179, 329, 399, 598, 1044). In 213, move `absent` out of the immediate-release loop. Read 841 as well; the inventory was not sure about it.
- [x] T009 [P] [US2] In `face_confidence.rs` (227), keep the 0.56 expectation: the score of the last check is shown during a confirmation. Add an assertion that presence is still `present`.

### Implementation

- [x] T010 [US2] In `crates/telaviva-core/src/core.rs` and `src/builtin.rs`, replace the counters (one agent, both files):
  - Add `ABSENCE_CONFIRM_CHECKS: u8 = 3`, `ABSENCE_CONFIRM_INTERVAL_MS: f64 = 1000.0` and `misses_since_face: Option<u8>`, with a comment on its three states.
  - Remove `Monitor.misses`, `BuiltIn.misses` and every reset of them. `clear_presence_dim` and `BuiltIn::clear_presence` keep clearing the dim.
  - Set `None` in the `insufficient_light` and `unavailable` branches, on a camera change in `update_settings`, and in `reconcile_camera` where the mode is `disabled` or `suspended`. Do **not** touch it in `bump_camera_generation`.
- [x] T011 [US2] In `Core::presence` (`core.rs`):
  - `present`: log `absence_check_cancelled misses=N` when a confirmation was running, then set `Some(0)`.
  - `absent`: keep the early return outside `face` mode. With `Some(n)` and `n < 3`: store `n + 1`, update only `last_face_confidence`, log `absence_check_started` when `n` was 0, and return without touching keep awake, dims or the lock.
  - Otherwise confirm: set `None`, invalidate keep awake, set `last_presence` to `absent`, and dim every awake protected monitor and the protected, available built-in screen. The lock block stays as it is.
- [x] T012 [US2] In `snapshot_value` (`core.rs`), replace `absence_confirmation_pending` with `fn confirming_absence(&self) -> bool` (`misses_since_face` between 1 and 3). In face mode it gives 1000 ms, after the resume and infrared-fallback case and before the dimmed case.
- [x] T013 [US2] In `snapshot_value`, set `capture_mode` in the order of the table in Decision 4, and remove the `keep_awake_monitoring_active` case. Update `keep_awake_presence.rs` 58 and 95 to expect `single_frame`, rename 58, and add the four combinations of "Keep camera on" and "Keep awake" for a normal check, a confirmation and a dimmed wait.

**Checkpoint**: ✋ `cargo test`, `clippy` and `fmt` pass. The rule works on both platforms; the camera may still reopen once at the start of a confirmation.

**Notes**: Done. The new tests failed first (17 of 18). Existing tests were updated after the implementation, guided by the failures. Three new tests expected presence "present" after a new camera generation and were corrected to null, as contracts.md says.

## Phase 4: US-003 Camera already open (P1) ✅ (~4 min)

**Goal**: one camera session from the first no-face check to the return. **Independent Test**: the Windows driver test counts one `open` for the whole sequence.

- [x] T014 [US3] In `native/windows/Tests/camera_lifecycle_driver.cpp`, add tests that fail first, using the real lifecycle:
  - A `single_frame` no-face check leaves the camera open; further frames are not analyzed.
  - A following `continuous_return` snapshot keeps the session, and the whole sequence (three checks, dimmed wait, face, `single_frame`) has one `open` and one `close`.
  - A following `single_frame` snapshot closes the camera and schedules the next check.
  - A dropped report does not hold the session.
  - The same sequence on an infrared session.
  - No snapshot for 5 s: the next frame closes the camera.
  - Every open asks for about 2 fps.
- [x] T015 [US3] In the same file, update `lifecycle_driver_face_absent_reports_absent_without_camera_status` (362): the camera stays open until the next snapshot. Check the other tests with an `Absent` result (805, 828, 841, 993, 1059, 1179, 1374, 1445) and change only those that expect a close.
- [x] T016 [US3] In `native/windows/Platform/CameraLifecycleDriver.cpp`:
  - Make `reportLocked` return whether it submitted.
  - In `onFrame`, when a submitted face result is `Absent` and the session would close, send `timedEvent("hold_session", clock_.steadySeconds())` and keep it open. Apply to color and infrared.
  - Open every session at `kRetainedFps`, and correct the comment on that constant.
  - In `CameraLifecycleDriver.h`, document the `hold_session` event.
- [x] T017 [P] [US3] In `native/macos/TelaViva/CameraLifecycle.swift`, add `holdSession(now:)` with `acknowledge`. In `native/macos/Tests/CameraLifecycleBridgeTests.swift`, test it: a hold, then `continuous_return` keeps the session, and a hold, then `single_frame` stops it.
- [x] T018 [US3] In `native/macos/TelaViva/PresenceCamera.swift` (needs T017):
  - Make `report` return, as a discardable result, whether it submitted.
  - At the end of `captureOutput`, when the submitted status is `absent` and `keepSessionOpen` is false, call `lifecycle.holdSession(now: cameraClockNow())` and set `keepSessionOpen = true`.
  - In `apply`, when an open session goes from a one-frame to a continuous capture mode without a stop, call `setCaptureRate()` once. Correct the comments that say the rate is set only at the start.

**Checkpoint**: ✋ Windows build and native tests pass. macOS is written but not compiled until the macOS CI runs.

**Notes**: Done. The Windows driver tests pass. The Swift code is written but not compiled.

## Phase 5: US-001, US-004, US-005 Defaults and texts (P2) ✅ (~3 min)

**Goal**: "Keep camera on" is off where nothing was saved, and infrared stays on. **Independent Test**: load a settings file without the keys, one with `true` and one with `false`.

- [x] T019 [US1] Tests first: in `core_contract.rs`, change 25, 50 and 134 to expect `false`, keep the explicit `false` case, and add an explicit `true` that survives loading. In 1037, the default gives `single_frame`; rename it.
- [x] T020 [P] [US1] In `native/windows/Tests/settings_payload.cpp`, change 218 and 540 to `false` and rename 540. Make sure one round-trip test uses `true`, now the non-default value.
- [x] T021 [P] [US1] In `native/macos/Tests/CoreBridgeTests.swift`, add a test that a snapshot without `always_on_camera` encodes `false`, and that an explicit `true` stays `true`.
- [x] T022 [US1] In `crates/telaviva-core/src/settings.rs`, use `#[serde(default)]` at 63 and `always_on_camera: false` at 318. Do not touch `infrared_presence`.
- [x] T023 [P] [US1] Windows fallbacks to `false`: `JsonCodec.h` 57, `JsonCodec.cpp` 961, `SettingsModel.h` 22 (all in `native/windows/Platform/`).
- [x] T024 [P] [US1] macOS fallbacks to `false`: `SettingsView.swift` 28 and 532, `CoreBridge.swift` 587, `PresenceCamera.swift` 163 (all in `native/macos/TelaViva/`). Run after T018, which edits the last file.
- [x] T025 [US1] Replace the texts in both `Resources.resw` files and in `Localization.swift` (lines 5 and 6), in one task because `ui_parity.rs` compares them. `alwaysOnCameraWarningTitle` exists only on Windows and stays that way, so the warning text must make sense alone.

  | Key | en-US | pt-BR |
  |---|---|---|
  | `alwaysOnCameraHelp` | Keeps the camera on between checks while respecting battery and display sleep pauses. When this is off, the camera still stays on while the app confirms that you left and waits for you to return. | Mantém a câmera ligada entre as verificações, respeitando as pausas por bateria e tela desligada. Com esta opção desligada, a câmera ainda fica ligada enquanto o app confirma que você saiu e aguarda seu retorno. |
  | `alwaysOnCameraWarningTitle` | When to turn this on | Quando ligar esta opção |
  | `alwaysOnCameraWarning` | Turn this on if your camera misses faces or reports "low light" when it opens for each check. The camera and its light then stay on and use more energy. | Ligue esta opção se a câmera deixa de ver rostos ou indica "pouca iluminação" ao abrir a cada verificação. A câmera e a luz dela ficam ligadas e consomem mais energia. |

- [x] T026 [US4] Confirm, without changing them, that the tests for the infrared default still pass: `infrared_presence_contract.rs` 134 and 152, and `settings_payload.cpp` 815.

**Checkpoint**: ✋ All Rust and Windows tests pass, including `ui_parity`

**Notes**: Done. Two Windows snapshot fixtures that held the old default were updated too.

## Final Phase: Polish ⏰ (~5 min)

- [x] T027 [P] Create `adr/0057-confirm-absence-on-one-camera-session.md` (format of ADR 0053) with Decisions 1 to 6 and 8, the owner's decisions D2 to D5, the rejected options, and what is not verified on hardware. Add it to the index in `ARCHITECTURE.md`.
- [x] T028 [P] Add a dated amendment to these ADRs, without rewriting their text: 0002 (two-check rule), 0003 (default off, retained session during the confirmation, one rate change on macOS), 0030 (superseded by 0057), 0040 (release after confirmation, camera closed between checks). Add a one-line dated note to 0006, 0009, 0041 and 0054, which mention two misses.
- [x] T029 [P] Update `docs/user-guide.md` (54, 60, 62, 82-85, 90, 122, 147, 153, 181) and `README.md` (24, 96).
- [x] T030 [P] Update `ARCHITECTURE.md` (12, 59, 63, 103, 115, 122, 124, 132, 181, 348, 396, 474, 478) and add a section for this feature with links to the spec folder and ADR 0057. In dated sections, add a pointer instead of rewriting history.
- [x] T031 [P] Update `api.md` (36, 40, 258, 270, 527, 543, 547) and document `hold_session` and the retention rule next to the lifecycle events (114).
- [x] T032 Add to `CHANGELOG.md` under Unreleased: the confirmation, the camera staying open until the return, the new default with an upgrade note (saved values are kept, and how to turn it off), and "Keep awake" releasing only after the confirmation.
- [x] T033 [P] Reword the test names and comments that still say "two misses" or "first absence releases" and only describe the old rule: `keep_awake.cpp` 268 and 287, `KeepAwakeTests.swift` 102, and the core tests found with `git grep -n -i -E "two[_ -](fresh[_ -])?(miss|absent)"`. No assertion changes here.
- [x] T034 Run the full checks of T001 again, plus `cargo clippy -p telaviva-inference --all-targets --features directml --locked -- -D warnings`. Compare with the baseline and review the whole diff against FR-001 to FR-019.
- [x] T035 Create `specs/absence-confirmation-and-camera-defaults/validation/hardware-checklist.md`, with every row "Not run":
  - Windows: camera light stays on without blinking from the first no-face check to the return, with "Keep awake" on and off; it is off between normal checks; time to dim; turning the head does not dim; infrared camera; low light with one-frame checks; SC-007 over a work session.
  - macOS: the same, plus whether the light blinks when a confirmation starts.
- [ ] T036 With the owner's approval to push, open the pull request so the macOS CI compiles and tests the Swift changes. Until it passes, report macOS as not verified.

**Notes**: Done except T036, which waits for the owner's approval to push. Last run: cargo test, clippy (also with DirectML), fmt and the Windows build with 1124 native tests, 0 failures. Hardware checks are not run.

## Dependencies & Execution Order

```
Phase 1 ─► Phase 2 ─────────────► Phase 4 ─► Phase 5 ─► Polish
        └► Phase 3 (MVP) ───────►
```

- Phases 2 and 3 touch different source files, so they can run at the same time. Phase 4 needs both.
- Phase 5 does not depend on the new behavior, but T019 shares `core_contract.rs` with T006, and T024 shares `PresenceCamera.swift` with T018. Run it after Phase 4.
- T010 to T013 are in one file and go in order, to one agent.
- Real parallel groups: T006 to T009; T016 with T017; T020, T021 and T023; T027 to T031, except that T027 and T030 both edit `ARCHITECTURE.md`, so give them to one agent.

## Implementation Strategy

- **MVP**: Phases 1 to 3. The false-absence protection works on both platforms, with one possible camera reopen at the start.
- **Then**: Phase 4 removes the reopen, and Phase 5 changes the default. Phase 5 comes last on purpose: the new default makes one-frame sessions common, and Phase 4 is what makes them behave well.
- **Who does what**: Haiku agents edit, with briefings that give the file, the before and after, and what not to touch. The coordinator runs the tests and reviews each diff. One agent per file at a time.
- **Commits**: one per phase, following the project's types (`feat`, `bug`, `chore`).
- **Not included**: version bump, tag and release.

## Progress Tracking

⏳ Not Started · ⏰ In Progress · ✅ Completed - update as you go, including the Notes of each phase.

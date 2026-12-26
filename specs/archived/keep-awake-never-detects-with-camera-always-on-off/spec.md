# Bug: Keep awake never detects a face when "Keep camera on" is off

## Bug Description

With **Keep awake while a face is detected** on and **Keep camera on** off, the app can stay in a loop in which it never runs a conclusive face check. To the user, the app looks open but idle: the camera is almost always off, the display is not dimmed on absence, the absence action never arms, and the computer is not kept awake.

- **Expected:** keep awake holds the camera session open between checks, even when **Keep camera on** is saved as off (`docs/user-guide.md`, "Keep awake while present"; `api.md`, "Keep awake with presence"). A first frame that is dark only because auto-exposure has not settled is not reported as low light.
- **Actual:** the session closes after every check. Each face check starts on a cold camera, its first frame is dark, `insufficient_light` is reported at once, and the app goes back to the light-only cycle.

Observed on 2026-12-26 on a MacBook Pro (Apple M5 Pro, built-in camera, app 0.1.8), over two full cycles of the live debug log:

| Time | Event |
|---|---|
| 11:50:37.746 | Face check starts the camera |
| 11:50:38.479 | First frame: `insufficient_light`; the camera closes after 0.7 s |
| 11:50:48 to 11:50:53 | Light check with a 5 s settle: `usable_light`; the camera closes |
| 11:51:04 to 11:51:09 | Second light check: `usable_light`; the camera closes, face mode resumes in 60 s |
| 11:52:10 | Face check on a cold camera: `insufficient_light` again, and the cycle repeats |

The four settled light checks all reported usable light, so the room was not dark. The app held no power assertion.

## Problem Statement

`capture_mode` is `continuous_monitoring` for two independent reasons: `always_on_camera` or an active `keep_awake_with_presence`. The code that keeps the session open checks only the first reason, and the code that waits for exposure excludes `continuous_monitoring` altogether. With keep awake alone, the session is therefore neither retained nor given time to settle.

## Solution Statement

Two small changes, equivalent on macOS and Windows:

1. **Retention follows the capture mode.** The core already emits `continuous_monitoring` only when the session must stay open, so that mode alone is enough to retain it. Change the shared lifecycle (`should_keep_session` and `reconcile`) and the Windows driver's own copy of the rule (`keepSessionOpen`). macOS reads `should_keep_session` and needs no retention change.
2. **The dark settle also applies to `continuous_monitoring`.** A dark face frame starts the existing 5 s settle before `insufficient_light` is reported. `begin_dark_settle` in the core already accepts any capture mode in face mode, so only the two shell guards change.

`continuous_return` keeps both of its current behaviors: the shells already retain it, and it reports a dark frame at once. The second is a recorded decision (ADR 0003, amendment on dark-frame settle) with a Windows test.

Rejected alternatives:

- **Retention only.** It would break the endless loop, but every cold start would still lose its first check and wait through two light checks plus a full sampling interval.
- **Forcing `always_on_camera` to true when keep awake is on.** It rewrites a saved preference, which ADR 0040 rules out.
- **Passing `always_on || keep_awake` from each shell.** It duplicates core policy in two shells.

## Steps to Reproduce

1. Use a camera whose first frame after opening is dark, such as the MacBook built-in camera in ordinary indoor light.
2. In Settings, turn on presence protection and **Keep awake while a face is detected**, and turn off **Keep camera on** (Advanced page).
3. Sit in front of the camera with the session unlocked and run:

   ```sh
   /usr/bin/log stream --level debug --style compact --predicate 'process == "TelaViva" AND subsystem == "com.telaviva.oled" AND category == "wake"'
   ```

4. Watch for one sampling interval plus 40 seconds. Each `mode=face` check opens the camera again (`start_running`) and reports `insufficient_light` right after `first_frame`; the light checks then report `usable_light`. `present` never appears.
5. `pmset -g assertions | grep -i telaviva` prints nothing.

Deterministic reproduction: the new tests in steps 1 and 3 below fail before the fix.

## Root Cause Analysis

Keep awake was added after the camera lifecycle, and it introduced a second reason for `continuous_monitoring`. The lifecycle was not updated for it.

1. **Capture mode is correct.** `crates/telaviva-core/src/core.rs:2254` returns `continuous_monitoring` while keep awake monitoring is active, whatever `always_on_camera` says.
2. **Retention is wrong.** `crates/telaviva-core/src/camera_lifecycle.rs:165` requires `always_on`, which both shells fill from `settings.always_on_camera`. With it off:
   - macOS computes `keepSessionOpen` as false (`PresenceCamera.swift:491`) and stops the session after each result.
   - Windows does the same through its own condition (`CameraLifecycleDriver.cpp:448`).
   - `reconcile` (`camera_lifecycle.rs:212`) also asks for a stop on every generation or mode change, for the same reason.
3. **The settle is skipped.** Both shells start the dark settle only when the capture mode is `single_frame` (`PresenceCamera.swift:547`, `CameraLifecycleDriver.cpp:362`). That guard assumed that a continuous session is already warm, which is not true for its first frame, and never true while defect 2 closes the session every time.
4. **Together they loop.** Dark cold frame, `insufficient_light`, two settled light checks, face mode after the sampling interval, another cold camera, another dark frame.

The combination escaped the tests. `keep_awake_presence.rs` checks the snapshot but not the lifecycle; the Windows driver tests use `continuous_monitoring` only with always-on set; and `should_keep_session_requires_always_on_and_continuous_capture` asserts the faulty rule ("a session needs always-on").

`always_on_camera` defaults to true, so only installs that saved it as false are affected. With it on, defect 3 still delays the first detection after a cold start, but the session stays warm and the app recovers.

## Relevant Files

- `crates/telaviva-core/src/camera_lifecycle.rs`: the retention rule, in `should_keep_session` and `reconcile_with_sensor`.
- `crates/telaviva-core/tests/camera_lifecycle_contract.rs`: contract tests; one assertion encodes the bug.
- `native/macos/TelaViva/PresenceCamera.swift`: the dark-settle guard in `captureOutput`.
- `native/macos/Tests/CameraLifecycleBridgeTests.swift`: drives the core lifecycle from Swift. `PresenceCamera` has no unit test because it needs AVFoundation.
- `native/windows/Platform/CameraLifecycleDriver.cpp`: `keepSessionOpen`, the dark-settle guard in `onFrame`, and `startDarkSettle`.
- `native/windows/Platform/CameraLifecycleDriver.h`: the comment that describes `begin_dark_settle`.
- `native/windows/Tests/camera_lifecycle_driver.cpp`: driver tests with fakes and the real core lifecycle.
- `api.md`: the definition of `should_keep_session` and the shell use of the dark settle.
- `adr/0003-camera-lifecycle-and-display-suspension.md`: the settle decision that this fix changes; needs a dated amendment.
- `CHANGELOG.md`: the `Unreleased` entry.

`docs/user-guide.md` and ADR 0040 already describe the intended behavior and do not change.

## Step by Step Tasks

### 1. [x] Add the failing core tests

In `crates/telaviva-core/tests/camera_lifecycle_contract.rs`:

- Rename `should_keep_session_requires_always_on_and_continuous_capture` to `should_keep_session_follows_the_capture_mode`. Change the `monitoring` case (`always_on` false) to expect `should_keep_session()` to be true, with the message "continuous monitoring keeps its session without always-on". Add a case for `continuous_return` with `always_on` false that expects false, because the shells hold that session themselves. Keep the other cases.
- Add `monitoring_session_without_always_on_survives_mode_and_generation_changes`. With `always_on` false and the same camera, `reconcile` returns false for `face` generation 1, `light_only` generation 2 and `face` generation 3, all in `continuous_monitoring`. It then returns true for `face`, `single_frame`, generation 4.
- Add `monitoring_session_without_always_on_still_stops_when_required`. From an eligible `continuous_monitoring` session, `reconcile` returns true for a different camera id and, in a separate lifecycle, for `suspended` with capture `stopped`.
- Add `continuous_monitoring_face_dark_settle_runs_once_per_acquisition`. In face mode, `begin_dark_settle` returns true after `begin_acquisition`, a frame inside 5 s is `DiscardWarmup`, the frame at the deadline is `AssessPresence`, and a second `begin_dark_settle` returns false. This one passes before the fix; it pins the contract that both shells will rely on.

Run the file and confirm that the first two tests fail for the expected reason.

### 2. [x] Fix retention in the core

In `crates/telaviva-core/src/camera_lifecycle.rs`:

- Add a private helper next to `is_continuous`:

  ```rust
  /// True when the policy holds the session between samples. The core emits `continuous_monitoring`
  /// only when the session must stay open, for always-on or for keep awake, so that mode is enough.
  fn retains_session(capture_mode: &str, always_on: bool) -> bool {
      capture_mode == "continuous_monitoring" || (always_on && is_continuous(capture_mode))
  }
  ```

- `should_keep_session`: return `self.eligible() && retains_session(&self.capture_mode, self.always_on)`.
- `reconcile_with_sensor`: replace `retain_always_on` with `retain_open`. The previous state must satisfy `self.always_on || self.capture_mode == "continuous_monitoring"` and the next one `retains_session(capture_mode, always_on)`, with `next_eligible` and `same_camera` as today. Use `retain_open` in `must_restart`.

Do not change `retain_return`, the event schema, the state fields or the ABI version. `always_on` stays in the `reconcile` event.

### 3. [x] Add the failing Windows driver tests

In `native/windows/Tests/camera_lifecycle_driver.cpp`, using `Rig`, `snapshotFor` and `advanceSeconds`:

- `lifecycle_driver_monitoring_without_always_on_keeps_the_camera_open`: the existing always-on test with `alwaysOn` false. Expect one open, zero closes and two analysed frames.
- `lifecycle_driver_monitoring_without_always_on_survives_low_light_recovery`: move from `face` generation 3 to `light_only` generation 4 and back to `face` generation 5, all in `continuous_monitoring`. Expect one open and zero closes.
- `lifecycle_driver_dark_monitoring_frame_settles_then_reports_present`: a dark first frame submits nothing and leaves the camera open. A repeated snapshot of the same generation during the settle starts no new check. After 5 s a `Present` frame is reported, and `insufficient_light` never is.
- `lifecycle_driver_dark_monitoring_frame_still_dark_after_settle_reports_insufficient_light`: exactly one `insufficient_light`, after the settle, with the camera still open.

Leave `lifecycle_driver_continuous_return_reports_insufficient_light_at_once` unchanged and passing. Adjust only its comment, "Continuous capture skips the dark settle", to say "Return capture".

### 4. [x] Fix the Windows driver

In `native/windows/Platform/CameraLifecycleDriver.cpp`:

- `keepSessionOpen()`: return `continuous()`. Both continuous modes hold the session. `alwaysOn_` is still sent in the `reconcile` event.
- `onFrame`: change the guard `captureMode_ == "single_frame"` to `captureMode_ != "continuous_return"`.
- `startDarkSettle`: once the core accepts the settle, set `inferenceRequested_ = true` when `continuous()`. `onFrame` cleared it before the analysis, and without it the settled frame is dropped and a new snapshot could schedule a second check.
- Update the comment above `startDarkSettle` and the `begin_dark_settle` lines in `CameraLifecycleDriver.h` to cover single-frame and monitoring face samples.

### 5. [x] Fix the macOS shell

In `native/macos/TelaViva/PresenceCamera.swift`, `captureOutput`:

- Change the guard `captureMode == "single_frame"` to `captureMode != "continuous_return"`.
- Inside that branch, before `scheduleDarkSettleCheck()`, set `inferenceRequested = true` when `captureMode == "continuous_monitoring"`, for the same reason as on Windows.
- Update the comment above the guard: a dark face sample gets one settle window, except in return capture.

Retention needs no change here, because `keepSessionOpen` reads `lifecycle.shouldKeepSession`.

### 6. [x] Add the macOS bridge test

In `native/macos/Tests/CameraLifecycleBridgeTests.swift`, add `monitoringWithoutAlwaysOnKeepsTheSession` and call it from `main`. With `alwaysOn: false` and `continuous_monitoring`:

- `shouldKeepSession` is true, and the change from `face` generation 1 to `light_only` generation 2 does not request a stop.
- Back in `face`, `beginDarkSettle` returns true, a frame inside the window is `.discardWarmup` and the frame at the deadline is `.assessPresence`.

### 7. [x] Update the documentation

- `api.md`: redefine `should_keep_session` as true when `eligible` is set and the capture mode is `continuous_monitoring`, or `continuous_return` with `always_on`. In the `begin_dark_settle` row, add that the shells use it for `single_frame` and `continuous_monitoring` face samples and not for `continuous_return`.
- `adr/0003-camera-lifecycle-and-display-suspension.md`: add a dated amendment with the two decisions, the reason (keep awake is a second source of `continuous_monitoring`), and the consequence: in a dark room, a monitoring check may take 5 s longer to report low light.
- `CHANGELOG.md`, under `Unreleased`, add `### Fixed` with one entry: on macOS and Windows, keep awake with **Keep camera on** turned off no longer closes the camera after each check or gets stuck on "low light".

Do not bump the version; that belongs to the release procedure in `AGENTS.md`.

### 8. [ ] Run the Validation Commands (partly done, see Implementation Record)

Run everything below. Record in this file what ran and what did not, including the Windows and hardware checks.

## Validation Commands

Before the fix, after steps 1 and 3, the new retention tests must fail:

```sh
cargo test -p telaviva-core --locked --test camera_lifecycle_contract
```

After the fix, on macOS:

```sh
cargo fmt --all -- --check
cargo clippy --workspace --all-targets --locked -- -D warnings
cargo test --workspace --all-targets --locked -- --skip bundled_runtime_executes_pinned_model_on_cpu
cargo build --release --target aarch64-apple-darwin -p telaviva-core
tools/tests/test-camera-lifecycle-bridge.sh
tools/tests/test-camera-lifecycle.sh
tools/tests/test-core-bridge.sh
tools/tests/test-keep-awake.sh
tools/tests/test-session-lock.sh
./scripts/build-macos.sh
```

The four Cargo commands share the build lock, so run them in sequence. The five `tools/tests` scripts use separate temporary folders and can run in parallel once the release core library is built.

After the fix, on Windows (or in the `windows.yml` workflow):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-windows.ps1
```

Live check on the affected Mac, with the new build installed and the same settings (keep awake on, **Keep camera on** off):

1. Repeat "Steps to Reproduce" for two sampling intervals.
2. Expect one `start_running` and no further one between checks, `presence_report status=present` while someone is in front of the camera, and the camera indicator on.
3. `pmset -g assertions | grep -i telaviva` now lists the app's request.
4. Turn keep awake off: the camera closes between checks again, because **Keep camera on** is off.
5. Lock the session: the camera stops. Unlock it: detection resumes.

## Notes

- **Workaround until the fix is installed:** turn on **Keep camera on** in Settings > Advanced. By reading the code, detection should then recover within about 90 seconds with a 60-second interval. This was not run.
- **Energy:** the camera and its indicator will stay on while keep awake is on, including on battery. That is the documented behavior, but users with **Keep camera on** off will notice it for the first time.
- **Not included:** applying **Suspend checks on battery** to keep awake. ADR 0040 stays as it is: keep awake continues to check for a face on battery.
- **Confidence:** the macOS failure was observed live. The Windows failure is inferred from the same two conditions in its driver and was not reproduced.
- **Baseline on 2026-12-26, before any change:** `camera_lifecycle_contract` passes 51 tests and `keep_awake_presence` passes 10, so the current suite does not detect this bug.
- **Dependencies:** none added.

## Implementation Record

Implemented on 2026-12-26.

- Steps 1 to 7 are done as planned. The new tests failed before the fix in the core, the Swift bridge and the Windows driver.
- **Changed after code review** ([report](codereview.md)): only a camera that has just opened gets the dark settle. As first implemented, a dark frame while the display was dimmed under keep awake would also have waited 5 s. The rule lives in the core, so both shells share it. The review also added `ARCHITECTURE.md` and `docs/user-guide.md`, which this plan had said did not need changes.
- **Step 8, run:** format, clippy, 755 Rust tests, all 31 scripts in `tools/tests`, and `scripts/build-macos.sh`. The Windows driver and its 58 tests were compiled on macOS, outside the repository, against the real core, and pass.
- **Step 8, live check (2026-12-26, affected Mac, built-in camera, keep awake on and Keep camera on off):**
  - Old build, just before the swap: a cold face check reported `insufficient_light`, two light checks reopened the camera, and the app held no power assertion.
  - New build, 77 s from launch: one `start_running`, a 5 s settle on the first check, `present` on both checks 60 s apart, and the system and display power assertions held throughout.
- **Step 8, not run:** live check items 4 (turn keep awake off) and 5 (lock and unlock the session), and `scripts/build-windows.ps1` on Windows.

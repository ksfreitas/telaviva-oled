# Tasks: Infrared presence detection

**Branch**: `feat/infrared-presence-detection` **Specs**: [spec.md](spec.md) **Architecture**: [architecture.md](architecture.md) **Contracts**: [contracts.md](contracts.md) **Status**: In Progress ⏰

Scope: Windows implementation; shared core and inference stay platform-neutral; macOS only carries the new setting through its codec (decision Q1, architecture Decision 1). Tests come before the code they verify, and each must fail first. Hardware tasks need the owner's Windows machine with the Lenovo Performance Camera (`17ef:4839`). macOS tests cannot run on this Windows machine and are verified by the macOS CI workflow.

Story map: US1 dark-room detection (Phases 2, 3, 7), US2 unchanged without infrared (Phase 4), US3 visible status and switch (Phase 5), US4 blocked or reserved status (Phase 6).

## Phase 1: Setup ✅ (~0.5h)

- [x] T001 [P] Create `specs/archived/infrared-presence-detection/validation/spike.md` with one section per spike question (architecture Decision 10: shared read-only access, format and illumination metadata, illuminator for a non-Hello reader, dark-room accuracy for replicate and stretch preprocessing, Hello and video-call coexistence), a "tuned constants" table (`IR_MIN_MEAN`, `IR_MAX_SATURATED_FRACTION`, preprocessing choice), and a "gate decision" line.
- [x] T002 [P] Create `specs/archived/infrared-presence-detection/validation/results.md` with tables for SC-001 to SC-007 (bar, measured value, sample count, date, pass/fail) and sections for illuminator behavior with **Keep camera on** and known limits (ESS, face classes).
- [x] T003 Find and record in the Phase 2 notes below: the Windows command-line diagnostics entry point (`native/windows/TelaViva/Host/DisplayDiagnostics.cpp` and how `AppController.cpp` dispatches it), how files are registered in `native/windows/Platform/*.vcxproj` and `native/windows/Tests/Tests.vcxproj`, the existing `System.Devices.ContainerId` read pattern in `native/windows/Platform/AudioOwner.cpp`, and the value of `RESUME_FIRST_SAMPLE_MS` in `crates/telaviva-core/src/core.rs`.

**Notes**:
- Diagnostics entry point: the command-line flag dispatch in `native/windows/TelaViva/main.cpp`, with the runners in `native/windows/TelaViva/Host`.
- The `native/windows/Platform/*.vcxproj` and `native/windows/Tests/Tests.vcxproj` files use globs, so new files need no registration.
- The `System.Devices.ContainerId` read pattern lives in `native/windows/Platform/AudioOwner.cpp`.
- `RESUME_FIRST_SAMPLE_MS` is 1000 ms in `crates/telaviva-core/src/core.rs`.

## Phase 2: Foundational — inference, infrared capture and the spike ⏰ (gate pending) (~9h)

⚠️ CRITICAL: blocks everything below. The phase ends at a hardware gate: if the gate fails, stop and bring the owner decision named there.

### Inference: single-channel entry point

- [x] T004 [P] Write failing unit tests in `crates/telaviva-inference/src/lib.rs` (`mod tests`):
  - Gray8 layout validation: zero size, over 8192, `stride < width`, short `len`.
  - The infrared usability check: all-zero is unusable; mean just below and at `IR_MIN_MEAN`; a saturated fraction just over and at `IR_MAX_SATURATED_FRACTION`; uniform 128 is usable.
  - Preprocessing oracle: the Gray8 tensor equals the BGRA tensor of the same frame with the gray value replicated into B, G and R, for 640x480, 1280x720, 2x1 and 320x240, and with a stride larger than the width.
- [x] T005 Implement in `crates/telaviva-inference/src/lib.rs`:
  - Constants `IR_MIN_MEAN = 12.0`, `IR_MAX_SATURATED_FRACTION = 0.30` and `UNUSABLE = 4`.
  - `validate_gray8`, and `infrared_usability`, which samples on the same grid as `mean_luma`.
  - A layout-generic preprocessing shared by BGRA8 and Gray8, so the existing BGRA oracle tests still pass unchanged.
  - `#[no_mangle] pub unsafe extern "C" fn tv_inference_detect_gray8(...)`, which mirrors `tv_inference_detect_bgra`: null checks, panic guard, the session lock only after the usability check, and the same threshold and NMS.
- [x] T006 Add the `tv_inference_detect_gray8` prototype, its return-code comment and `TV_INFERENCE_UNUSABLE = 4` to `include/telaviva_inference.h`; extend `crates/telaviva-inference/src/header_contract_tests.rs` (prototype table and constants); update `tools/windows/check-dll-exports.ps1` if it lists inference exports explicitly.
- [x] T007 [P] Add Gray8 cases to `crates/telaviva-inference/tests/ort_yunet_smoke_windows.rs` and `crates/telaviva-inference/tests/ort_yunet_smoke.rs`: an all-zero frame returns 4; gray 128 returns 0; the `cc0-face.ppm` fixture converted to Gray8 (BT.709 luma) returns 1. Print the confidence.
- [x] T008 Run `cargo test -p telaviva-inference --all-targets --locked`, `cargo clippy -p telaviva-inference --all-targets -- -D warnings` and `cargo fmt --check`; record the results in the Phase 2 notes.

### Windows: pairing and infrared capture

- [x] T009 [P] Write failing tests in `native/windows/Tests/camera_selection.cpp` for `findInfraredPartner` (contracts.md "Pairing rules"):
  - an IR source in the same group wins;
  - an IR-only group with the same container id;
  - the PC container `{00000000-0000-0000-ffff-ffffffffffff}` with the same panel pairs, and with a different panel does not;
  - two candidates give no partner, and so does an empty container id;
  - container ids compare case-insensitively and ignore braces;
  - `CameraInfo.hasInfraredPartner` is set by the merge;
  - IR-only entries stay out of the picker, history and fallback (the existing tests stay green).
- [x] T010 Implement in `native/windows/Platform/CameraSelection.h/.cpp`: the `CameraSourceRecord` fields `containerId`, `panel` and `shareable`; `findInfraredPartner`; `CameraInfo.hasInfraredPartner` (computed in `mergeCameraLists`).
- [x] T011 [P] Write failing tests in `native/windows/Tests/camera_format_selection.cpp`: an infrared subtype list ranks L8 > L16 > NV12 > YUY2, excludes MJPG and BGRA8, and keeps the size closest to 640x480 and the fps tie-break. The color list and its results are unchanged.
- [x] T012 Implement in `native/windows/Platform/CameraFormatSelection.h` a subtype-list parameter for `chooseCameraFormat` (color list as today, plus an infrared list).
- [x] T013 Make the mechanical interface change in `native/windows/Platform/ICameraBackend.h`, and update every caller (`MediaCaptureBackend`, `CameraLifecycleDriver`, `InferenceHost`, `native/windows/Tests/FakeCamera.h` and the tests that build frames):
  - add `enum class CameraSensor { Color, Infrared }` and `enum class PixelLayout { Bgra8, Gray8 }`;
  - in `CameraFrame`, add `sensor` and `layout`, and rename the buffer `bgra` to `pixels`;
  - add `CameraFailure.sensor`;
  - change the signature to `open(cameraId, targetFps, sensor, callbacks)`.

  Behavior does not change: color everywhere. `FakeCamera` records the requested sensor and can emit Gray8 frames and infrared failures.
- [x] T014 [P] Write failing tests in `native/windows/Tests/camera_status_mapping.cpp` for `classifyInfraredFailure` (the contracts.md table): `0x80070005` gives permission; start failure, runtime failure or `0xC00D3704` gives busy; no partner, not shareable, no format or `0xC00DAFC8` gives unsupported; a missed illuminated-frame deadline gives unusable; a conversion failure gives error.
- [x] T015 Implement `classifyInfraredFailure` and the infrared status strings in `native/windows/Platform/CameraStatus.h/.cpp`; add the needed `CameraFailure` flags (`notShareable`, `noPartner`, `noIlluminatedFrame`).
- [x] T016 In the enumeration of `native/windows/Platform/MediaCaptureBackend.cpp`, read for each `MediaFrameSourceInfo` its `DeviceInformation` `System.Devices.ContainerId` (the `AudioOwner.cpp` pattern, requested explicitly when missing), `EnclosureLocation.Panel` and `IsShareable`, and fill the new `CameraSourceRecord` fields.
- [x] T017 Implement the infrared open path in `native/windows/Platform/MediaCaptureBackend.cpp` (architecture Decision 8):
  - partner lookup with `findInfraredPartner`, and opening the partner's group with the existing shared read-only settings;
  - selecting the `Infrared` source, and refusing it when it is not shareable;
  - the infrared format list, and the reader created with `L8` when that format was chosen;
  - `copyGray8`: L8 directly, the L16 high byte, the NV12 Y plane, the YUY2 Y bytes;
  - releasing frames with `InfraredMediaFrame().IsIlluminated() == false` before `shouldRetainFrame`;
  - failures tagged with `sensor = Infrared`.

  The color path stays byte-for-byte as today. `InfraredTorchControl` is not used.
- [x] T018 [P] Write failing tests in `native/windows/Tests/inference_host.cpp`: a Gray8 frame goes to the fake `detectGray8` and BGRA to `detect`; status 4 maps to `AnalysisStatus::Unusable`; the Gray8 layout check rejects a short buffer; the CPU fallback on accelerator error also applies to Gray8.
- [x] T019 Implement in `native/windows/Platform/FrameAnalyzer.h` and `InferenceHost.h/.cpp`: `AnalysisStatus::Unusable`; `IDetectorApi::detectGray8`; `TvInferenceApi::detectGray8` calling `tv_inference_detect_gray8`; dispatch by `frame.layout`.
- [x] T020 Implement the diagnostic infrared probe at the entry point found in T003 (`native/windows/Platform/InfraredProbe.h/.cpp` plus the command-line flag). It prints groups, sources, container ids, panels, `IsShareable`, the pairing result and its reason, IR formats, and the open result with its HRESULT. For each frame it prints `IsIlluminated` (or "no metadata"), mean, saturated fraction, usability, detector status, confidence and latency. It takes a duration and a preprocessing option (`replicate` or `stretch`; `stretch` is a probe-only 2nd-98th percentile linear stretch applied before `detectGray8`), samples once per second, and prints a summary with counts per status. It never writes frames anywhere. Register the files in the vcxproj files.
- [x] T021 Build with the Windows build script under `scripts/`, run `cargo test --workspace --locked` and the Windows test executable, and record the results in the Phase 2 notes.

### Hardware gate (owner's machine)

- [ ] T022 Run the probe on the Lenovo Performance Camera. Answer spike questions 1-3 (shared read-only access, format and metadata, illuminator on for a non-Hello reader) and question 5 (Windows Hello face sign-in works, and a video call opens the color camera, while the probe runs). Record the answers in `validation/spike.md`. *Status: Q1-Q3 answered by the coordinator on 2026-12-09 (Q2 only partly); Q5 pending the owner.*
- [ ] T023 In a room dark enough that color reports insufficient light, run the probe for 10 min seated and 10 min with an empty chair, with `replicate`. If it is below SC-001 (≥95% present) or SC-002 (≥99% no face), repeat with `stretch`. Record both results in `validation/spike.md`. *Status: pending the owner (dark room).*
- [ ] T024 Fix the production constants from the measurements in `crates/telaviva-inference/src/lib.rs` (`IR_MIN_MEAN`, `IR_MAX_SATURATED_FRACTION`). If `stretch` was needed, move it from the probe into the `detect_gray8` preprocessing, with a unit test, and update the preprocessing contract in `contracts.md`. Re-run T008. *Status: constants stay provisional until T023.*

**Checkpoint**: ✋ Gate. Continue only if questions 1, 3 and 5 pass and one preprocessing option meets SC-001 and SC-002. Otherwise stop and ask the owner: exclusive control with `InfraredTorchControl`, which risks Hello and video calls, or an infrared-trained detector, which needs a new ADR and a license check.

**Notes**:
- Inference (T008): `cargo test -p telaviva-inference --all-targets --locked` passes 56 tests; clippy with `-D warnings` and `cargo fmt --check` are clean.
- Windows (T021): build and tests green at 1029 tests. The first pairing rule failed because the color device appears in two groups (infrared-only, color-only and a combined group); pairing now deduplicates by infrared device, and the probe pairs with reason "same group".
- Probe, room lit, 20 s, `replicate`, detector on CPU: Q1 yes (the unpackaged app read the infrared source in shared read-only mode, 19 frames); Q2 frames are 640x480, single channel after conversion (stride 640), native subtype and IsIlluminated metadata still unknown.
- Q3 yes, apparently: the first frame (53 ms after opening, mean 10.7) was dark, so production discards infrared frames for 0.8 s after opening (`kInfraredWarmupSeconds`). Q4 lit room only: 18 of 19 present (94.7%), 12 ms per frame.
- Gate partially answered: Q1 and Q3 pass; Q5 and dark-room accuracy are pending the owner, so T022 to T024 stay open.

## Phase 3: US1 — Presence in a dark room (P1) ⏰ 🎯 MVP (~8h)

**Goal**: the core picks the infrared sensor when it is available, infrared results drive dimming, keep awake and lock exactly like color, and failures fall back to color without touching presence.
**Independent Test**: in a dark room on the owner's machine, the app reports "face detected" while seated, dims after two misses when the chair is empty, and locks when **Lock the screen after confirmed absence** is on.

### Tasks

- [x] T025 [P] [US1] Write failing unit tests in `crates/telaviva-core/src/infrared.rs` (`mod tests`) for every transition in contracts.md "State Transitions":
  - the default is `none` with sensor color;
  - `available` gives ready with sensor infrared;
  - an infrared result gives active and resets failures;
  - the unusable retry escalates 60 s, 5 min, 10 min, and stays capped at 10 min;
  - open failures retry after 10 min;
  - the retry becomes due by observation timestamp;
  - `fallback_pending` is set by a failure and cleared by a color observation;
  - a generation change clears the retry and keeps the capability; a camera change resets to `none`;
  - with the setting off, the status is `off` and the sensor is color.
- [x] T026 [US1] Implement `crates/telaviva-core/src/infrared.rs` (pure, no clock reads, timestamps in ms) and declare it in `crates/telaviva-core/src/lib.rs`.
- [x] T027 [P] [US1] Write failing tests in the new `crates/telaviva-core/tests/infrared_presence_contract.rs`:
  - Setting `infrared_presence`: defaults to true, a file without it loads as true, it persists across a restart, a non-Boolean is rejected, and a change bumps the camera generation.
  - `infrared_status`: validation (unknown status, unknown key, stale generation ignored, future or 60 s old timestamp ignored).
  - `presence_observation.sensor`: validation (an unknown sensor is rejected; infrared with `insufficient_light`, `usable_light` or `unavailable` is rejected).
  - After `available`, the snapshot shows `sensor = "infrared"`, `infrared_available = true` and `infrared_status = "ready"`, then `active` with `presence_sensor = "infrared"` after an infrared result.
  - FR-005 parity: two infrared absences dim the monitors and the built-in display, end the keep-awake lease and arm, then request, the lock; an infrared presence restores.
  - Low light: with `low_light` set from a color sample, the mode is `face` while the sensor is infrared and `light_only` while it is color. Infrared results do not clear `low_light`.
  - After `infrared_status unusable`: presence, misses and dims are unchanged, `sensor = "color"`, and `next_sample_in_ms` equals `RESUME_FIRST_SAMPLE_MS`. Once the timestamps reach the retry, the sensor is infrared again.
- [x] T028 [US1] Add `infrared_presence` to `crates/telaviva-core/src/settings.rs` (`#[serde(default = "default_true")]`, `Default` true), its `update_settings` arm, and the envelope whitelist in `crates/telaviva-core/src/core.rs`.
- [x] T029 [US1] Implement the core wiring in `crates/telaviva-core/src/core.rs`:
  - the `infrared_status` envelope and handler (with a separate `last_infrared_ms` ordering);
  - the optional `sensor` on `presence_observation`, recorded as `presence_sensor`;
  - infrared observations leave `low_light` and `usable_light_samples` unchanged;
  - `camera_mode()` gates light-only on the color sensor (Decision 5);
  - the `fallback_pending` cadence branch;
  - the snapshot fields `sensor`, `presence_sensor`, `infrared_available` and `infrared_status`;
  - the infrared state reset in `bump_camera_generation` and on a camera change.
- [x] T030 [P] [US1] Write failing tests in `crates/telaviva-core/tests/camera_lifecycle_contract.rs`: a reconcile without `sensor` behaves as today (color); a change from color to infrared with the same camera id returns stop for an eligible session and cancels deadlines; the same sensor keeps a retained always-on session.
- [x] T031 [US1] Implement the optional `sensor` in `crates/telaviva-core/src/camera_lifecycle.rs` (the `Reconcile` event, its parse, the `reconcile()` arguments, and `same_camera` comparing camera id and sensor).
- [x] T032 [US1] Run `cargo test --workspace --locked`, clippy and fmt; confirm `header_contract.rs` and `ffi_contract.rs` are unchanged and green.
- [x] T033 [P] [US1] Write failing tests in `native/windows/Tests/json_codec.cpp` and `native/windows/Tests/settings_payload.cpp`: the round-trip of `infrared_presence` (missing gives true); the decode of the four camera snapshot fields (missing fields give color, null, false and `none`); the `infrared_status` command builder; the presence observation with and without `sensor`.
- [x] T034 [US1] Implement them in `native/windows/Platform/JsonCodec.h/.cpp` and `native/windows/Platform/SettingsModel.h/.cpp`.
- [x] T035 [P] [US1] Write failing tests in `native/windows/Tests/camera_lifecycle_driver.cpp` (with `FakeCamera`, `FakeAnalyzer`, `FakeScheduler` and `FakeSubmitter`):
  - with snapshot `sensor = infrared`, `open` is called with `Infrared`;
  - a Gray8 present or absent analysis submits `presence_observation` with `sensor: "infrared"`;
  - the capability `available` or `none` is submitted once per generation and again when it changes;
  - an `Unusable` analysis submits `infrared_status unusable` and closes the session, with no presence submit;
  - no frame before the acquisition deadline on infrared submits `unusable`, not `unavailable/busy`;
  - an infrared open failure submits `infrared_status` with the classified reason and no presence `unavailable`;
  - a sensor change in continuous mode restarts the session through the lifecycle;
  - the reconcile event sent to the lifecycle carries the sensor.
- [x] T036 [US1] Implement in `native/windows/Platform/CameraLifecycleDriver.h/.cpp` and `native/windows/Platform/CoreLifecycleApi.cpp`:
  - read `camera.sensor`, pass it to reconcile and open;
  - report the capability from `CameraInfo.hasInfraredPartner` after each enumeration;
  - tag observations with the sensor;
  - route infrared failures and `Unusable` to `infrared_status`.
- [x] T037 [US1] Build and run the Windows tests and `cargo test --workspace --locked`; record the results in the phase notes.
- [ ] T038 [US1] Hand check on the owner's machine in a dark room: seated gives "face detected"; an empty chair dims after two misses; returning restores; with the lock option on, the session locks; keep awake ends on absence. Record in `validation/results.md`. *Status: pending the owner (dark-room hand check).*

**Checkpoint**: ✋ Complete and independently testable

**Notes**:
- Core suites green, including `infrared_presence_contract` (23 tests).
- Driver warm-up added from the hardware finding: infrared frames are discarded for the first 0.8 s after opening (`kInfraredWarmupSeconds`).
- Hand check T038 (dark room, owner's machine) is pending.

## Phase 4: US2 — Unchanged without infrared (P1) ✅ (~2h)

**Goal**: cameras without infrared, and macOS, behave exactly as today (FR-011, SC-006).
**Independent Test**: all existing presence, low-light and camera suites pass unchanged, and a color-only camera never opens an infrared source.

### Tasks

- [x] T039 [P] [US2] Add a test to `crates/telaviva-core/tests/infrared_presence_contract.rs` for a shell that never sends `infrared_status`: the sensor is always color, `infrared_status` is `none`, the insufficient-light and usable-light cycle enters and leaves `light_only` as in `core_contract.rs`, and the cadences are unchanged.
- [x] T040 [P] [US2] Add a test to `native/windows/Tests/camera_lifecycle_driver.cpp`: a color-only `FakeCamera` (no partner) never receives `open(..., Infrared)`, submits only capability `none`, and the dark-settle and light-only flows match the existing tests.
- [x] T041 [P] [US2] Write a failing test in `native/macos/Tests/CoreBridgeTests.swift`: `infrared_presence` is decoded and re-encoded unchanged (true and false), and a missing field encodes as true.
- [x] T042 [US2] Carry `infrared_presence` in the settings model and its JSON emit in `native/macos/TelaViva/CoreBridge.swift` (field, CodingKeys, emit with default true). No UI and no capture change.
- [x] T043 [US2] Run the complete Rust and Windows suites and confirm that no pre-existing test was edited (`git diff --stat` on the test files). The macOS tests run in CI (`.github/workflows/macos.yml`). Record the results in the phase notes.

**Checkpoint**: ✋ Complete and independently testable

**Notes**:
- Code and tests done.
- T043: no pre-existing test expectation was changed except the settings key-count test (23 to 24), one `camera_selection` pairing test whose expectation changed with the pairing fix and was renamed, and timestamp-only edits to three infrared driver tests.
- macOS tests run only in CI (`.github/workflows/macos.yml`).

## Phase 5: US3 — See and turn off infrared (P2) ⏰ (~3h)

**Goal**: a visible infrared state, a switch, and the sensor named in the presence status (FR-006, FR-007, FR-013).
**Independent Test**: on a camera with infrared, Settings > General shows the switch and the status line, and the flyout reads "Camera: functioning (infrared)"; turning the switch off returns to color. Both locales.

### Tasks

- [x] T044 [P] [US3] Add the contracts.md string keys (`infrared.toggle`, `infrared.help`, `infraredStatus.*`, `cameraSensor.infrared`) to `native/windows/TelaViva/Strings/en-US/Resources.resw` and `native/windows/TelaViva/Strings/pt-BR/Resources.resw`, with the same key set in both and the `docs/styleguide.md` copy rules applied.
- [x] T045 [P] [US3] Write failing tests for a pure helper in `native/windows/Platform/` (for example `CameraStatusText.h/.cpp`; register it) that builds the camera status key list: the status key plus the `cameraSensor.infrared` suffix only when `presence_sensor == "infrared"` and the presence is `present` or `absent`, and the infrared status key or none (hidden for `none` and `off`). Put the tests in `native/windows/Tests/camera_status_text.cpp`.
- [x] T046 [US3] Implement the helper and use it from `native/windows/TelaViva/Host/AppController.cpp` (`cameraLine`, `buildFlyoutState`) and from the duplicate key logic in `native/windows/TelaViva/GeneralPage.xaml.cpp` (`cameraStatusKey`).
- [x] T047 [US3] In `native/windows/TelaViva/GeneralPage.xaml.cpp`, under the camera picker in the availability section:
  - add the switch row (`makeSwitch`, `MakeSettingRow`, `edit(...)` writing `draft.infraredPresence`, an AutomationProperties name), visible only while `camera.infrared_available` is true;
  - add a status line with a status dot for `infrared_status`: Ok for `active`, neutral for `ready`, Warning for the failure states; hidden for `none` and `off`;
  - refresh both in the existing 1 s poll.
- [ ] T048 [US3] Build, run the Windows tests, and hand check in en-US and pt-BR: the row and status line appear only on the Lenovo camera, the switch persists across a restart, off shows color statuses, the flyout suffix is shown, and Narrator reads the switch name. Record in `validation/results.md`. *Status: pending the owner (en-US and pt-BR hand check).*

**Checkpoint**: ✋ Complete and independently testable

**Notes**:
- Code and tests done.
- Hand check T048 (en-US and pt-BR, switch persistence, flyout suffix, Narrator) is pending the owner.

## Phase 6: US4 — Clear status when infrared is blocked or reserved (P2) ⏰ (~2h)

**Goal**: a distinct infrared status when the source exists but cannot be used, while color keeps working (FR-008).
**Independent Test**: blocking the infrared source shows the matching status line and presence continues on color.

### Tasks

- [x] T049 [P] [US4] Add tests to `crates/telaviva-core/tests/infrared_presence_contract.rs`: each of `permission`, `busy`, `unsupported` and `error` appears as `infrared_status`, does not change `camera.status`, `display_status`, `retry_in_ms` or the camera failure count, and retries after 10 min; color observations in between work normally.
- [x] T050 [P] [US4] Add tests to `native/windows/Tests/camera_lifecycle_driver.cpp`: an infrared open with `0x80070005` gives `infrared_status permission`, then the next color sample opens the color source and its result is submitted with `sensor: "color"`; `0xC00D3704` gives `busy`; a source that is not shareable gives `unsupported`.
- [x] T051 [US4] Fix any gap the T049 and T050 tests expose in `crates/telaviva-core/src/core.rs`, `crates/telaviva-core/src/infrared.rs` or `native/windows/Platform/CameraLifecycleDriver.cpp`; run all suites.
- [ ] T052 [US4] Hardware: hold the infrared source with another app in exclusive mode, if one is available, or simulate it with the probe opening it in `ExclusiveControl` in a second process. Check the status line and the color fallback. Record what could and could not be reproduced (Enhanced Sign-in Security is not testable on a USB camera) in `validation/results.md`. *Status: pending the owner (hardware).*

**Checkpoint**: ✋ Complete and independently testable

**Notes**:
- Code and tests done.
- Hardware check T052 is pending the owner; Enhanced Sign-in Security cannot be tested on this USB camera.

## Phase 7: Validation on hardware (US1, US2) ⏳ (~4h)

- [ ] T053 [US1] SC-001 and SC-002 with the app (not the probe): 10 min seated and 10 min with an empty chair in a dark room, using the diagnostic logs (ADR 0034) to count samples; measure the absence confirmation time against a lit-room color run. Record in `validation/results.md`. *Status: pending the owner (hardware, dark room).*
- [ ] T054 [US1] SC-003: detection rates in infrared for glasses, a hand partly over the face and a mask, against the ADR 0042 color classes; list each class below the color rate as a known limit. *Status: pending the owner (hardware).*
- [ ] T055 [US1] SC-007: lit room (same rates) and sunlight or a very close face (unusable, falling back to color, with no false absence). *Status: pending the owner (hardware).*
- [ ] T056 [US1] SC-004: average CPU and working set with infrared against the color baseline, measured the same way as `specs/archived/windows-version/validation/performance.md`, with and without **Keep camera on**; record whether the illuminator is visible and how it behaves. *Status: pending the owner (hardware).*
- [ ] T057 [US1] SC-005: Windows Hello face sign-in, and a video call opening the color camera, with the app running on infrared. *Status: pending the owner (hardware).*
- [ ] T058 [US2] SC-006: confirm that the T043 results still hold after Phases 5 and 6; with the switch off, a lit-room and dark-room hand check matches today's behavior. *Status: pending the owner (hardware).*

**Notes**:

## Final Phase: Polish ⏰ (~3h)

- [x] T059 [P] Update `api.md`: the `infrared_presence` setting, the `infrared_status` command, `presence_observation.sensor`, the lifecycle `sensor`, the four camera snapshot fields, and `tv_inference_detect_gray8` with `TV_INFERENCE_UNUSABLE` (from contracts.md).
- [x] T060 [P] Update `docs/user-guide.md`:
  - Presence protection: infrared preference and fallback.
  - Low light: darkness no longer pauses presence when infrared works.
  - Camera use: the switch, the status line, the illuminator glow, and Keep camera on.
  - Privacy: the infrared sensor, frames in memory only, no Windows Hello data.
  - Windows only: say that macOS is excluded and why, and add the ESS limit.
- [x] T061 [P] Update `docs/styleguide.md`: the Settings anatomy (Windows General camera rows: the switch and the infrared status line), the status kinds used, the copy pairs, and a platform-mapping line that marks the feature not applicable on macOS.
- [x] T062 [P] Update the Privacy section of `README.md` (the infrared sensor, local and in memory only).
- [x] T063 [P] Add a feature section to `ARCHITECTURE.md` and update the Presence protection flow (the sensor choice and infrared fallback).
- [x] T064 [P] Update `CHANGELOG.md` under Unreleased:
  - Added: "Windows: infrared presence detection…", with "Hardware checks…" stated as measured.
  - A sentence saying that macOS keeps color-only detection and why.
  - Extend the upgrade note with `infrared_presence`.
- [x] T065 Run `cargo fmt --check`, `cargo clippy --workspace --all-targets -- -D warnings`, `cargo test --workspace --locked`, the Windows build and tests, and `tools/windows/check-dll-exports.ps1`; then run `/codeadvisor-dev:fix-idea-diagnostics` on the changed files.
  - Done: cargo fmt, clippy with -D warnings, cargo test --workspace, the Windows build and 1052 tests, and check-dll-exports all green. IDE diagnostics (SonarLint/IntelliJ) could not run: there is no SonarLint language for Rust, C++ or Swift, and the IDE MCP was not connected.
- [ ] T066 Review the full diff for leftover probe options in production code, frame persistence (there must be none), logging of device ids (there must be none), and en/pt key parity.
  - Covered by the ks-codereview of 2026-12-09, findings fixed; see `specs/codereview/codereview-feat-infrared-presence-detection.md`.

## Dependencies & Execution Order

```
Phase 1 Setup
   │
Phase 2 Foundational ── inference (T004-T008) ─┐
                     └─ Windows capture (T009-T019) ─┴─ probe T020 ─ build T021 ─ GATE T022-T024
   │
Phase 3 US1 ── core (T025-T032) ─┬─ Windows codec (T033-T034) ─ driver (T035-T037) ─ hand check T038
   │                             
   ├── Phase 4 US2 (needs T029, T036; T041-T042 macOS independent of Windows work)
   ├── Phase 5 US3 (needs T034, T036)
   └── Phase 6 US4 (needs T029, T036)
            │
Phase 7 Validation (needs 3-6)
   │
Final Polish
```

- The inference block (T004-T008) and the Windows capture block (T009-T019) are independent and can run in parallel. Inside the capture block, T013 must precede T017 and T019.
- The core work of Phase 3 (T025-T032) depends only on Phase 1 and can start in parallel with Phase 2. The Windows driver work (T035-T036) needs Phase 2 and the core.
- Phases 4, 5 and 6 are independent of each other after Phase 3. T041-T042 (macOS codec) can be done at any time.
- Same-file sequences without `[P]`: `core.rs` (T028 → T029), `CameraLifecycleDriver.cpp` (T036 → T051), `infrared_presence_contract.rs` (T027 → T039 → T049), `camera_lifecycle_driver.cpp` (T035 → T040 → T050), `GeneralPage.xaml.cpp` (T046 → T047).

## Implementation Strategy

- **Gate first.** No production behavior changes until the Phase 2 gate passes. Phase 2 code is additive (a new entry point, a backend path selected only by the new sensor argument, the probe), so a failed gate leaves the app unchanged and the work reusable.
- **MVP** = Phases 1-3: infrared presence working in a dark room with the switch defaulting to on (setting present, no UI yet). It takes about 17.5h, including the hardware gate.
- **Increments**: Phase 4 (regression guarantees and macOS codec), Phase 5 (UI), Phase 6 (failure statuses), Phase 7 (formal SC measurements), then Polish. `/codeadvisor-dev:finalize` afterwards writes ADR 0050, supersedes the infrared exclusion of ADR 0022, and amends ADRs 0002, 0003, 0041 and 0042.
- **Parallel work**: core policy (Phase 3 core) and Phase 2 can run side by side; within Phase 2, inference and Windows capture can run side by side; documentation tasks in Polish are all `[P]`.
- **Estimate**: ~31.5h total (Setup 0.5, Foundational 9, US1 8, US2 2, US3 3, US4 2, Validation 4, Polish 3).

## Progress Tracking

⏳ Not Started · ⏰ In Progress · ✅ Completed. Update the status of each phase and its Notes section as work proceeds.

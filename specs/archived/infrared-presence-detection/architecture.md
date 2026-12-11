# Architecture: Infrared presence detection

**Feature**: Infrared presence detection · **Date**: 2026-12-09 · **Branch**: `feat/infrared-presence-detection` · **Specs**: [spec.md](spec.md) · **Contracts**: [contracts.md](contracts.md)

## Summary

When the presence camera has a paired near-infrared source, the Windows shell reads presence from that source: it opens it in shared read-only mode, keeps only illuminated frames, and runs the same RetinaFace session on single-channel frames through a new inference entry point. A small, clock-free policy in the shared core decides which sensor the next sample uses. Infrared is preferred whenever it is known to work. Color is the fallback, with a bounded, escalating retry of infrared. Infrared results are ordinary presence observations, so dimming, keep awake and lock behave exactly as with color. macOS keeps color-only detection: AVFoundation does not expose the infrared function, and reaching it needs root, an Apple-granted entitlement or a system extension (FR-012).

## Technical Context

**Language/Stack**: Rust core and inference crates behind hand-written C headers. WinUI 3 / C++/WinRT shell with the UI-free `Platform/` library. SwiftUI/AppKit shell (codec only).
**Key Dependencies**: Existing only: `Windows.Media.Capture.Frames` (`MediaFrameSourceKind::Infrared`, `VideoMediaFrame::InfraredMediaFrame`, `MediaFrameSourceInfo::IsShareable`), `Windows.Devices.Enumeration` (`System.Devices.ContainerId`), ONNX Runtime 1.20.1/1.23.0 with the pinned RetinaFace MobileNet0.25 model. No new package, model or asset.
**Storage**: Settings schema 1, one additive Boolean `infrared_presence`, default `true`.
**Testing**: Rust contract tests (`core_contract.rs` family, `camera_lifecycle_contract.rs`, `header_contract.rs`, inference unit tests). Windows `Tests/` with `FakeCamera`, `FakeScheduler` and fake detector. macOS `CoreBridgeTests.swift` for settings round-trip. Windows hardware validation through a diagnostic infrared probe.
**Platform**: Windows 11 x64 (implementation). Apple Silicon macOS (settings round-trip only).

## Technical Decisions

### Decision 1: macOS feasibility check, result: out of this feature

**What**: macOS keeps today's color-only path. The macOS shell only carries the new settings field through its codec and ignores the new snapshot fields.
**Why**: Evidence gathered during design:
- On the owner's Mac, AVFoundation lists only "Lenovo Performance RGB Camera", although the device exposes the IR camera as USB interface 2 (`ioreg`, `system_profiler SPCameraDataType`, 2026-12-09).
- Apple's UVC driver (`UVCAssistant` DEXT) holds the video interfaces. Reading the IR interface directly with libusb/libuvc means claiming it, which needs root or the `com.apple.vm.device-access` entitlement (Apple grants it on request), and detaching the system driver needs admin rights and does not work for every device ([libusb PR #911](https://github.com/libusb/libusb/pull/911), [libusb #1150](https://github.com/libusb/libusb/issues/1150), [Apple entitlement](https://developer.apple.com/documentation/bundleresources/entitlements/com.apple.vm.device-access)).
- The other routes are a DriverKit USB driver (vendor-scoped entitlement granted by Apple) or a CoreMediaIO camera extension (a system extension that an administrator approves).

All three fall under the FR-012 exclusion. No Mac built-in camera has an infrared sensor.
**Alternatives Considered**: libuvc with a privileged helper (rejected: root helper, fragile detach). DriverKit or CMIO extension (rejected by FR-012, and by the open-source distribution model).
**Trade-offs**: This is a documented platform-scope exception (decision Q1). The CHANGELOG, user guide and the archived record state it.

### Decision 2: Pair the infrared source to the selected color camera inside the Windows backend

**What**: Selection, history and `selected_camera_id` keep using color device ids. A pure function `findInfraredPartner(groups, colorDeviceId)` in `CameraSelection.cpp` returns the infrared source to use, if any. `explainInfraredPartner` returns the same partner with a reason. The rules are the pairing rules of [contracts.md](contracts.md):
1. Every color source with the selected device id counts, in any group. A color id listed in several groups is not an ambiguity.
2. Same group: take the `Infrared` sources of every group that holds such a color source, one per device id, so a device listed in two groups counts once. Exactly one device pairs, in the lowest-index group that holds both the color source and that infrared source (Hello-style groups). Several devices give no partner.
3. Container, only when rule 2 found no infrared source in a color group: take the `Infrared` sources of infrared-only groups whose `System.Devices.ContainerId` equals the container id of a color source, one per device id. The computer's own container (`{00000000-0000-0000-ffff-ffffffffffff}`, which every built-in device shares) qualifies only when both sources are built-in and report the same non-empty enclosure panel. Exactly one device pairs, in its lowest-index group. Zero or several devices give no partner. A color source with an empty container id never matches.

An ambiguous pairing is never guessed.

Infrared-only groups stay hidden from the picker, the history and the default fallback, as today (FR-001).
**Why**: The owner's camera exposes RGB and IR as separate USB interfaces. Each interface has its own device id but the same container id, which is how Windows groups the functions of one physical device ([container IDs](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/container-ids)). `AudioOwner.cpp` already reads `System.Devices.ContainerId`, so that read pattern is reused.
**Alternatives Considered**: Parsing VID/PID/MI from the interface path (rejected as the main rule: undocumented format; kept for diagnostics output only). Asking the user to pick the IR sensor (rejected by Q2).
**Trade-offs**: Cameras that report no container id get no infrared, which is the FR-011 behavior.

### Decision 3: Sensor policy in the core, sensor mechanics in the shell

**What**: A new pure module, `crates/telaviva-core/src/infrared.rs`, holds the per-camera infrared state:
- **Capability**: `none` (the default) or `available`, as reported by the shell.
- **Last outcome**: `ready`, `active`, `unusable`, `permission`, `busy`, `unsupported` or `error`.
- **Retry time**: `retry_at_ms`, plus a consecutive-failure counter.
- **`fallback_pending`**: set until the next color observation arrives.

The core exports the choice for the next sample as `camera.sensor`: `infrared` when `settings.infrared_presence` is on, the capability is `available`, and the last accepted capture time is at or after `retry_at_ms`. Otherwise `color`. The shell opens whichever sensor `camera.sensor` names.

The retry delays are constants in `infrared.rs`:
- Unusable frames: 60 s, then 5 min, then 10 min (the cap) on consecutive failures.
- Open failures (`permission`, `busy`, `unsupported`, `error`): 10 min.
- An infrared success resets the counter.
- A settings save that changes settings, a camera change and a camera resume clear the retry time, the failure counter and the pending fallback, so toggling the setting or resuming retries infrared at once. Other camera-generation bumps (power, display state, brightness gate, lock) do not clear the retry.
- A camera change resets the capability to `none`. A settings save and a resume keep it.
- A failure report is ignored while the capability is `none`, so a late report after the partner was lost starts no retry.

Time comes from observation timestamps (`captured_at_ms`), never from a clock read inside the policy. The tests are deterministic, and the snapshot is a pure function of accepted input.
**Why**: Platform-neutral and testable in Rust (FR-012), consistent with ADR 0014 (camera lifecycle in the core). macOS never reports a capability, so its `camera.sensor` is always `color` and its behavior is byte-for-byte today's (FR-011, SC-006).
**Alternatives Considered**: Keeping the whole policy in the Windows driver (rejected: it duplicates core timing, hides it from the snapshot, and makes low-light gating inconsistent). Running both sensors each sample (rejected: twice the capture and inference cost, SC-004).
**Trade-offs**: One extra JSON command type and four snapshot fields. When infrared is first discovered after startup, the first sample of that camera may run on color before the snapshot names infrared.

### Decision 4: Infrared "unusable" is a non-result; the color fallback runs in the same cycle

**What**: When infrared cannot produce a usable frame, the driver submits `infrared_status` (`unusable` or an open-failure reason) and ends the sample. The core does not change presence: no miss, no clear of dims, no change to `last_presence`, keep awake or lock. It sets `fallback_pending`, switches `camera.sensor` to `color`, and schedules the next sample after `RESUME_FIRST_SAMPLE_MS`. That color sample produces the result. If the color frame is also too dark, today's `insufficient_light` rules apply (FR-004).
**Why**: FR-004 requires "unknown, never absence". Treating infrared failure as today's unknown (clearing dims) would raise and lower an OLED's brightness each time infrared flaps. The non-result keeps the state until the color sample decides.
**Alternatives Considered**: Reporting infrared failure as `insufficient_light` (rejected: it enters light-only mode and blocks the infrared retry) or as `unavailable` (rejected: it counts camera failures and triggers the camera retry backoff of ADR 0036).
**Trade-offs**: Each infrared failure costs one extra short-delayed color sample. The escalating retry bounds this to at most one per 10 min after three failures.

### Decision 5: Low light gates only the color sensor

**What**: `camera_mode()` returns `light_only` only when `low_light` is set and `camera.sensor` is `color`. Infrared results never set or clear `low_light` or `usable_light_samples`. Only color observations do. When the infrared retry time elapses during light-only checks (their timestamps keep advancing every 10 s), the mode returns to `face` with `sensor = infrared`, and the lifecycle restarts the session on the infrared source.
**Why**: Darkness alone must not suspend presence when infrared works (ADR 0002 and 0003 amendments). Darkness must still suspend color detection exactly as today.
**Trade-offs**: `low_light` can remain set from an old color sample while infrared is in use. It is ignored while the sensor is `infrared`, and re-evaluated by the next color sample.

### Decision 6: Sensor is part of the lifecycle session identity

**What**: The lifecycle `reconcile` event gains an optional `sensor` (default `color`). `same_camera` becomes "same camera id and same sensor", so a sensor change stops and restarts the session through the existing path: deadlines cancelled, warm-up frames discarded, the new session opened at the same retained or single-frame rate.
**Why**: This reuses the tested restart path instead of adding a second reopen mechanism in the driver.
**Trade-offs**: A sensor switch in continuous mode costs one session restart and warm-up. Switches are bounded by the retry policy.

### Decision 7: New inference entry point for single-channel frames

**What**: Add `tv_inference_detect_gray8(handle, bytes, len, width, height, stride, out_result)` and the status constant `TV_INFERENCE_UNUSABLE = 4`.
- The function validates a top-down 8-bit single-channel layout (`stride >= width`).
- It runs an infrared usability check on the same roughly 64x64 sampling grid as `mean_luma`. The frame is `UNUSABLE` when the mean is below `IR_MIN_MEAN` or the fraction of samples at or above 250 is over `IR_MAX_SATURATED_FRACTION`. Provisional values are 12 and 0.30, tuned in the Phase 0 spike and recorded in the validation report.
- A usable frame goes to the same model session and the same preprocessing, replicating the gray value into the B, G and R planes before the RetinaFace mean subtraction.
- The threshold (0.50) and NMS are unchanged (FR-003).
- The preprocessing becomes generic over the pixel layout (BGRA8 or Gray8), so both paths share one letterbox and resize implementation.

No inference ABI version constant is added. The change is additive and guarded by `header_contract_tests.rs` and `check-dll-exports.ps1`, as the core's additive changes are.
**Why**: Infrared needs its own usability rule (dark and saturated frames, not the color luma gate of 18). A single-channel path also avoids a 4x BGRA copy per frame (SC-004). Reusing the loaded session adds no model memory.
**Alternatives Considered**:
- Converting Gray8 to BGRA in the shell and calling `tv_inference_detect_bgra` (rejected: the wrong gate, an extra copy, and no "unusable" result).
- An infrared-trained detector (deferred: it needs an ADR and a license check, and is taken only if the spike fails the bar).
- Per-frame contrast stretching (kept as the spike's alternative. If replicate-only misses SC-001/SC-002 and a 2nd-98th percentile linear stretch meets them, the stretch is fixed in code. The choice is recorded in the validation report and the ADR).
**Trade-offs**: Accuracy on near-infrared input is unknown until the spike (main risk, see Risks).

### Decision 8: Infrared capture in shared read-only mode, illuminated frames only, no torch control

**What**: `MediaCaptureBackend` opens the partner's group with the same settings as color (`SharedReadOnly`, `Cpu`, `Video`):
- It selects the `Infrared` source and requires `IsShareable`. A non-shareable source is `unsupported`.
- It picks a format from `{L8, L16, NV12, YUY2}` closest to 640x480 (subtype rank in that order, then fps), through a subtype-list parameter added to `chooseCameraFormat`.
- It creates the reader with `L8` when the chosen format is L8, and otherwise in the source's own subtype.
- It copies frames as top-down Gray8: L8 is copied directly; L16 is shifted right by a value taken from the frame's largest sample (a left-aligned sensor keeps its high byte, a right-aligned 10 or 12 bit sensor is scaled to 8 bits, unverified on hardware); NV12 keeps the Y plane and YUY2 the luma byte. A conversion failure is a frame failure. The exact rules are in [contracts.md](contracts.md).
- A frame whose `InfraredMediaFrame` reports `IsIlluminated == false` is released before the 2 fps throttle, so the retained rate counts only illuminated frames. Frames without that metadata are used as they are.
- No illuminated frame within the existing 5 s acquisition deadline means `unusable`. Open errors map to `permission` (E_ACCESSDENIED), `busy` (start or stream failure, including `0xC00D3704`) and `unsupported` (no usable format, not shareable, or `0xC00DAFC8`). Anything else is `error`.
- Warm-up: an infrared frame less than 0.8 s (`kInfraredWarmupSeconds`) after the session opened is released by the backend before any copy, and the driver ignores it as well. Nothing is analysed or submitted for it.
- Unusable grace: an `UNUSABLE` analysis less than 3.0 s (`kInfraredUnusableGraceSeconds`) after the open is ignored. Nothing is submitted, the session stays open for the next frame, and the acquisition window still ends at open + 5 s, with `unusable` if no usable frame arrives. An `UNUSABLE` analysis at 3.0 s or later reports `unusable` at once and closes the session.
- A snapshot that changes the sensor while a session is opening or running stops it and starts a new sample at once. The change counts once, so a session that stays on color for lack of a partner is not restarted by later snapshots.
- A close requested while `open()` is in flight tears the session down.
- `InfraredTorchControl` is never touched: it needs control of the device, which shared read-only mode does not give.

**Why**: Shared read-only mode is what lets Windows Hello and video calls keep working (FR-009, SC-005, ADR 0022). Hello-capable IR media types are documented as MJPG, L8 or NV12, and Hello cameras alternate illuminated and ambient frames ([Hello camera bring-up guide](https://learn.microsoft.com/en-us/windows-hardware/drivers/stream/windows-hello-camera-driver-bring-up-guide), [`InfraredMediaFrame.IsIlluminated`](https://learn.microsoft.com/en-us/uwp/api/windows.media.capture.frames.infraredmediaframe.isilluminated)).
**Alternatives Considered**: `ExclusiveControl` with `InfraredTorchControl` set to alternating illumination (rejected: it can block Hello sign-in and other apps). It is the only fallback if the spike shows the illuminator stays off for a shared reader, and that would be an owner decision.
The owner's camera is an external Windows Hello camera. Hello certification requires pairs of illuminated and ambient frames, so `IsIlluminated` metadata is expected on it. Enhanced Sign-in Security does not support external cameras, so ESS cannot hide this camera's IR source. Hello sign-in with this camera is the SC-005 test.
**Trade-offs**: If the driver lights the IR only when Hello asks, shared reads may see dark frames. The feature then reports `unusable` and stays on color. Phase 0 checks this before any production code depends on it.

### Decision 9: Reporting and UI

**What**:
- The snapshot `camera` block gains `sensor`, `presence_sensor` (the sensor of the accepted observation behind `presence`), `infrared_available` and `infrared_status` (FR-006, FR-008).
- Windows Settings > General shows a switch row, **Use the infrared sensor**, under the camera picker, with help text that mentions the possible glow. The row appears only after the camera has been sampled once with presence protection on, and only while `infrared_available` is true.
- Below the switch, a status line with a status dot shows the infrared state (sensor ready, in use, images unusable, blocked by privacy settings, in use or reserved, not supported, error). Each failure line also says that color is being used.
- The flyout camera line and the General status line append a localized sensor suffix when `presence_sensor` is `infrared`: the `cameraSensor.infrared` resource in parentheses, "(infrared)" or "(infravermelho)", after the status text, as in "Camera: functioning (infrared)".
- macOS shows nothing new. It carries the settings field unchanged.
- Strings are added in en-US and pt-BR `Resources.resw` (FR-013).

**Why**: US-003 and US-004 need a visible state, and US-002 needs no change for cameras without infrared.
**Trade-offs**: Windows Enhanced Sign-in Security may remove the IR camera from enumeration entirely (not documented for MediaCapture, and not testable on the owner's USB camera, which ESS does not support). Such a device shows no infrared row, and the user guide says so.

### Decision 10: The validation spike gates the production work

**What**: Phase 0 adds a diagnostic infrared probe to the Windows app, run from the command line next to the existing camera diagnostics. It prints:
- the source groups and the pairing result with its reason;
- the IR formats and `IsShareable`;
- the open result and HRESULT;
- for each frame: `IsIlluminated`, mean, saturated fraction, usability, detector status and confidence, and latency;
- a summary for a requested duration at one sample per second.

It never writes frames to disk. On the owner's Windows machine with the Lenovo Performance Camera (`17ef:4839`), it answers:
1. Can an unpackaged app read IR in shared read-only mode?
2. Which format does the source deliver, and is illumination metadata present?
3. Does the illuminator turn on for a non-Hello reader?
4. Detection rates in the dark, with replicate-only and with stretch preprocessing.
5. Do Windows Hello sign-in and a video call still work while the probe runs?

The same probe produces the SC-001, SC-002, SC-003 and SC-007 counts for the validation report.
**Why**: The spec lists these unknowns as unverified. Answers 1 or 3 failing would make the feature infeasible without exclusive control. That is an owner decision, so the plan stops there instead of building on it.
**Success bars confirmed**: SC-001 ≥ 95% present over 600 samples (10 min at 1 Hz) in a dark room. SC-002 ≥ 99% no-face samples over 600 samples, with absence confirmed in two misses. SC-004 average CPU and working set within 25% of the color baseline, measured with the method of `specs/archived/windows-version/validation/performance.md`.

## Architecture Overview

**Before**: The Windows backend opens only the color source of the selected group. Inference gates on luma 18. In the dark the core enters `light_only` and presence is suspended (unknown). Infrared-only groups are listed internally but never opened.

**After**: The backend also finds the infrared partner of the selected color camera and reports whether one exists. The core picks the sensor for each sample. The driver opens that sensor through the same lifecycle. Infrared frames (illuminated only) go to `tv_inference_detect_gray8`, and present or absent results are submitted as normal observations tagged `sensor: "infrared"`. An unusable or failed infrared attempt is reported as `infrared_status`, and the core immediately schedules a color sample and backs off infrared. Dimming, keep awake and lock consume observations without regard to the sensor.

### Component Structure

**New Files/Modules:**
- `crates/telaviva-core/src/infrared.rs`: pure infrared sensor policy (capability, outcome, escalating retry, fallback flag) with unit tests.
- `crates/telaviva-core/tests/infrared_presence_contract.rs`: JSON contract tests (command validation, sensor choice, fallback cadence, low-light gating, effects parity, settings default and round-trip, generation handling, macOS-like shell that never reports).
- `native/windows/Platform/InfraredProbe.h/.cpp` (or an extension of `TelaViva/Host/DisplayDiagnostics.cpp`, following the existing diagnostics entry point): the Phase 0 and validation probe.
- `native/windows/Tests/infrared_pairing.cpp` (or new cases in `camera_selection.cpp`): partner rules.
- `specs/archived/infrared-presence-detection/validation/spike.md` and `validation/results.md`: spike answers, tuned constants, SC measurements, Hello coexistence, illuminator observations.

**Modified Files:**
- `crates/telaviva-core/src/settings.rs`: `infrared_presence: bool` with `#[serde(default = "default_true")]`, `Default` true.
- `crates/telaviva-core/src/core.rs`:
  - Envelope whitelist and dispatch for `infrared_status`; optional `sensor` on `presence_observation`.
  - The `update_settings` arm for the new setting.
  - In `presence()`: `low_light` and `usable_light_samples` are left unchanged for infrared, and `presence_sensor` is recorded.
  - `camera_mode()` gating (Decision 5), the cadence branch for `fallback_pending`, and the snapshot fields.
  - The infrared state reset on a settings save, a camera resume and a camera change.
- `crates/telaviva-core/src/camera_lifecycle.rs`: the optional `sensor` in `Reconcile` and in `same_camera`; parse and tests.
- `crates/telaviva-core/src/lib.rs`: `mod infrared`.
- `crates/telaviva-inference/src/lib.rs`: `tv_inference_detect_gray8`, the `UNUSABLE` constant, the infrared usability check and the layout-generic preprocessing; unit tests including an oracle (gray8 equals BGRA with replicated channels).
- `crates/telaviva-inference/src/header_contract_tests.rs`, `include/telaviva_inference.h`: the new prototype and constant.
- `native/windows/Platform/CameraSelection.h/.cpp`: `CameraSourceRecord` gains `containerId`, `panel` and `shareable`; adds `findInfraredPartner`.
- `native/windows/Platform/CameraFormatSelection.h`: subtype list per sensor; IR ranking.
- `native/windows/Platform/ICameraBackend.h`:
  - `enum class CameraSensor { Color, Infrared }` and `enum class PixelLayout { Bgra8, Gray8 }`.
  - `CameraFrame` gains `sensor` and `layout`, and its pixel buffer `bgra` is renamed `pixels`.
  - `open(cameraId, targetFps, sensor, callbacks)`.
  - `CameraInfo` gains `hasInfraredPartner`.
- `native/windows/Platform/MediaCaptureBackend.cpp/.h`: ContainerId, panel and `IsShareable` reads; partner lookup; the infrared open path (Decision 8); illuminated-frame filter; Gray8 copy; infrared failure classification.
- `native/windows/Platform/CameraStatus.h/.cpp`: the infrared classifier (`permission`, `busy`, `unsupported`, `error`, `unusable`).
- `native/windows/Platform/CameraLifecycleDriver.h/.cpp`:
  - Reads `camera.sensor` and passes it to reconcile and to open.
  - Reports `infrared_status` capability (`available` or `none`) when it changes for the current generation.
  - Tags observations with their sensor, and routes infrared failures and unusable frames to `infrared_status` instead of presence `unavailable`.
- `native/windows/Platform/FrameAnalyzer.h`, `InferenceHost.h/.cpp`: dispatch by `PixelLayout`; `TvInferenceApi::detectGray8`; `AnalysisStatus::Unusable`.
- `native/windows/Platform/JsonCodec.h/.cpp`: the settings field; the snapshot fields; the `infrared_status` command builder; the optional `sensor` on the presence observation.
- `native/windows/Platform/SettingsModel.h/.cpp`: the draft field round-trip.
- `native/windows/TelaViva/GeneralPage.xaml.cpp`: the switch row and the infrared status line.
- `native/windows/TelaViva/Host/AppController.cpp`: the sensor suffix in `cameraLine` and `buildFlyoutState`, and the probe entry point.
- `native/windows/TelaViva/Strings/en-US/Resources.resw`, `.../pt-BR/Resources.resw`: the new keys (contracts.md lists them).
- `native/windows/Tests/*`: `camera_selection.cpp`, `camera_format_selection.cpp`, `camera_lifecycle_driver.cpp` (plus `FakeCamera.h` support for the sensor and IR failures), `camera_status_mapping.cpp`, `inference_host.cpp`, `json_codec.cpp`, `settings_payload.cpp`.
- `native/macos/TelaViva/CoreBridge.swift`, `native/macos/Tests/CoreBridgeTests.swift`: carry `infrared_presence` through the settings codec unchanged (no UI).
- Docs:
  - `api.md`: the new command, fields, setting and inference function.
  - `docs/user-guide.md`: Presence protection, Low light, Camera use, Privacy.
  - `docs/styleguide.md`: the Windows General row and status line; the platform mapping that marks this not applicable on macOS.
  - `README.md`: Privacy (the infrared sensor).
  - `ARCHITECTURE.md`: the presence flow and a feature section.
  - `CHANGELOG.md`: Unreleased Added (Windows) and the macOS exclusion; the upgrade note extended with `infrared_presence`.
- ADR work happens at `/codeadvisor-dev:finalize`, because the `adr_policy` is full:
  - A new ADR 0050, "Infrared presence sensor on Windows".
  - ADR 0022's infrared exclusion is superseded.
  - Dated amendments to ADR 0002 and 0003 (darkness no longer suspends presence when infrared works) and to ADR 0041 (infrared absence locks).
  - A note on ADR 0042 (the model's input domain now includes near-infrared).

### Component Relationships

- The **core** is the only owner of policy. It decides the sensor, how presence affects dimming, keep awake and lock, light-only gating and cadence. It never calls the OS, never sees frames, and never produces localized text (ADR 0015).
- **`camera_lifecycle`** (inside the core ABI) owns session identity and timing. The sensor joins that identity.
- **`CameraLifecycleDriver`** translates the snapshot (mode, capture mode, sensor) into backend open and close calls. It routes analysis results to `presence_observation` or `infrared_status`.
- **`MediaCaptureBackend`** owns WinRT: enumeration, pairing data, open, frame filtering and copy. `CameraSelection` holds the pure pairing rules.
- **`InferenceHost`** chooses the inference function by pixel layout. **`telaviva_inference`** owns usability checks and detection, and keeps one model session for both layouts.
- The **UI** reads only the snapshot (`camera.*`, `settings.infrared_presence`) and writes the setting through the existing settings path.

### Data Flow

**Infrared sample (US-001)**:
1. The driver enumerates at sample start (as today). The backend computes the infrared partner of the selected camera, and the driver submits `infrared_status {status: "available"}` the first time for this generation.
2. The core sets the capability to `available`. Since `infrared_presence` is on and no retry is pending, the snapshot shows `camera.sensor = "infrared"` and the mode is `face` even if `low_light` was set.
3. The driver reconciles with sensor `infrared`, and the lifecycle (re)starts the session. The backend opens the IR source in shared read-only mode and delivers illuminated Gray8 frames.
4. Each analyzed frame goes to `tv_inference_detect_gray8`:
   - `PRESENT` or `ABSENT` is submitted as `presence_observation {status, sensor: "infrared"}`.
   - The core applies the usual two-miss, dim, keep-awake and lock logic and sets `presence_sensor = "infrared"` and the outcome to `active`.
5. The UI shows "Camera: functioning (infrared)" and the infrared status "in use".

**Infrared unusable or blocked (FR-004, FR-008)**:
1. The frame is `UNUSABLE`, no illuminated frame arrives within 5 s, or the open fails. The driver submits `infrared_status {status: "unusable" | "permission" | "busy" | "unsupported" | "error"}` and closes the session.
2. The core records the outcome, sets the escalating `retry_at_ms` and `fallback_pending`, and switches `camera.sensor` to `color`. The next sample runs after `RESUME_FIRST_SAMPLE_MS`. Presence state is untouched.
3. The color sample runs today's path. It may report `insufficient_light`, and then light-only applies until the infrared retry time passes or two usable-light checks pass.
4. Once a later observation timestamp reaches `retry_at_ms`, the sensor returns to `infrared` (step 3 of the infrared sample).

**No infrared (US-002, FR-011)**: The partner lookup finds nothing, and the driver submits `infrared_status {status: "none"}` once (or nothing at all, since the capability defaults to `none`). The sensor is always `color`, so the core and the UI behave as today. macOS takes this path implicitly.

**Setting off (US-003)**: Saving `infrared_presence = false` bumps the camera generation (existing rule). The sensor is `color` and `infrared_status` is `off`. The status line is hidden, and the switch stays visible while a partner is known. The app learns about the partner when the camera is sampled once with presence protection on, so the switch appears after that first sample.

## Implementation Approach

### User Story Mapping

**US-001: Keep detecting in a dark room**
- Files: `infrared.rs`, `core.rs`, `camera_lifecycle.rs`, inference `lib.rs`, `MediaCaptureBackend.cpp`, `CameraSelection.cpp`, `CameraLifecycleDriver.cpp`, `InferenceHost.cpp`, `JsonCodec.cpp`.
- Key components: the sensor policy, pairing, the infrared open path, and `detect_gray8`.
- Dependencies: the Phase 0 spike answers (readability, format, illuminator, accuracy).
- Testing: Rust contract tests for sensor choice, low-light gating and effects parity; inference oracle and usability tests; driver tests with `FakeCamera` emitting Gray8 frames; probe measurements for SC-001, SC-002, SC-003 and SC-007.

**US-002: Cameras without infrared are unchanged**
- Files: the same, with the default capability `none`.
- Testing: the existing presence, low-light and camera suites unchanged and green (SC-006); a contract test where no `infrared_status` is ever sent and the snapshot equals today's apart from the additive fields; a driver test with a color-only `FakeCamera`; macOS `CoreBridgeTests` round-trip.

**US-003: See and turn off infrared**
- Files: `settings.rs`, `core.rs`, `JsonCodec`, `SettingsModel`, `GeneralPage.xaml.cpp`, `AppController.cpp`, `Resources.resw` (both locales), `CoreBridge.swift`.
- Testing: settings default true, persistence and wrong-type rejection; snapshot `infrared_status = "off"` when disabled; the Windows codec and settings payload tests; a hand check of the row, the status line and the flyout suffix in both locales; a Narrator name on the switch.

**US-004: Clear status when infrared is reserved or blocked**
- Files: `CameraStatus.cpp`, `MediaCaptureBackend.cpp`, `CameraLifecycleDriver.cpp`, `infrared.rs`, UI strings.
- Testing: classifier unit tests per HRESULT or condition; a driver test where an IR open failure yields `infrared_status` and a color sample follows with presence untouched; a core test of the 10 min backoff and the reset on a settings save or a resume.

## Integration Points

- **Core C ABI**: unchanged prototypes, `TV_CORE_ABI_VERSION` stays 1. Additive JSON only: one command, one optional field, four snapshot fields, one setting (see [contracts.md](contracts.md)).
- **Inference C ABI**: one new export and one new constant, additive. `check-dll-exports.ps1` and `header_contract_tests.rs` are updated.
- **Settings file**: schema 1 plus `infrared_presence`. Older builds reset a settings file that contains it (`deny_unknown_fields`). The existing CHANGELOG upgrade note is extended.
- **WinRT**: `MediaFrameSourceGroup`/`MediaFrameSourceInfo` (`SourceKind`, `IsShareable`, `DeviceInformation`), `System.Devices.ContainerId`, `EnclosureLocation.Panel`, `VideoMediaFrame.InfraredMediaFrame`.
- **Windows Hello and video calls**: coexistence through shared read-only mode only, verified by hand (SC-005).
- **macOS**: settings codec only; the new snapshot fields are ignored by `Codable`.

## Technical Constraints

- No network use, no new dependency, no model change, and no persistence of frames or biometric data (FR-010, AGENTS.md). The probe prints numbers only.
- Shared read-only mode only, and no device controls (FR-009). The infrared session follows the same lifecycle rules (retained 2 fps or single-frame, battery, lid, display sleep, brightness gate), because it goes through the same driver and lifecycle.
- Core time handling stays as it is: wall-clock checks on observation intake and timestamp-driven policy, with no new clock read in `infrared.rs`.
- en-US and pt-BR strings; Windows UI says "Laptop"/"Notebook" where relevant (not affected here).
- This is not a release: no version bump.
- Hardware validation needs the owner's Windows machine and camera. macOS evidence cannot substitute for it.

## Risks & Mitigations

| Risk | Impact | Mitigation |
| --- | --- | --- |
| RetinaFace accuracy on near-infrared is below the SC-001/SC-002 bar | The feature does not meet its purpose | Phase 0 measures replicate-only and percentile stretch. If both fail, stop and bring an infrared-trained detector option (new ADR, license check) to the owner. No production path ships before the spike passes. |
| The illuminator stays off for a shared read-only reader | IR frames are dark, so the feature is always `unusable` | Phase 0 answer 3. Exclusive control with torch mode is an owner decision because it risks Hello and video calls. |
| An unpackaged app cannot read the IR source (driver hides it or it is not shareable) | No infrared at all | Phase 0 answer 1; `unsupported` status; color behavior unchanged. |
| Wrong pairing on multi-camera laptops (front and rear share the PC container) | The IR of another camera judges presence | Same-group rule first; the PC container is accepted only with a matching panel; ambiguous means none; pairing unit tests. |
| Infrared flaps between usable and unusable | Session restarts and extra samples | The non-result does not change brightness; the escalating retry (60 s, 5 min, 10 min); restarts go through the lifecycle. |
| Sunlight or a very close face saturates IR | A false absence | The saturation check returns `UNUSABLE` and color decides (SC-007); thresholds tuned in the spike. |
| The always-on IR illuminator is visible or annoying with **Keep camera on** | User discomfort | Visible status, a default-on switch that is easy to turn off (US-003), and help text; the observation recorded in the validation report (SC-004). |
| Enhanced Sign-in Security hides the IR camera | No infrared row on those laptops | A documented limit in the user guide; behavior equals "no infrared". |
| Resource growth | SC-004 | One session at a time, a Gray8 path (smaller copies), the same model session, and measurement against the 25% bar. |
| Older build reads the new setting | Settings reset on downgrade | The upgrade note in the CHANGELOG (existing pattern). |

## Open Questions

None for the owner at design time. Phase 0 can surface one owner decision: if a shared reader cannot get illuminated frames, or accuracy fails with both preprocessing options, the plan stops and asks whether to use exclusive control or a different detector.

## Next Steps

1. Review this architecture and [contracts.md](contracts.md).
2. Run `/codeadvisor-dev:plan`, with Phase 0 (spike on the owner's Windows machine) gating the production phases.

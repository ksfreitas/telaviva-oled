# ADR-0053: Infrared presence sensor on Windows

**Status:** Accepted; implemented on Windows. Hardware checks pending: the dark-room detection rates, Windows Hello and video-call coexistence, and the Settings and flyout hand check. macOS keeps color-only detection by platform scope.
**Date:** 2026-12-10
**Feature:** infrared-presence-detection
**Spec:** [Spec](../specs/archived/infrared-presence-detection/spec.md)

**Note:** The design reserved the number 0050. That number was taken by the Windows layout ADR, so this record is 0053.

## Context

Presence protection detects a face with RetinaFace on color frames ([ADR 0042](0042-occlusion-robust-face-detection.md)). When a color frame's mean luma is below 18, inference returns `insufficient_light`. The core treats that as unknown and switches to light-only mode, which suspends presence, as [ADR 0002](0002-external-monitor-control-and-oled-presence-protection.md) and [ADR 0003](0003-camera-lifecycle-and-display-suspension.md) define. In a dark room, or a room lit only by the monitor, the app cannot dim an OLED that nobody is looking at. That is the burn-in case the app exists for.

Many Windows laptops and webcams have a near-infrared sensor with its own illuminator, used by Windows Hello face sign-in. It sees a face regardless of room light. The owner's Lenovo Performance Camera (USB `17ef:4839`) has one. Its RGB and infrared functions are separate USB interfaces of one physical device.

On Windows, the backend already enumerates infrared sources, but it hides infrared-only groups and never opens them. [ADR 0022](0022-windows-presence-camera-shared-mediacapture.md) made that choice because the detector had not been validated on infrared frames. This ADR records the decision that follows that validation.

On macOS, AVFoundation lists only the RGB function of that camera, although the device exposes the infrared camera as USB interface 2 (checked with `ioreg` and `system_profiler` on 2026-12-09). No Mac built-in camera has an infrared sensor. Reading the infrared interface directly needs root, an entitlement that Apple grants on request, or a DriverKit or CoreMediaIO system extension.

## Decision

- On Windows, when the selected camera has an infrared source from the same physical device, presence is read from that source, in the dark and in light. The color source is used only when infrared is off, missing, cannot be opened or delivers unusable frames.
- The infrared source is paired automatically with the selected color camera. It has no entry in the camera picker, the history or the default fallback. An ambiguous pairing is never guessed: when more than one device could pair, none does.
- The new setting `infrared_presence` (Boolean, default `true`) turns the feature off. With it off, or with no infrared source, presence works as it does today.
- Infrared results have the same effects as color results: dimming, keep awake, and locking after confirmed absence when that option is on. Only the sensor that reads presence changes. While infrared works, darkness does not suspend presence; color still does.
- The core chooses the sensor for each sample (`camera.sensor`) and records the sensor behind each presence result (`camera.presence_sensor`). The shell reports infrared availability and failures through `infrared_status`. The sensor policy is a pure module of the shared core, `crates/telaviva-core/src/infrared.rs`, with no clock read.
- An infrared failure or unusable frame is a non-result. It changes no presence state, and a color sample decides in the same cycle. Infrared is retried after 60 s, then 5 min, then 10 min (the cap), for consecutive unusable frames, and after 10 min for permission, busy, unsupported and error outcomes.
- The infrared source is opened in shared read-only mode, with the same lifecycle rules as color. Only illuminated frames are used. The infrared torch control is never used.
- A new inference entry point, `tv_inference_detect_gray8`, takes single-channel frames and returns `TV_INFERENCE_UNUSABLE` (`4`) for a dark or saturated frame. Usable frames go through the same RetinaFace model, with the same 0.50 threshold and NMS.
- The Windows UI adds the switch "Use the infrared sensor" under the camera picker, a status line for the infrared state, and a "(infrared)" suffix (pt-BR "(infravermelho)") on the flyout and the General camera status when infrared produced the result.
- Scope: Windows only, as the owner decided on 2026-12-09 (decision Q1). macOS carries the setting through its codec, shows nothing new and keeps color-only detection. This is the platform-scope exception to the both-platforms rule in AGENTS.md.
- Detection still means any face. Frames stay in memory and are never stored. The app neither reads nor uses Windows Hello templates or other biometric data.

## Alternatives Considered

- A separate camera entry for the infrared source. Rejected by decision Q2. Pairing keeps the picker, the history and the stored camera id unchanged.
- Running both sensors on every sample. Rejected: it doubles capture and inference cost, against the 25% resource bar (SC-004).
- Exclusive control with `InfraredTorchControl`, to drive the emitter. Not adopted: it can block Windows Hello and other apps. The one probe run of 2026-12-09 saw the emitter light up for a shared reader after a warm-up, so the feature does not need it. It remains the only fallback if a shared reader never gets lit frames, and using it would need a new owner decision.
- Converting infrared frames to BGRA and calling the color entry point. Rejected: it applies the color luma gate, adds a 4x copy per frame and has no unusable result.
- An infrared-trained detector. Deferred. It needs a new ADR and a license check of an open-source model, and it is taken only if the dark-room validation fails with both preprocessing options.
- Per-frame contrast stretching as the preprocessing. Kept as the second option for the dark-room validation. It is adopted only if replicate-only preprocessing misses SC-001 or SC-002 and stretching meets them.
- Reporting an infrared failure as `insufficient_light`, which would block the infrared retry, or as `unavailable`, which would trigger the camera retry backoff of [ADR 0036](0036-camera-failure-retry-in-the-core.md). Rejected.
- On macOS: libuvc with a privileged helper, or a DriverKit or CoreMediaIO extension. Rejected: root or administrator approval, a fragile detach of Apple's driver, and the exclusion in FR-012.
- Pairing by parsing VID, PID and interface numbers from the interface path. Rejected as the main rule, because the format is undocumented. Kept for diagnostic output only.

## Consequences

- On Windows, presence can work in a dark room with an infrared-capable camera. The dark-room rates are not measured yet (SC-001 and SC-002 are pending). The only evidence is one lit-room probe run on 2026-12-09: 18 of 19 one-per-second samples present, with the first frame dark. That run does not establish the dark-room result.
- Darkness no longer suspends presence on Windows while infrared works. Dated amendments are recorded in [ADR 0002](0002-external-monitor-control-and-oled-presence-protection.md), [ADR 0003](0003-camera-lifecycle-and-display-suspension.md) and [ADR 0041](0041-lock-session-on-confirmed-absence.md), and [ADR 0042](0042-occlusion-robust-face-detection.md) has a note that its input now includes near-infrared.
- This ADR supersedes the infrared exclusion of [ADR 0022](0022-windows-presence-camera-shared-mediacapture.md) for the Windows presence camera; ADR 0022 is marked partially superseded and carries a dated amendment.
- The core C ABI stays at version 1, the settings schema stays at 1, and the inference ABI gets no version constant. The changes are additive: one command (`infrared_status`), an optional `sensor` key on `presence_observation` and on the lifecycle `reconcile` event, four snapshot fields, one setting, and one inference export with its status constant.
- Existing users with an infrared-capable camera get the feature when they upgrade, because the switch defaults to on (decision Q5). The switch turns it off.
- A build older than this one resets `settings.json` when it finds `infrared_presence`, because it rejects unknown fields. The CHANGELOG upgrade note says so.
- Windows Enhanced Sign-in Security may hide the infrared source. On such a laptop the app shows no infrared row, the same as for a camera without infrared. The owner's USB camera does not support Enhanced Sign-in Security, so this case cannot be tested on it.
- Windows and the camera driver, not the app, control the infrared emitter. It may glow while the infrared source is open. The help text says so, and the switch turns infrared off. Its behavior with Keep camera on is not measured.
- The resource cost is not measured yet (SC-004). The design keeps one camera session at a time and reuses the loaded model.
- Hardware checks still pending: Windows Hello sign-in and video calls while infrared runs (SC-005), the dark-room hand check, the Settings and flyout check in en-US and pt-BR, and the face classes of SC-003.

## Amendment 2026-12-23: the user's minimum applies to infrared

[ADR 0055](0055-user-adjustable-face-confidence.md) makes the minimum face confidence a user setting. Infrared frames are passed to `tv_inference_detect_gray8_scored` with the same value as color frames, so "the same 0.50 threshold" above now means the default. The preprocessing, the usability bounds and the NMS step do not change. No dark-room rate is measured at any value. The placement of rows on the General page described above is also superseded by [ADR 0056](0056-common-settings-structure.md) (common Settings structure): the protection sections are on the Protection page, and the camera rows and status are on Advanced.

## Non-Obvious Constraints

- Shared read-only mode is the only mode the app uses for the infrared source. Exclusive control would take the device from Windows Hello and video calls.
- Frames are used only when the emitter is on. A frame whose metadata says it is not illuminated is released before the 2 fps throttle, so the retained rate counts lit frames only. Frames without that metadata are used as they are. The first 0.8 s after a session opens are discarded as warm-up, because the emitter starts dark (one probe frame at 53 ms was dark). An unusable result within 3 s of opening is ignored. With no lit frame within 5 s, the result is `unusable`.
- The usability bounds, a mean below 12 and more than 30% of samples at 250 or above, are provisional. The production code was built before the hardware gate closed, so the dark-room measurements can still change them.
- An infrared failure never counts as absence and never clears dims. The color sample that follows decides.
- `low_light` set by a color sample can stay set while infrared runs. It is ignored, not cleared, until the next color sample.
- The computer's own container id is shared by built-in devices, so the container match applies to it only when both sources are built in and report the same panel. Without that rule, the front and rear cameras of one laptop could pair wrongly.
- The stored camera id and the history stay color device ids, so the pairing needs no settings migration.

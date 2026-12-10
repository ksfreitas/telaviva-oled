# Feature Specification: Infrared presence detection

**Feature Branch**: `feat/infrared-presence-detection`
**Input**: Owner request in chat, 2026-12-09: use the infrared sensor that some webcams carry for Windows Hello to detect presence when it is available, so that presence keeps working in the dark.

## Context and Understanding

Presence protection decides whether a person is in front of the screen by running RetinaFace on color frames (ADR 0042). Before the detector runs, the inference crate measures mean luma and, below 18 on a 0-255 scale, returns `insufficient_light` (`crates/telaviva-inference/src/lib.rs:85`, `:503-508`). The core treats that as "unknown", not as absence. It clears presence dims, stops counting misses, never requests a lock (ADR 0041), and switches the camera to `light_only` mode until two usable-light checks pass (`crates/telaviva-core/src/core.rs:1024-1064`). In practice, in a dark room, or a room lit only by the monitor, the app cannot dim an OLED that nobody is looking at, which is exactly the burn-in case the app exists for.

Many webcams and Windows laptops have a second sensor: a near-infrared camera with its own illuminator, used by Windows Hello face sign-in. It sees a face regardless of room light. The owner's own camera, a Lenovo Performance Camera (USB `17ef:4839`), has one.

What exists today:

- **Windows** already sees infrared sources. Enumeration reads `MediaFrameSourceKind.Infrared` from each `MediaFrameSourceGroup` (`native/windows/Platform/MediaCaptureBackend.cpp:178-185`). Infrared-only groups are hidden from the picker, the history and the default fallback (`native/windows/Platform/CameraSelection.cpp:152-194`), and only the Color source of a group is ever opened (`MediaCaptureBackend.cpp:368-380`). The reason is decision Q8 of the Windows version: "hidden until validated with the detector" ([spec](../archived/windows-version/spec.md), FR-009; [ADR 0022](../../adr/0022-windows-presence-camera-shared-mediacapture.md)). The hardware row that would check this (P3) has never been run. This feature is the validation Q8 deferred.
- **macOS** has no infrared path. Discovery uses `.builtInWideAngleCamera` and `.external` with BGRA output only (`native/macos/TelaViva/PresenceCamera.swift:315`, `:338`). On the owner's Mac, the Lenovo camera exposes two USB video functions, "Lenovo Performance RGB Camera" (interface 0) and "Lenovo Performance IR Camera" (interface 2), but AVFoundation lists only the RGB one (checked with `ioreg` and `system_profiler SPCameraDataType` on 2026-12-09). No Mac built-in camera has an infrared sensor.
- **Inference** accepts only top-down BGRA8 and feeds RetinaFace a 3-channel BGR tensor with mean subtraction (`lib.rs:741-851`). The model was trained on color images, and its accuracy on near-infrared grayscale frames is unknown.

## Feature Description

When the camera used for presence also has an infrared sensor, TelaViva OLED uses that sensor for face detection, day and night, and uses the color sensor only when infrared is off, missing or unusable. The user sees presence protection, keep awake and lock on absence keep working in a dark room instead of stopping on "Not enough light". Infrared changes only how presence is read: a present or absent result has the same effects as one from the color sensor. Nothing changes for cameras without infrared or with infrared turned off. The first delivery is Windows only (decision Q1); macOS gets a feasibility check during design. Detection still means "any face": no identity, no enrollment and no use of Windows Hello's biometric data. Frames stay in memory and are never stored, as today.

## Requirements *(mandatory)*

### Proposed solution

- **US-001**: As a person working in a dark room with an infrared-capable webcam, I want the app to keep detecting me, so that the OLED monitor dims when I leave and comes back when I return, without relying on room light.
- **US-002**: As a person whose webcam has no infrared sensor, I want the app to behave exactly as it does today, including the current low-light messages.
- **US-003**: As a privacy-minded person, I want to see when the infrared sensor is in use and to turn it off, because its illuminator can glow and it is a second sensor looking at me.
- **US-004**: As a person on a Windows device where the infrared camera is reserved for Windows Hello, I want a clear status that infrared is not available, instead of a silent failure.

### Functional Requirements

- **FR-001**: System MUST detect whether the camera chosen for presence has an associated infrared source and pair it automatically with the color source of the same physical device. The infrared sensor MUST NOT appear as its own entry in the camera picker, the history or the default fallback (decision Q2).
- **FR-002**: System MUST prefer the infrared source for face detection whenever the paired camera has one and the setting is on, regardless of room light (decision Q3). It MUST use the color source when the infrared source is missing, cannot be opened or delivers unusable frames.
- **FR-003**: System MUST run the same detector contract on infrared frames (present / absent / unusable), including the confidence threshold and two-miss confirmation, unless validation (SC-001, SC-002) shows the infrared input needs its own threshold or preprocessing.
- **FR-004**: System MUST treat an infrared frame that is unusable (illuminator off, frame black or saturated, stream not delivered) as "unknown", never as absence. It MUST then use the color source, and when the color frame is also too dark, the current low-light behavior applies.
- **FR-005**: System MUST give infrared results exactly the same effects as color results: a confirmed infrared absence dims monitors and the built-in display, ends the keep-awake lease and requests a session lock when **Lock the screen after confirmed absence** is on; an infrared presence restores them. Only the sensor that reads presence changes (decision Q4).
- **FR-006**: System MUST report which sensor produced the current presence result, so that the popup or flyout and Settings can show it (for example "Present (infrared)").
- **FR-007**: System MUST provide a setting to turn infrared presence detection off, and MUST keep the current color-only behavior when it is off. The setting MUST default to on (decision Q5).
- **FR-008**: System MUST report a distinct status when an infrared source exists but cannot be opened (reserved by Windows Hello Enhanced Sign-in Security, denied by privacy settings, in use, or unsupported format), and MUST keep color detection running.
- **FR-009**: System MUST open the infrared source in shared, read-only mode with the same lifecycle rules as the color source (retained 2 fps or single-frame checks, battery, lid, display-sleep and brightness-gate suspension), so that it never blocks Windows Hello sign-in or a video call.
- **FR-010**: System MUST keep frames in memory only, as today, and MUST NOT read, store or use Windows Hello templates or any biometric data.
- **FR-011**: System MUST behave identically to today on cameras without an infrared source.
- **FR-012**: The first delivery MUST implement infrared detection on Windows. Design MUST include a macOS feasibility check; macOS stays out of this feature if reaching the infrared function needs a driver or a system extension (DriverKit or CoreMediaIO), and the macOS app then keeps today's color-only behavior. Shared parts (settings field, core status, inference entry point, localized strings, docs) MUST stay platform-neutral (decision Q1).
- **FR-013**: System MUST localize every new string in en-US and pt-BR and update `docs/user-guide.md` (Presence protection, Low light, Camera use, Privacy) and `docs/styleguide.md` for any new UI.

## Success Criteria *(mandatory)*

### Measurable Outcomes

- **SC-001**: On Windows, with the owner's Lenovo Performance Camera in a room dark enough that color reports insufficient light, a person seated normally in front of the screen is reported present in at least 95% of samples over a 10-minute session (proposed bar, to be confirmed in design).
- **SC-002**: In the same dark setup, an empty chair produces no "present" result in at least 99% of samples, and absence is confirmed within the same latency as in a lit room with color (two misses).
- **SC-003**: The face classes that ADR 0042 covers in color (glasses, a hand partly over the face, a mask) are detected in infrared at a rate written down in the validation report. Any class that falls below the color rate is listed as a known limit.
- **SC-004**: With infrared in use, the app's average CPU use and memory stay within 25% of the color-only baseline measured the same way (proposed bar). Because infrared is preferred all day (Q3), the validation report also records whether the illuminator is visible and how it behaves with **Keep camera on**.
- **SC-007**: In a lit room, the infrared path keeps the SC-001 and SC-002 rates; sunlight or a very close face that saturates the infrared frame falls back to color instead of producing a false absence.
- **SC-005**: With infrared active, Windows Hello face sign-in still works on the same device, and a video call can still open the color camera.
- **SC-006**: With infrared turned off or on a camera without infrared, all existing presence, low-light and camera tests pass unchanged.

## Decisions

Answered by the owner on 2026-12-09.

| Id | Question | Decision | Requirements |
|----|----------|----------|--------------|
| Q1 | Platform scope | Windows first. Design runs a macOS feasibility check; macOS stays out if it needs a driver or system extension. | FR-012 |
| Q2 | How the infrared sensor is chosen | Paired automatically with the color camera of the same device; no separate picker entry. | FR-001 |
| Q3 | When infrared is used | Always preferred when the camera has it, day and night; color only as the fallback. | FR-002, FR-004 |
| Q4 | Effects of an infrared absence | Same as color: dims and, when enabled, locks. Only how presence is read changes. | FR-005 |
| Q5 | Default for the new setting | On by default when the camera has infrared. | FR-007 |

No open clarifications remain for `/codeadvisor-dev:design`.

## Notes

- **Windows evidence still missing.** Unpackaged `MediaCapture` access to an infrared source, the frame format it delivers (commonly L8 or NV12 luma, sometimes alternating illuminated and ambient frames tagged with illumination metadata), and whether the illuminator turns on for a non-Hello reader are all unverified. `InfraredTorchControl` exists in WinRT for illuminator control and is not used anywhere yet. The validation run of 2026-10-17 lists "Lenovo Performance RGB and IR cameras" on the Windows test machine but did not run row P3. Design should start with a spike on that machine.
- **Enhanced Sign-in Security** on supported Windows devices isolates the Hello camera, so the infrared source may not be readable at all. FR-008 covers this case. It may make the feature unavailable on many modern laptops.
- **Detector input.** RetinaFace expects 3-channel BGR with mean subtraction. A grayscale infrared frame would be replicated into three channels or passed through a new inference entry point, which is a C ABI addition to `telaviva_inference` (no version constant there today) and a design decision. Whether accuracy is good enough is the main technical risk. If it is not, an infrared-trained detector would need a new ADR and an open-source license check.
- **Low-light threshold.** The current luma gate (18) was tuned for color frames. Infrared frames need their own usability check (illuminator off, saturation at short range).
- **Camera selection history.** Today the history and `selected_camera_id` store color device ids. Pairing (Q2) avoids changing that settings contract.
- **ADRs affected.** ADR 0022 (infrared excluded) is superseded or amended. ADR 0002, 0003 and 0041 need amendments: with infrared, darkness alone no longer suspends presence, and an infrared absence dims and locks (Q4).
- **Platform-scope exception.** AGENTS.md requires both platforms in one change unless the owner scopes it; Q1 is that scoping. The archive and CHANGELOG should say macOS does not get infrared detection, and why.
- **Privacy text.** The camera usage description, the Privacy section of the user guide and the README should mention the infrared sensor.
- **Out of scope.** Depth sensors, iPhone Continuity Camera, and any use of Windows Hello biometric APIs.

# ADR 0055: User-adjustable minimum face confidence

- Status: Accepted; hardware check pending
- Date: 2026-12-23
- Feature: detection confidence setting and Settings parity (`specs/detection-sensitivity-and-settings-parity/`)

## Context

[ADR 0042](0042-occlusion-robust-face-detection.md) fixed the RetinaFace threshold at 0.50 and stated that it is not a user setting. In one real room the detector took an object in the background for a face, with a score above the threshold. Presence was reported all the time, so the displays never dimmed while the user was away. The benchmark already showed that one fixed value does not suit every scene: one face-free image scores 0.994, the others 0.39 or less, and two masked faces score 0.508 and 0.621.

## Decision

- **Setting.** `face_confidence_percent` is a number from 30 to 90, with a default of 50. A file without the key loads as 50, a stored value outside the range is clamped, and `update_settings` rejects it. Settings moves it in steps of 5.
- **Detector.** `tv_inference_detect_bgra_scored` and `tv_inference_detect_gray8_scored` are the existing functions plus a `min_confidence` argument, from 0.05 to 1. They return the best score the model gives, even when it is under the minimum. The existing functions do not change and keep 0.50. The device self-test uses them, so the user's value cannot make a device fail validation.
- **Where the value travels.** The core owns the setting. Each shell copies it from the snapshot to its camera thread and passes it on every frame. A change applies from the next frame and does not restart the camera.
- **Reading.** `presence_observation` carries an optional `confidence` from 0 to 1, and the snapshot carries `camera.face_confidence` (number or `null`). The core keeps only the last value, in memory: it is not written to the settings file, the diagnostics or the log.
- **Settings.** The Camera section of Advanced has the slider, a button that restores the default, and the score of the last check, rounded down to a whole percent.
- **Platforms.** macOS and Windows have the same range, step, texts and behavior. The value applies to color and, on Windows, to near-infrared frames ([ADR 0053](0053-infrared-presence-detection-on-windows.md)).

## Alternatives

- A lower or higher fixed value. Rejected: a higher value misses covered faces in other rooms, and a lower one takes more objects for faces.
- A setter on the detector handle. Rejected: it is hidden state that the self-test and the infrared check would share.
- The shell or the core compares the score with the minimum. Rejected: the detector status and the final result could disagree, and the comparison would exist in three languages.
- A region of the image that the detector ignores. Not chosen: it needs a camera preview and breaks when the camera moves.
- A "low, medium, high" choice. Rejected: the user could not match it to the reading.

## Consequences

- With the default, detection gives the same result as before. A test compares both paths on the repository face images.
- A high value can miss a covered or badly lit face. That dims the display of a present user, and it can lock the session when the absence action is on.
- A low value can take an object for a face and keep the screen lit, so protection does not work. The help text says so.
- A score under 5 % is shown as 0 %.
- The reading changes only at each check, and there is none while the camera is off.
- Older builds reject the new key. `Settings` uses `deny_unknown_fields`, so a downgrade to 0.1.8 or earlier resets `settings.json`.
- The two new exports change the inference C ABI only by addition.

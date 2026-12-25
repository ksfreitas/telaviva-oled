# ADR-0057: Confirm an absence on one camera session

**Status:** Accepted. Hardware checks pending; see Not Verified.
**Date:** 2026-12-25
**Feature:** absence-confirmation-and-camera-defaults
**Spec:** [Spec](../specs/absence-confirmation-and-camera-defaults/spec.md)
**Supersedes:** [ADR-0030](0030-short-confirmation-wait-after-first-no-face-check.md). **Supersedes in part:** the two-check rule of [ADR-0002](0002-external-monitor-control-and-oled-presence-protection.md); the 2026-10-22 default of `always_on_camera` in [ADR-0003](0003-camera-lifecycle-and-display-suspension.md); and the release of "Keep awake" and the camera rules of [ADR-0040](0040-presence-driven-idle-inhibition.md).

## Context

Presence protection dims a screen only after an absence is confirmed. Until now every protected screen needed two valid no-face checks in a row. The second came one return interval after the first, 0.5 s by default ([ADR-0030](0030-short-confirmation-wait-after-first-no-face-check.md)). Two checks that close together can both fail when a person turns their head, and ADR-0030 recorded that risk.

The camera's cost depends on how a session is held. With "Keep camera on" off, the camera closed and reopened between the two checks. With "Keep awake while a face is detected" on, the core published `continuous_monitoring` for the whole wait for the return. Both shells close that mode between checks when "Keep camera on" is off, so the camera opened and closed about every 0.5 s while a screen was dimmed.

"Keep camera on" became the default on 2026-10-22 ([ADR-0003](0003-camera-lifecycle-and-display-suspension.md), amendment 2026-10-22) because opening the camera for each check could, depending on the camera, hurt detection and cause "low light" events. That was an observation, not a measurement. Turning the default off brings that exposure back for new installs. Three things reduce it: the confirmation covers a single bad check, a dark first frame keeps the camera open for 5 s, and on Windows infrared does not depend on room light. None of these is measured on hardware.

The owner wants the camera closed most of the time, open only while the app confirms an absence and while it waits for the person to return. The owner also wants fewer false absences.

## Decision

1. **One confirmation state for the camera.** The core replaces the per-screen counts (`Monitor.misses` and `BuiltIn.misses`) with one field, `misses_since_face`: `None` when there is no presence to lose, `Some(0)` after a valid face, and `Some(1..=3)` while a confirmation runs. After a face, the first no-face check starts the confirmation. Three more valid no-face checks, one second apart (`ABSENCE_CONFIRM_CHECKS = 3` and `ABSENCE_CONFIRM_INTERVAL_MS = 1000`), must also find nobody. Only the fourth check confirms the absence, and it dims every protected awake screen at once, built-in and external, for color and infrared checks alike. A face at any check ends the confirmation at once: the person counts as present and the normal interval resumes. The check count and the spacing are fixed, with no new setting (FR-012).

2. **Only a move from presence to absence needs confirmation (owner decision D2).** `misses_since_face` returns to `None` on a confirmed absence, on `insufficient_light`, on `unavailable`, when the selected camera changes, and when the camera is found `disabled` or `suspended`. The last case covers launch, wake, battery pause, camera failure and the app's own lock or screensaver. While "Keep awake" keeps the camera running, battery pause and display sleep do not suspend it, so the earlier face is kept. A new camera generation alone does not clear it, so a settings save or a monitor connection, which start a new generation without suspending the camera, cannot let one bad check dim a screen. With no earlier face, the first valid no-face check confirms the absence at once.

3. **Everything still reports presence during the confirmation (owner decision D3).** A no-face check during the confirmation leaves the presence at `present`, keeps the keep-awake evidence and leaves the lock stage alone. It updates only the last face confidence, and all effects run at the confirming check. "Keep awake" is released only when the absence is confirmed, about three seconds later than before. This replaces the release at the first no-face check chosen in ADR-0040.

4. **The capture mode states when the camera stays open.** The core publishes the following, in this order:

| Condition | `capture_mode` | `next_sample_in_ms` |
|---|---|---|
| Camera disabled or suspended | `stopped` | null |
| Face mode, confirmation running | `continuous_return` | 1000 |
| Face mode, a screen dimmed for absence | `continuous_return` | return interval |
| "Keep camera on" | `continuous_monitoring` | check interval |
| Anything else | `single_frame` | check interval |

The case that returned `continuous_monitoring` for "Keep awake" is removed. With "Keep camera on" off, the camera closes between normal checks whether or not "Keep awake" is on (owner decision D4). It stays open only while the app confirms an absence or waits for the return (owner decision D5). The owner's reason: at checks 0.5 s apart, closing and reopening the camera takes longer than the check itself, and the same holds for the one-second checks of the confirmation. "Keep awake" checks now also get the 5 s dark settle, which exists only for `single_frame`.

5. **The session is held while the core decides.** A one-frame session closes as soon as its result is sent, before the core can answer with `continuous_return`. After a submitted no-face result from a session that would close, the shell sends a new lifecycle event, `hold_session {now}`, and leaves the camera open. While held, extra frames return `discard_warmup`. The next `reconcile` ends the hold and retains the session if the new state keeps sessions open. If no snapshot arrives within 5 s, `frame` returns `assessment_expired` and the shell closes the camera. The retention rule in `reconcile` now retains any eligible session on the same camera and sensor when the new capture mode is `continuous_return`. The rule stays in the core, as [ADR-0014](0014-camera-lifecycle-in-the-core.md) requires, and each shell adds one call.

6. **Frame rate of a session that becomes retained.** On Windows every session opens at the 2 fps software limit. The first frame always passes, so a one-frame check is not slower. On macOS the existing 2 fps cap is applied once, when a one-frame session becomes retained. Without it, a session opened for one check would run at the camera's full rate for the whole absence. This is an exception to the ADR-0003 rule that the rate does not change while a session runs.

7. **Defaults keep saved values (owner decision D1; FR-001 to FR-003).** The default of `always_on_camera` becomes `false` in the core and in the fallbacks of both shells. `infrared_presence` stays `true` on Windows, as [ADR-0053](0053-infrared-presence-detection-on-windows.md) records. Every saved value is kept. The app saves all settings together, so a saved "on" may only be the old default, and nothing in the file tells the two apart; existing users who want the new default can turn it off by hand. The settings schema stays at 1.

8. **Two diagnostic lines.** The core logs `absence_check_started` at the first no-face check of a confirmation and `absence_check_cancelled misses=N` when a face ends it. A confirmed absence keeps logging `presence_dim`. Neither line carries an image, a score or an identifier. They make a false absence that the confirmation prevented visible in the logs (SC-007).

## Alternatives Considered

- **Raise the per-screen limit from two to four.** Rejected: whether a face was seen before is a fact about the camera, not about one screen, and the no-earlier-presence rule would need a second state anyway.
- **Reuse `last_presence` as the earlier-presence state.** Rejected: a new camera generation clears it, so one bad check after a settings change would dim a screen.
- **Confirm in every case, including after launch, wake, a dark image or a camera failure.** Rejected by the owner (D2). It was the recommended option, and the owner chose the faster dim where there is no earlier face.
- **Turn "Keep camera on" off once for everyone on update.** Rejected (D1): a saved "on" cannot be told apart from the old default, and an explicit choice would be lost.
- **Keep the return interval between the confirmation checks, as ADR-0030 did.** Rejected: the spec spaces the checks one second apart so that a turned head is less likely to fail all of them, and FR-012 fixes that spacing. The return interval now affects only the wait for the return.
- **Keep every one-frame session open until the next snapshot.** Rejected: it adds open time to every normal check.
- **Reopen the camera at the first confirming check.** Rejected: it is the close-and-open cycle the owner asked to remove.
- **Keep `continuous_monitoring` for "Keep awake" and make both shells treat it as retained.** Rejected: it contradicts D4 and keeps the camera open between normal checks.
- **Cap the macOS rate on every check.** Rejected: each rate change restarts the stream and blinks the camera light.

## Consequences

- New installs close the camera between normal checks, so its light is off most of the time (US-001). Whether one-frame checks cause more low-light events on some cameras is not measured.
- A turned head is less likely to dim a screen. One face in any of the three follow-up checks cancels the absence (US-002).
- When a person leaves after a face, the dim comes about 3 to 5 s after the first no-face check. Today it comes about 0.5 s after the first (SC-004).
- With no earlier face, one bad check after launch, wake, a dark image or a camera failure dims the screen at once, and the next face check restores it about one return interval later. This is the weaker case the owner accepted (D2).
- "Keep awake" is released about three seconds later than before. Its evidence does not expire first, because the confirmation lasts at most about 5 s and the evidence lasts one check interval plus 15 s from the last face.
- While a screen is dimmed for an absence, the camera stays open until a face returns, the display sleeps, or the app's own lock or screensaver takes over (US-003). A person who is often out of the camera's view triggers a confirmation at many checks, and each costs up to three more checks, at most about 5 s of open camera.
- The lock stage still arms at the confirmed absence, as it did at the dim. `lock.rs` does not change.
- On macOS the camera light may blink once when a confirmation starts, because the rate change restarts the stream. On Windows every session opens at 2 fps.
- A snapshot produced before the core processed the result, but delivered after it, ends the hold early, and the camera reopens once. The window is a few milliseconds on Windows and may be up to one frame analysis on macOS, where the frame analysis runs on the camera queue (not measured).
- Core tests that fix the two-check rule and the "on" default describe the old behavior and change on purpose.
- ADR-0002, ADR-0003, ADR-0030 and ADR-0040 describe the old rules and need pointers to this record. ADR-0053 does not change. The user guide, the architecture, the API document and the changelog must describe the new behavior (FR-019).

## Non-Obvious Constraints

- `misses_since_face` is runtime only. It is never saved and never appears in the snapshot.
- Checks never overlap. Each is scheduled after the previous result, so the confirmation takes three one-second waits, frame waits of up to 0.5 s each and timer tolerance, about 3 to 5 s in total.
- "Waiting for the return" means that a screen is dimmed for an absence. With "Keep awake" on and nothing to dim (protection off, or brightness below the threshold), a confirmed absence only releases "Keep awake", and normal sampling with the camera closed between checks continues.
- An infrared failure is still a non-result: the color check decides in its place, and it never counts as an absence ([ADR-0053](0053-infrared-presence-detection-on-windows.md)).

## Not Verified

- No test on physical camera hardware. Not measured: the camera light, including the one-time macOS blink when a confirmation starts; the time to dim, where 3 to 5 s is an estimate from the wait and frame times; the low-light behavior of one-frame checks when "Keep camera on" is off, which the 5 s dark settle and infrared are expected to limit; and the CPU and energy cost of the longer open camera.
- The owner's check that a normal work session on the Windows PC causes no false dimming (SC-007) is done by hand and is pending.
- The Swift code of the macOS shell is not compiled until the macOS CI runs. `PresenceCamera.swift` has no automated test (ADR-0014), so its wiring is checked by hand on a Mac.
- This record states no test result for the Rust core or the Windows shell.

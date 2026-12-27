# ADR-0059: Run Windows camera opens one at a time and repair late closes

**Status:** Accepted
**Date:** 2026-12-27
**Feature:** popup-transition
**Spec:** [Archived spec](../specs/archived/popup-transition/spec.md), [validation](../specs/archived/popup-transition/validation.md)

## Context

The Windows camera lifecycle driver decides to open or close the camera under its mutex and runs the call after releasing it, because a failed open reports through `onFailure`, which re-enters the driver. The calls come from different threads: pool timers, the core snapshot thread, frame delivery and the UI thread. Nothing ordered them. The published 0.1.9 opened the color camera and the infrared sensor group 43 ms apart at launch. One stream could replace the other without being stopped, and a close could run before the open it was meant for. The capture light then stayed on until the app exited, with "Keep camera on" off. The problem was found while validating the popup transition, which did not cause it.

## Decision

1. **Opens run one at a time.** `openMutex_` is held across `ICameraBackend::open`. An open whose session has ended is skipped, and a session that ended during its open is closed again.
2. **A close older than the newest open is skipped.** That open already ended the older session.
3. **A close that a newer open passed while it was running is repaired.** The driver notices it afterwards and starts the newer session again.
4. **The backend never drops a running session.** `MediaCaptureBackend::open` ends a stored session that it replaces.
5. **Closes take no ordering lock.** `close()` waits for frame delivery, delivery closes through the same path, and `onFailure` is called from inside `open()`. A lock around closes would deadlock.

## Alternatives Considered

- **One lock around every camera call.** It deadlocks for the reasons in decision 5.
- **Session numbers passed to `open` and `close`,** so that the backend compares them atomically. It orders the calls without a repair step, but it changes `ICameraBackend`, the backend, the test fake and their callers.

## Consequences

- Windows only. macOS runs the decisions and `startRunning` and `stopRunning` on one serial queue. This was read in the code, not run on a Mac, and no macOS test covers the order.
- A late close costs one extra open, and the capture light may blink once.
- The `ICameraBackend` interface, the core C ABI and the settings are unchanged.

## Non-Obvious Constraints

- Only timer threads open the camera. If frame delivery or the UI thread ever opens it, `openMutex_` can deadlock against a delivery that the backend waits for.
- Four `lifecycle_driver_` tests cover the order: an overtaking close, two overlapping opens, a close that a newer open passed, and a late close.

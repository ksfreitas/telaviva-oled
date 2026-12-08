# ADR 0044: Retry a failed initial brightness read on a bounded schedule

- Status: Accepted; implemented on macOS and Windows; Windows hand check pending
- Date: 2026-10-30
- Feature: brightness-slider-unavailable-after-failed-discovery-read
- Spec: [Archived spec](../specs/archived/brightness-slider-unavailable-after-failed-discovery-read/spec.md)

## Context

On 2026-10-30 a macOS monitor was connected after a wake and discovered with `brightness=read_failed`. Its card showed "Brightness unavailable" in place of the slider. The monitor stayed unsupported until the app was restarted, when the same monitor read 40/100. The unified log has no brightness, DDC or presence line for it between discovery and the restart.

The initial brightness read runs once per monitor id, when the id is first seen. A failed read makes the shell submit `brightness: {supported: false}`. The core stores that as unsupported and never reads such a monitor, because `reconcile_all` skips monitors without brightness support. The core changes `supported` only when a `monitor_discovered` arrives. On macOS the shell repeats the read for an incomplete monitor only on display events (screen change, wake and the popup Refresh button). A monitor that still does not answer at those events stays unsupported.

Windows has the same gap. Its discovery reads brightness only for a newly added monitor, and nothing reads it again, so the only way back is to unplug and replug the monitor. [ADR 0043](0043-windows-laptop-display-parity.md) listed the wake re-read of a monitor discovered with brightness unsupported (item 7.6 d) as undecided. This ADR decides it.

On macOS, a read that failed because the IOAV service had not been found yet was not recorded for recovery, so no later pass could repair it.

## Decision

The shell retries the initial brightness read for a bounded time, and when the read succeeds it resubmits `monitor_discovered` for the same monitor id. The core already replaces a monitor on a second `monitor_discovered`, and `supported` comes from the new payload. No core, C ABI or `api.md` change is needed.

- The retry makes five attempts. The gaps between attempts are 2, 5, 10, 30 and 60 seconds, so the attempts land at about 2, 7, 17, 47 and 107 seconds after the failed read. Then the shell stops and waits for the next display event.
- A monitor stays in the retry set while its initial brightness read is incomplete. This includes a read that failed because no IOAV service was found yet.
- The attempt budget resets when no monitor has an incomplete read, and when a display event (screen change, wake or popup Refresh) starts a pass. A retry started by the timer does not reset it.
- On success the shell logs `brightness_recovered` and submits `monitor_discovered` with the new reading. The core replaces the monitor, and the slider appears without a restart.
- Each step is logged: `brightness_recovery_pending` when a monitor enters the set, `brightness_recovery_attempt` for each pass, `brightness_recovered` on success and `brightness_recovery_gave_up` when the budget is spent.
- Implemented on macOS in `MacDDCController` with the schedule in `BrightnessRecoveryPolicy`. Windows is pending: the owner scoped this fix to macOS on 2026-10-30, and its steps are in the handoff section of the bug plan.

## Alternatives Considered

- **The core issues brightness reads for unsupported monitors.** Rejected. It would change the meaning of `supported`, which the controls contract uses to decide whether a monitor has brightness control, and it would move device reads into the core's reconcile loop.
- **Unbounded polling.** Rejected. A monitor without DDC support would receive DDC traffic for as long as it stayed connected, which costs CPU and bus traffic, and the project asks for minimal use of both.
- **Relying only on display events.** Rejected. It is what failed on 2026-10-30: a monitor that was not ready at the few events that occurred never recovered.

## Consequences

- A monitor that answers DDC a few seconds late gets its brightness slider without a restart, if it answers within about 107 seconds of discovery.
- A monitor that never answers costs five read passes after each display event that starts a budget. Each pass is one brightness read with the usual DDC attempts.
- A monitor that answers after the budget is spent stays unsupported until the next display event or a restart. The schedule bounds the wait; it does not guarantee recovery.
- Windows still has no re-read until the deferred task lands, so a late monitor there keeps the old behavior.
- The new log lines show, for the next failure, whether the IOAV service was missing, how many attempts ran and how they ended.
- Windows (2026-12-08): implemented. `BrightnessRecoveryPolicy` uses the same 2, 5, 10, 30 and 60 s schedule. `BrightnessRecoveryController` (`native/windows/Platform/`, UI-free) owns the policy, the generation, the armed state and the gave-up flag; the host supplies the one-shot timer, the refresh, the pending check and the log through callbacks. It arms each attempt from a refresh-done callback that `DdcController` raises at the end of every refresh pass, so each delay is measured from the end of the previous attempt, not from its start. `DdcController` flags a monitor whose initial brightness read failed and re-reads it on each refresh. The budget starts again on a topology change, on resume, on start and on the popup Refresh; a timer tick never resets it. The log names are split between `AppController` and `DdcController`: `DdcController` writes `brightness_recovered`, and the attempt and gave-up lines come from the controller's log callback, which `AppController` supplies. Windows does not write `brightness_recovery_pending`. A monitor whose DDC port is null at discovery is not flagged and is not retried, which is a known gap. The Windows statements above (Windows pending in the Decision, and no re-read on Windows) are superseded. The Windows hand check is pending.

## Non-Obvious Constraints

- The timer path must not reset the budget. Only a display event starts a fresh budget. If the timer reset it, the schedule would never end.
- A monitor whose IOAV service was missing at discovery is retried too, because a later pass can find the service. Its `brightness_recovery_pending` line records `service=missing` in that case.
- While brightness is unsupported, the core does not dim the monitor. The baseline read at recovery is therefore the user's own level, not a level left by a dim.

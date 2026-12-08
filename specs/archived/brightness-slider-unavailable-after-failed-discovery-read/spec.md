# Bug: Brightness slider replaced by "unavailable" after a monitor is discovered while its DDC is not ready

## Scope

The owner scoped this change to macOS on 2026-10-30 (AGENTS.md allows this when the owner scopes a task explicitly). Everything that belongs to Windows is marked **[WINDOWS, DEFERRED]** below and collected in the section "Windows handoff (deferred)" at the end, to be implemented later on a Windows PC. Do not implement, build or test those parts on this Mac. The release that ships the macOS fix must say in the CHANGELOG that Windows is pending.

## Bug Description

On 2026-10-30 the user arrived at work and connected the MacBook to a different external monitor. The monitor card showed "Brilho indisponível" (en-US "Brightness unavailable") instead of the brightness slider, and the app did not control the monitor until it was restarted. After the restart the same monitor was read at 40/100 and presence dim, lock and restore all worked.

Expected: a monitor that answers DDC a few seconds late (right after wake, hotplug or a dock/KVM switch) gets its brightness slider and protection as soon as it answers, without a restart. Actual: a single failed read at discovery marks brightness as unsupported until the monitor is unplugged or the app restarts.

The user's log (macOS unified log, subsystem `com.telaviva.oled`, process 81337) shows the sequence:

```
12:58:08 display_wake
12:58:13 discovery_added monitor=id-1f95d8b1 brightness=read_failed
12:58:13 monitor_discovered monitor=id-1f95d8b1 raw=none baseline=none
12:58:21 display_state monitor=id-1f95d8b1 state=awake
         (no further brightness, ddc or presence line for this monitor until the process exited)
13:00:58 app_start version=0.1.5 (restart)
13:00:58 discovery_added monitor=id-1f95d8b1 brightness=40/100
```

There is no `attempt_failed` or `service_marked_stale` line all day: the app never tried to control the monitor, so the existing recovery for failed DDC attempts never ran.

## Problem Statement

The initial brightness read happens once, when a monitor id is first seen. If it fails, the shell tells the core `brightness: {supported: false}` and the core treats the monitor as having no brightness control. Nothing later re-reads it on a schedule, and the recovery that does exist is only reachable through display events, so a monitor that is still not ready at those events stays unsupported.

## Solution Statement

Retry the initial read for a bounded time, in both shells, and resubmit `monitor_discovered` for the same id when the read succeeds, which is the contract the core already supports (a second `monitor_discovered` replaces the monitor and `supported` comes from the new payload; covered by `crates/telaviva-core/tests/wake_rediscovery_contract.rs`, test `dim_survives_an_unsupported_rediscovery_and_is_restored_by_a_later_supported_one`).

- A small, testable policy type holds the retry schedule: attempts after 2, 5, 10, 30 and 60 seconds, then stop (about 107 s total). The counter resets when the set of monitors with an incomplete read becomes empty and when a display event (screen change, wake, popup Refresh) triggers a pass, so a later event always gets a fresh budget.
- macOS: while any monitor is in `incompleteBrightnessAtDiscovery`, schedule one `discoverDisplays(recoverInitialBrightness: true)` pass on the DDC queue per the policy. Also put a monitor in that set when the read failed because no IOAV service was found yet (today only `service != nil` qualifies), since a later pass can pick the service up.
- **[WINDOWS, DEFERRED]** Windows: remember per monitor that the initial brightness read failed, re-read known monitors with that flag on every `refresh()`, and have the host call `refresh()` on the same schedule while any monitor is pending. The re-read resubmits `monitor_discovered`. Details in the Windows handoff section.
- Log each attempt and the outcome in both shells, so the next failure is diagnosable.

No change to the core, the C ABI, `api.md` or the UI strings.

## Steps to Reproduce

Hardware (matches the report):

1. MacBook (Apple Silicon) with the lid closed and a DDC-capable external monitor A connected, TelaViva OLED running.
2. Disconnect monitor A, let the Mac sleep, connect a different monitor B (through a dock or KVM, as at the office) and wake the Mac.
3. Open the popup. Monitor B's card shows "Brilho indisponível" and no slider. The Refresh button may not help while B still does not answer DDC.
4. Quit and reopen the app: the slider appears.
5. Check the log: `/usr/bin/log show --last 30m --style compact --predicate 'subsystem == "com.telaviva.oled"' --info --debug | grep -E "discovery_added|monitor_discovered"` shows `brightness=read_failed` for B and no later line for it.

The timing depends on the monitor, so also reproduce deterministically in tests (see Step by Step Tasks): a fake DDC port whose brightness read fails for the first N reads and then succeeds.

## Root Cause Analysis

1. `native/macos/TelaViva/MacDDCController.swift:278-299`: `discoverDisplays` reads brightness (0x10) and volume (0x62) only when `previous[key] == nil`, through `readVCP`, which is one operation of up to 3 attempts (0.2 s and 1.0 s backoff, `DDCTransaction.swift`). On `nil` it submits `monitor_discovered` with `featureJSON(nil)`, which is `{"supported": false, "min": 0, "max": 100}`.
2. The core stores that as `supported = false`, status `unsupported`. `supported` is assigned only when a monitor is built from a `monitor_discovered` payload (`crates/telaviva-core/src/core.rs`, `feature()`, lines 2174-2215). `monitor_observed`, a successful `read_brightness` result and `monitor_display_state` never change it, and `reconcile_all` skips monitors with `!brightness.supported` (`core.rs:1490`), so the core never issues a read that could repair it.
3. `native/macos/TelaViva/MonitorPopup.swift:157` renders the slider only when `value.supported`, `value.value != nil` and `monitor.generation != nil`; otherwise line 181 renders `"\(title) \(unavailable)"`.
4. The only path back is a second `monitor_discovered`, which macOS sends only from the recovery block in `refreshDisplayStatesOnQueue` (`MacDDCController.swift:324-344`). That block runs only when all hold: the pass was started with `recoverInitialBrightness: true` (screen change, screens-did-wake, popup Refresh), the display is awake, the key is in `incompleteBrightnessAtDiscovery`, and a fresh read succeeds. There is no timer anywhere in `MacDDCController.swift`. If the monitor is still not answering at those few events, the key stays unsupported until another event happens.
5. `MacDDCController.swift:283`: the key enters `incompleteBrightnessAtDiscovery` only `if brightness == nil, transport.service != nil`. If the IOAV service had not been found yet at discovery, the key is never recorded and no recovery can ever run for it. The log cannot tell which of the two cases happened on 2026-10-30, and the fix covers both.
6. **[WINDOWS, DEFERRED]** Windows has the same shape with no recovery at all. `native/windows/Platform/DdcController.cpp` `refreshOnExecutor()` (lines 153-240) reads brightness and volume only for `diff.added` entries (lines 221-237), stores the record, logs `discovery_added ... brightness=read_failed` and submits `monitor_discovered` with `supported: false`. `diffCatalogs` (`DisplayCatalog.cpp:312-356`) never reports a monitor that stays listed as added, and `reopenKnownPorts` replaces ports without reading (its comment says nothing is read). The only way back is unplug and replug, as `specs/archived/laptop-display-protection-and-auto-brightness/windows-handoff.md:415` records, and ADR 0043 lists "re-read of a monitor discovered with brightness unsupported" (7.6 d) as not implemented because it was undecided. This plan decides it.

Why previous fixes did not cover it: `ddc-stale-handle-after-monitor-connect` and `brightness-stays-at-zero-after-slow-monitor-wake` handle failures of an operation on a monitor the core already knows as supported. This bug is a monitor that never became supported.

## Relevant Files

- `native/macos/TelaViva/MacDDCController.swift`: `discoverDisplays` (insert into the incomplete set also when the service is nil; schedule the retry pass at the end), `refreshDisplayStatesOnQueue` (recovery block, log lines), a `recoveryTimerPending` flag and the policy instance. No timer exists today.
- `native/macos/TelaViva/DiagnosticLog.swift`: `DiagnosticLog.ddc` is used for the new lines; check whether the helper needs no change.
- `native/macos/TelaViva/MonitorPopup.swift`: read-only. The slider/label branch at lines 157 and 181 stays as is.
- **[WINDOWS, DEFERRED]** `native/windows/Platform/DdcController.cpp`, `DdcController.h`, `native/windows/TelaViva/Host/AppController.cpp` and `native/windows/Tests/ddc_controller.cpp`: see the Windows handoff section.
- `crates/telaviva-core/src/core.rs` and `tests/wake_rediscovery_contract.rs`: read-only; they confirm a second `monitor_discovered` replaces an unsupported monitor. No core change.
- `adr/0043-windows-laptop-display-parity.md` (line 25) and `specs/archived/windows-laptop-parity/plan.md`: the "undecided" note for Windows; point it to ADR 0044 and leave it marked as pending on Windows.
- `CHANGELOG.md`: bullet under Unreleased (macOS only; Windows pending).
- `ARCHITECTURE.md` (discovery and retry paragraph near line 54 and line 321): one sentence for the bounded retry.
- `.github/workflows/macos.yml` (lines 16-57): add the new test script to the list.

### New Files

- `native/macos/TelaViva/BrightnessRecoveryPolicy.swift`: pure value type with the schedule and the attempt counter, no AppKit/IOKit, so a test executable can compile it alone.
- `native/macos/Tests/BrightnessRecoveryPolicyTests.swift` and `tools/tests/test-brightness-recovery.sh`: Swift tests in the repository's `static main()` + `expect` style, modelled on `tools/tests/test-ddc-transaction.sh`.
- **[WINDOWS, DEFERRED]** `native/windows/Platform/BrightnessRecoveryPolicy.h` and `native/windows/Tests/brightness_recovery_policy.cpp`: see the Windows handoff section.
- `adr/0044-retry-failed-initial-brightness-read.md`: the decision, in the format of the existing ADRs.

## Step by Step Tasks

Implementation edits go to Haiku agents with an exact before/after briefing, per the repository rules. Comments in English, strings and log lines in English. The orchestrator verifies, builds and runs the tests. Both platforms ship in the same change (AGENTS.md); Windows cannot be built or run on the Mac, so it is verified on a Windows machine or in CI.

### [x] 1. macOS: the retry policy and its tests (foundation)

Create `BrightnessRecoveryPolicy.swift`:

```swift
/// Bounded retry schedule for a monitor whose initial brightness read failed.
struct BrightnessRecoveryPolicy {
    static let delays: [TimeInterval] = [2, 5, 10, 30, 60]
    private(set) var attempt = 0
    /// Delay before the next attempt, or nil when the budget is spent.
    mutating func nextDelay() -> TimeInterval? {
        guard attempt < Self.delays.count else { return nil }
        defer { attempt += 1 }
        return Self.delays[attempt]
    }
    mutating func reset() { attempt = 0 }
}
```

Create `BrightnessRecoveryPolicyTests.swift` and `tools/tests/test-brightness-recovery.sh` (compile the policy and the test with `swiftc` like the other scripts). Tests: `delaysFollowTheSchedule` (five delays in order, then nil), `resetRestoresTheBudget`, `exhaustedPolicyStaysExhausted`. Add the script to `.github/workflows/macos.yml`.

### [x] 2. macOS: schedule the retry and widen the incomplete set

In `MacDDCController.swift`:

- Add `private var brightnessRecovery = BrightnessRecoveryPolicy()` and `private var recoveryTimerPending = false`.
- `discoverDisplays`, line 283: change the condition to `if brightness == nil` so a nil service also enters `incompleteBrightnessAtDiscovery`. Log `brightness_recovery_pending monitor=<short id> service=<present|missing>` when inserting.
- Add `scheduleBrightnessRecoveryIfNeeded()`, called at the end of `discoverDisplays` (after `publishHardwareKeyDisplays()`): if `incompleteBrightnessAtDiscovery` is empty, `brightnessRecovery.reset()` and return; if `recoveryTimerPending` or `stopped`, return; otherwise take `nextDelay()`. When it returns nil, log `brightness_recovery_gave_up monitors=<n>` once and return. Else set `recoveryTimerPending = true` and `queue.asyncAfter(deadline: .now() + delay) { ... }` which clears the flag, returns if `stopped`, logs `brightness_recovery_attempt n=<attempt> after=<delay>s`, and calls `discoverDisplays(recoverInitialBrightness: true)`.
- In the recovery block of `refreshDisplayStatesOnQueue` (line 327), after a successful read, log `brightness_recovered monitor=<short id> brightness=<summary>`.
- Event-driven entry points (`enumerate()` at line 170 and `refreshDisplayStates()` at line 320) call `brightnessRecovery.reset()` before `discoverDisplays(recoverInitialBrightness: true)`, so a screen change, wake or popup Refresh starts a fresh budget. The timer path must not reset it.
- Do not touch `markServiceStale`, `runAttempt` or the stale-service logic.

### [ ] 3. [WINDOWS, DEFERRED] Not done here (owner scoped this change to macOS)

Skipped on this Mac by the owner's decision. The full Windows task list is in "Windows handoff (deferred)" at the end of this file.

### [x] 4. Tests that prove the core contract the fix relies on

No core change, but add one Rust test to `crates/telaviva-core/tests/wake_rediscovery_contract.rs` (or `core_contract.rs`) named `unsupported_brightness_becomes_supported_after_second_discovery_and_exposes_the_slider_state`: submit `monitor_discovered` with `brightness.supported=false`, assert the snapshot has `supported:false` and status `unsupported`; submit `monitor_discovered` for the same id with `supported:true, raw 40`; assert `supported:true`, `normalized` set and a new `generation`. This pins the contract both shells depend on. Skip it if the existing test at line 217 already asserts the snapshot fields; read it first.

### [x] 5. Documentation

- `adr/0044-retry-failed-initial-brightness-read.md`: Status Accepted, date, Context (the 2026-10-30 log and the Windows gap), Decision (shell-side bounded retry, schedule 2/5/10/30/60 s, resubmit `monitor_discovered`, budget reset on display events; implemented on macOS, Windows pending by the owner's scoping), Alternatives Considered (let the core issue reads for unsupported monitors: rejected, it would change the meaning of `supported` and the controls contract; unbounded polling: rejected for CPU and DDC bus traffic; relying only on display events: rejected, it is what failed), Consequences (include "Windows still has no re-read until the deferred task lands"), Non-Obvious Constraints (a monitor with no DDC at all costs five cheap passes per event).
- `adr/0043-windows-laptop-display-parity.md` line 25: add a pointer to ADR 0044 saying item 7.6 d is decided and implemented on macOS only, pending on Windows. Do not edit the archived plan; the Windows handoff section covers that update.
- `ARCHITECTURE.md`: one sentence in the discovery/retry paragraph, stating that Windows is pending.
- `CHANGELOG.md`: under Unreleased, "Fixed (macOS): the brightness slider no longer stays unavailable when a monitor was not answering DDC at discovery; the app retries for about two minutes. Windows is pending."

### [x] 6. Run the Validation Commands

Run everything below and confirm zero regressions before reporting.

Implementation notes (macOS, 2026-10-30; the plan changed in these ways):

- `packaging/macos/build-app.sh` (line 46) lists the Swift sources explicitly, so `BrightnessRecoveryPolicy.swift` was added there; the first `build-macos.sh` run failed without it.
- Step 2 gained one line not in the original plan: `incompleteBrightnessAtDiscovery.formIntersection(next.keys)` in `discoverDisplays`, so a monitor that was unplugged during the retry window is not retried and does not log a spurious `brightness_recovery_gave_up`.
- `brightness_recovery_attempt n=` is 1-based (the policy increments before returning); the validation line above uses `n=1`.
- `native/macos/TelaViva.xcodeproj/project.pbxproj` was not updated: it is already stale (it lacks `LockCoordinator.swift` and `SessionLocker.swift`), so the file was not added there. If the Xcode project is revived, add `BrightnessRecoveryPolicy.swift` with the others.
- ARCHITECTURE.md's ADR index ended at ADR-0034; only ADR-0044 was appended, 0035 to 0043 are still missing from the index.
- Verified on this Mac: `test-brightness-recovery.sh`, `test-ddc-transaction.sh`, `test-core-bridge.sh`, `test-controls-bridge.sh`, `cargo fmt --check`, `cargo clippy -D warnings`, `cargo test --workspace` (614 passed, 0 failed, with the bundled-runtime test skipped) and `scripts/build-macos.sh`. Not verified: macOS hardware reproduction (the steps in the Validation Commands), and everything Windows.

## Validation Commands

Before the fix, reproduce at the unit level: the new `test-brightness-recovery.sh` does not build (the policy does not exist yet). On macOS, before the fix, with a stuck monitor, the log shows `brightness=read_failed` and no later line. Windows validation is in the Windows handoff section.

After the fix:

- `sh tools/tests/test-brightness-recovery.sh`
- `sh tools/tests/test-ddc-transaction.sh`
- `cargo build --release --target aarch64-apple-darwin -p telaviva-core && sh tools/tests/test-controls-bridge.sh && sh tools/tests/test-core-bridge.sh`
- `cargo fmt --all -- --check`
- `cargo test --workspace --all-targets --locked -- --skip bundled_runtime_executes_pinned_model_on_cpu`
- `cargo clippy --workspace --all-targets --locked -- -D warnings`
- `cargo test -p telaviva-core --test wake_rediscovery_contract`
- `./scripts/build-macos.sh` builds.
- macOS hardware: repeat the reproduction steps. Expected log: `discovery_added ... brightness=read_failed`, then `brightness_recovery_attempt n=1 after=2.0s` and further attempts until `brightness_recovered ...` followed by a `monitor_discovered` line with a raw value; the slider appears without a restart. Check with `log show --last 10m --style compact --predicate 'subsystem == "com.telaviva.oled"' --info --debug | grep brightness_recovery`.
- Negative check: a monitor that never answers produces exactly five `brightness_recovery_attempt` lines and one `brightness_recovery_gave_up`, then no further passes until a display event.

## Notes

- Scope: this plan fixes the slider staying unavailable after a failed initial read. Two related risks seen in the code review are not fixed here, because neither is shown to cause this report: (a) `discoverDisplays` returns early without clearing `displays` when `CGGetOnlineDisplayList` reports zero displays (`MacDDCController.swift:190-193`), so the same monitor returning on the same port is not rediscovered until a restart (not reproduced); (b) the monitor id includes the IORegistry location, so a port change or a location change after wake creates a new id and loses the per-display settings. Open separate bugs if they show up.
- The user's log does not say whether the IOAV service was missing or the read just failed. Step 2 covers both; the new `brightness_recovery_pending ... service=` line will tell next time. Debug-level camera lines are not persisted by macOS, so for a future incident run `log stream --predicate 'process == "TelaViva"' --level debug` during the swap.
- Dim race: while brightness is unsupported the core does not dim the monitor, so the baseline read at recovery is the user's own level. The existing recovery block already resets `connectionGenerations` and resubmits `monitor_discovered`; this plan does not change that.
- The popup Refresh button already reaches the macOS recovery (`enumerate()` passes `recoverInitialBrightness: true`) when the key is in the incomplete set. After this change it also covers the nil-service case.
- The Windows UI disables the slider with a reason instead of hiding it, so the visible symptom differs from macOS; the cause and the fix are the same. The user's report matches macOS (hidden slider with "indisponível"). Windows details are in the handoff section.
- No new dependency. No wire or `api.md` change: `monitor_discovered` is the existing message.

## Windows handoff (deferred)

To implement later on a Windows PC, in its own change. Nothing here is done, built or tested yet. Preconditions: the macOS change is merged (it defines the policy, the schedule and the log names, which Windows must match) and ADR 0044 exists. The comments in the code are in English, strings in en-US and pt-BR (no new strings are expected), and `monitor_discovered` is the existing core message, so no core or wire change.

### Windows task: the same policy, the flag and the re-read


- Create `native/windows/Platform/BrightnessRecoveryPolicy.h` with the same schedule (`std::array<std::chrono::seconds,5>{2,5,10,30,60}`), `nextDelay()` returning `std::optional<std::chrono::seconds>`, and `reset()`.
- `DdcController.cpp`: add `bool brightnessReadFailed = false;` to `MonitorRecord`. In the `diff.added` loop, set it when `!record.ambiguous`, the port is non-null and the brightness channel is unsupported after `readFeature`. Keep the `discovery_added` notice and the submission unchanged.
- In `refreshOnExecutor()`, after `reopenKnownPorts`, for each known record with the flag, a non-null port and not ambiguous: re-read brightness and volume with `readFeature`. On success clear the flag, write the notice `brightness_recovered monitor=<short id> brightness=<summary>`, and `submit(buildMonitorDiscovered(info))` with the fresh channels. On failure keep the flag. Check how `recordSnapshot` and the generation are handled for a second `monitor_discovered` of a known id, and keep it consistent with the diff path.
- Add `bool hasPendingBrightnessRecovery() const` (thread-safe the same way the other accessors are) to `DdcController.h`.
- `AppController.cpp`: after each `ddc->refresh()` completes, if `hasPendingBrightnessRecovery()` is true and no timer is pending, take `nextDelay()` and schedule another `ddc->refresh()` on the existing dispatcher mechanism; log `brightness_recovery_attempt` and `brightness_recovery_gave_up`. Reset the policy on `onTopologyChanged`, `onResume` and the popup Refresh. Use the timer facility the host already uses; add no new thread.
- Windows regression tests in `native/windows/Tests/ddc_controller.cpp` (use the fake channel with `readable` toggled):
  - `ddc_controller_rereads_failed_brightness_on_next_refresh`: first refresh with brightness unreadable sends `monitor_discovered` with `supported:false`; make it readable; second refresh sends a second `monitor_discovered` with `supported:true`.
  - `ddc_controller_does_not_reread_brightness_that_was_read`: a monitor discovered with brightness readable sends nothing on the next refresh (keeps the existing `second_refresh_with_same_catalog_sends_nothing` behavior).
  - `ddc_controller_pending_flag_clears_after_recovery_and_stays_while_failing`: `hasPendingBrightnessRecovery()` is true while reads fail and false after one succeeds.
  - `ddc_controller_ambiguous_monitor_is_not_reread`.
  - A policy test file `native/windows/Tests/brightness_recovery_policy.cpp` registered in the Tests project: five delays, then nullopt, reset restores.

### Windows validation

- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-windows.ps1` (builds and runs `tests.exe`).
- `native\windows\build\x64\Release\tests.exe ddc_controller` and `tests.exe brightness_recovery`.
- Before the fix the new re-read test must fail; after it, all pass with no regression (ADR 0032 recorded 625 passing tests on 2026-10-18 as a reference, not a target).
- Hardware: a monitor that answers DDC late after resume or hotplug ends up with the brightness slider enabled without restarting, and the log (`discovery_added` ... `read_failed`, then `brightness_recovered`) shows the sequence. A monitor that never answers produces five attempts and one `brightness_recovery_gave_up`.

### Windows documentation

- Update `CHANGELOG.md` (remove the "Windows pending" remark), the pointer in `adr/0043-windows-laptop-display-parity.md` item 7.6 d and in `specs/archived/windows-laptop-parity/plan.md`, and add a Windows consequence line to ADR 0044.

### Windows facts already gathered (read from the code on 2026-10-30, not run)

- Enumeration is DisplayConfig + GDI + EDID (`DisplayCatalog.cpp:257-308`, `387`); `diffCatalogs` keys on `(identity.id, identity.stable)` (`DisplayCatalog.cpp:312-356`), so a still-listed monitor is never "added" again.
- Reads go through `DdcTransaction::readWithRetry` (`DdcTransaction.cpp:47-67`), 3 attempts with 200 ms then 1000 ms (`DdcTimingProfile.h:14-15`); `Unsupported` and `Disconnected` fail fast. `Dxva2PortProvider::open` returns nullptr when `hmonitor == 0` or no physical monitor is returned (`Dxva2PortProvider.cpp:46-68`).
- `refresh()` callers: `AppController::start()` (`AppController.cpp:1564-1571`), debounced `WM_DISPLAYCHANGE` and monitor `WM_DEVICECHANGE` through `onTopologyChanged` (`SessionEvents.cpp:173-180`, wired at `AppController.cpp:1320-1323`), `PBT_APMRESUMEAUTOMATIC` through `onResume` (`AppController.cpp:1299-1301`), and the popup Refresh button (`PopupWindow.xaml.cpp:153-157` to `AppController.cpp:1708-1711`). `DdcController` has no scheduler (`DdcController.h:47-48`).
- The core never reads a `supported:false` monitor (`core.rs:1490`, `1961`), so Windows has no core-driven recovery either.
- UI: the Windows slider is disabled, not hidden, with the reason "Brightness is not available on this monitor" (`MonitorCard.xaml.cpp:99-117`, `AppController.cpp:340-354`, `431-434`; strings `flyout.reason.brightness_unavailable` in `Strings/en-US` and `pt-BR` `Resources.resw`). No UI change is needed.
- Existing tests: `ddc_controller.cpp:327` covers a failed volume read only; no test covers a transient brightness read failure at discovery. A quirk to keep in mind: `queryPaths` failing on resume empties the catalog, which removes and re-adds monitors and would re-read them incidentally (`specs/archived/brightness-stays-at-zero-after-slow-monitor-wake/spec.md:94`).

# Tasks: Code review — keep-awake-camera-retention

**Branch**: main (uncommitted changes) **Context**: `specs/archived/keep-awake-never-detects-with-camera-always-on-off/spec.md` **Target**: working tree, 10 files **Base**: main @ f40cf5a **Head**: f40cf5a plus uncommitted changes **Reviewed**: 2026-12-26 **Status**: Fixed ✅ (main live check passed on 2026-12-26; real Windows build pending)

## Summary

Verdict: **ship after fixes**. The change does what the plan asks, on both platforms, and no Critical or High problem was found. One Medium side effect must be fixed: under keep awake, a dark frame while the display is dimmed now delays detection by about 5 s. The rest is documentation made inaccurate by the change, and missing tests.

| Severity | Count |
|---|---|
| Critical | 0 |
| High | 0 |
| Medium | 1 |
| Low | 6 |
| Info | 2 |

Counts are after merging duplicates: F-A04 and F-C01 are the same problem.

Requirement fit:

| Criterion | Status | file:line |
|---|---|---|
| 1. The core retains `continuous_monitoring` whatever `always_on` is | Met | `crates/telaviva-core/src/camera_lifecycle.rs:165`, `:212`, `:509` |
| 2. The session still stops on suspension, disable, camera or sensor change, and `single_frame` | Met | `crates/telaviva-core/src/camera_lifecycle.rs:206`, `:221` |
| 3. The Windows driver holds the session without always-on | Met | `native/windows/Platform/CameraLifecycleDriver.cpp:448` |
| 4. A dark monitoring frame starts one settle per acquisition, as part of the same check | Met | `native/macos/TelaViva/PresenceCamera.swift:548`, `native/windows/Platform/CameraLifecycleDriver.cpp:361` |
| 5. `continuous_return` is unchanged | Met | `native/macos/TelaViva/PresenceCamera.swift:548`, `native/windows/Platform/CameraLifecycleDriver.cpp:362` |
| 6. No ABI or schema change | Met | `crates/telaviva-core/src/camera_lifecycle.rs:373` |
| 7. Regression tests on the three layers | Met | `crates/telaviva-core/tests/camera_lifecycle_contract.rs:620`, `native/macos/Tests/CameraLifecycleBridgeTests.swift:70`, `native/windows/Tests/camera_lifecycle_driver.cpp:560` |
| 8. Documentation and changelog | Met | `api.md:105`, `adr/0003-camera-lifecycle-and-display-suspension.md:131`, `CHANGELOG.md:5` |

Not completed: no diagnostic source covers the Swift and C++ files, the real Windows build was not run, and the live check on the Mac was not run.

## Phase 1: Medium ✅

- [x] T001 [Medium] Limit the dark settle to a camera that has just opened, in `crates/telaviva-core/src/camera_lifecycle.rs`.
  - Problem: under keep awake, a dark frame on a warm camera also starts the 5 s settle. While the display is dimmed, detection is blind for that time and the display stays dimmed.
  - Why (trace): the snapshot tests keep awake before the dimmed case (`crates/telaviva-core/src/core.rs:2254`), so dimmed return checks use `continuous_monitoring`, and the shells let that mode settle. `begin_dark_settle` grants the allowance hours after a bright start, and `cancel_deadlines` renews it on a warm camera. Users with the default `always_on_camera` are affected too.
  - Fix direction: count the frames assessed since `begin_acquisition` and refuse the settle once a second one has been assessed. A settle cut short by a policy change may start again. `single_frame` keeps its behavior, because each sample opens a session.
  - Verify: `cargo test -p telaviva-core --locked --test camera_lifecycle_contract`, T006 and T007.

**Checkpoint**: ✋ Run the lifecycle tests, format and clippy.

## Phase 2: Low and conventions ✅

- [x] T002 [Low] Correct the settle wording in code comments: `native/windows/Platform/CameraLifecycleDriver.cpp:746`, `native/windows/Platform/CameraLifecycleDriver.h:95`, `native/macos/TelaViva/PresenceCamera.swift:22` and `:546`, and the comments in `crates/telaviva-core/src/camera_lifecycle.rs`.
  - Problem: they say "once per sample", which is false in a retained session.
  - Why (trace): the allowance is tied to `begin_acquisition`, which a retained session runs once for many samples.
  - Fix direction: say that only a camera that has just opened gets a settle, once per opening.
  - Verify: `grep -rn "per sample" crates/telaviva-core/src native`.
- [x] T003 [P] [Low] Add the `**Feature:**` line to the 2026-12-26 amendment and state the rule of T001, in `adr/0003-camera-lifecycle-and-display-suspension.md:131`.
  - Problem: every other amendment that links a plan or spec names the feature first, and the settle rule changes with T001.
  - Why (trace): lines 41, 69, 102 and 126 precede their links.
  - Fix direction: add the line and update the settle decision and its consequence.
  - Verify: read the amendment against the core code.

**Checkpoint**: ✋ Build on macOS and run the Windows driver tests.

## Phase 3: Tests and docs ✅

- [x] T004 [P] [Low] Update `ARCHITECTURE.md:124`, `:219` and `:233`.
  - Problem: they say that continuous modes report low light immediately, that the settle serves single-frame mode only, and that a retained session means always-on or return checks.
  - Why (trace): `AGENTS.md` names this file as the current design.
  - Fix direction: add monitoring and keep awake, and link the amendment.
  - Verify: `grep -n "insufficient-light frame immediately" ARCHITECTURE.md`.
- [x] T005 [P] [Low] Update `api.md:95` and `:105`, and `docs/user-guide.md:89` and `:121`.
  - Problem: `api.md` says "once per sample". The guide says that with **Keep camera on** off each check uses a one-frame session, which is not true while keep awake is on, including for the infrared sensor and its illuminator.
  - Why (trace): `keepSessionOpen()` is true in `continuous_monitoring` (`native/windows/Platform/CameraLifecycleDriver.cpp:448`).
  - Fix direction: state the rule of T001 and the keep awake exception.
  - Verify: read lines 59, 89 and 121 of the guide together.
- [x] T006 [Low] Add core tests in `crates/telaviva-core/tests/camera_lifecycle_contract.rs` and `crates/telaviva-core/tests/keep_awake_presence.rs`.
  - Problem: long retained sessions are not covered.
  - Why (trace): the new tests stop at the first cold frame.
  - Fix direction: a warm camera gets no settle, even after a generation change; a settle cut short may start again; a sensor change stops a monitoring session without always-on; a dimmed display under keep awake keeps `continuous_monitoring` at the return cadence.
  - Verify: the warm-camera test fails without T001.
- [x] T007 [Low] Add driver tests in `native/windows/Tests/camera_lifecycle_driver.cpp`.
  - Problem: same gap in the driver.
  - Why (trace): no test delivers a dark frame after a good one in the same session, or changes the generation during a settle.
  - Fix direction: a dark frame in a warm session is reported at once with the camera open; a generation change during a settle keeps the camera open and reports only the new generation.
  - Verify: run the driver tests.

**Checkpoint**: ✋ Run the related tests only.

## Needs Verification

- **Live check on the Mac (F-A06).** `PresenceCamera.captureOutput` has no automated test, a gap ADR 0014 already accepts. Install the new build and follow "Live check on the affected Mac" in the plan.
- **Real Windows build.** Run `scripts/build-windows.ps1` on Windows or in CI.
- **Existing problem, outside this change (F-A08).** With keep awake and **Keep camera on** both off, the first check after dimming opens a cold camera in `continuous_return`. If its first frame is dark, the display may brighten right after dimming. ADR 0003 decides that return capture reports at once, so changing it is the owner's decision.

## Diagnostics Coverage

| Source | Status (ran, failed or skipped) | Notes |
|---|---|---|
| SonarLint | ran | Skipped all 7 code files: no supported language |
| TypeScript | skipped | No TypeScript or JavaScript in the change |
| IntelliJ | ran | No problems in the 2 Rust files; no plugin for Swift or C++ |

Files not covered by any source: `native/macos/TelaViva/PresenceCamera.swift`, `native/macos/Tests/CameraLifecycleBridgeTests.swift`, `native/windows/Platform/CameraLifecycleDriver.cpp`, `native/windows/Platform/CameraLifecycleDriver.h`, `native/windows/Tests/camera_lifecycle_driver.cpp`. They compiled, but that is not a lint result.

## Not Flagged

- Session transitions in the core: always-on toggles, suspension, camera and sensor changes behave as required.
- macOS timers during and after a settle: a stalled stream ends as `busy`, and stale tokens have no effect.
- Keep-awake lease and absence action: a settle cannot trigger the action early.
- Infrared failures still close the session.
- Security and performance: no new input, permission, dependency or extra inference.
- Windows: a snapshot that arrives during frame analysis can schedule a redundant check (F-A07). No wrong result follows.

## Dependencies & Execution Order

- T002, T003, T004 and T005 describe the rule that T001 sets.
- T006 and T007 depend on T001.

## Progress Tracking

| Phase | Tasks | Done |
|---|---|---|
| 1: Medium | 1 |1 |
| 2: Low and conventions | 2 |2 |
| 3: Tests and docs | 4 |4 |
| Total | 7 |7 |

## Fix Record

Applied on 2026-12-26, uncommitted. The summary table above keeps the counts as reviewed.

- T001: `begin_dark_settle` now refuses a camera that has already had a later frame assessed. The new warm-camera tests failed in the core and in the Windows driver before the change, and pass after it.
- T002 to T007: applied as described.
- Validation: format and clippy clean, 755 Rust tests, 31 of 31 macOS scripts, the macOS app builds, and 58 of 58 Windows driver tests in a lab on macOS.
- Not run: the items under Needs Verification.

---

_Generated by /ks-codereview._

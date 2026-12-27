# Tasks: Code review — feat-popup-transition

**Branch**: feat/popup-transition **Context**: popup transition plan and the Windows camera-light fix **Target**: uncommitted and untracked changes, 21 files **Base**: main @ 15c6bbc **Head**: 15c6bbc plus the working tree **Reviewed**: 2026-12-27 **Status**: Completed ✅

## Summary

Verdict: ship after fixes. The change does what the context asks. No Critical or High finding. One narrow race remains in the camera fix, and the code that guards it has no test.

All six tasks were applied on 2026-12-27. Release build with 1144 native tests, 0 failed; the 74 `lifecycle_driver_` tests passed 20 runs; removing either camera guard makes its test fail.

| Severity | Count |
|---|---|
| Critical | 0 |
| High | 0 |
| Medium | 1 |
| Low | 6 |
| Info | 1 |

Requirement fit:

| Criterion | Status | file:line |
|---|---|---|
| Windows: flyout fades in 150 ms and out 100 ms; no transition with Animation effects off | Met, hands-on not run | native/windows/TelaViva/PopupWindow.xaml.cpp:259 |
| macOS: popover animation off while Reduce Motion is on | Met, not built or run | native/macos/TelaViva/MenuBarController.swift:548 |
| Camera: opens never overlap and a close does not leave a stream on | Met, with the narrow window of T001 | native/windows/Platform/CameraLifecycleDriver.cpp:520 |

Not completed: nothing was built or run by the reviewers. No diagnostic source covers Swift or C++ here.

## Phase 1: Low and conventions ✅

- [x] T001 [Low] Restart the session when a late close ends a newer stream, in native/windows/Platform/CameraLifecycleDriver.cpp.
  - Problem: flush() checks `newestOpen_` and then calls close() as two steps.
  - Why (trace): a thread passes the check, is preempted, a timer thread opens a newer session, and the close then ends that stream. The camera stays closed until the 5 s watchdog reports busy. Not a leak.
  - Fix direction: after close(), if a newer open has started, stop that session and sample again at once. A lock around both steps would deadlock: close() waits for frame delivery, and delivery closes through flush().
  - Verify: a test that opens a newer stream from inside close() must fail before the fix.
- [x] T002 [Low] Rename the two `camera_driver_` tests to the `lifecycle_driver_` prefix in native/windows/Tests/camera_lifecycle_driver.cpp.
  - Problem: the file's other 70 tests use `lifecycle_driver_`.
  - Verify: no `TEST(camera_driver_` is left.

**Checkpoint**: ✋ Run the native tests.

## Phase 2: Tests and docs ✅

- [x] T003 [Medium] Add a test in native/windows/Tests/camera_lifecycle_driver.cpp for a close that a newer open has passed.
  - Problem: removing the `newestOpen_` guard in flush() fails no test.
  - Fix direction: run the newer open from a hook in FakeScheduler::cancel, which flush() calls before the guard. Assert the newer stream stays open.
  - Verify: the test fails with the guard removed.
- [x] T004 [Low] Replace the fixed 100 ms sleep in the overlap test with a handoff, in native/windows/Tests/camera_lifecycle_driver.cpp and Fakes.h.
  - Problem: a slow second thread makes the test pass without the fix, and it can touch the unguarded FakeScheduler while the main thread iterates it.
  - Verify: the test fails with the lock in openCamera removed.
- [x] T005 [Low] Record the macOS check of the camera fix in specs/popup-transition-validation.md.
  - Problem: AGENTS.md asks for both platforms, and nothing records why the fix is Windows only.
  - Why (trace): PresenceCamera.swift runs decisions and startRunning/stopRunning on one serial queue, and startCapture returns early while sampling.
- [x] T006 [Low] Add the untested flyout cases to the hands-on list in specs/popup-transition-validation.md.
  - Problem: the decisions in PopupWindow have no automated test; only the fade arithmetic does.
  - Fix direction: the plan accepts hands-on checks for the window, so list the missing case (the flyout loses activation while it is being shown).

**Checkpoint**: ✋ Run the native tests.

## Needs Verification

- macOS Reduce Motion wiring (MenuBarController.swift:218, :548, :551) has no automated test and was not compiled. It rests on macOS CI and on the hands-on check already listed.
- The replaced-session branch in MediaCaptureBackend::open is defensive and cannot be unit tested.

## Diagnostics Coverage

| Source | Status (ran, failed or skipped) | Notes |
|---|---|---|
| SonarLint | ran, analyzed nothing | no SonarLint language for Swift and C++ |
| TypeScript | ran, not applicable | no TypeScript files |
| IntelliJ | skipped | no IDE inspection tool in this session |

Files not covered by any source: all 15 source files.

## Not Flagged

- CHANGELOG entries split between Unreleased (macOS) and 0.1.9 (Windows): matches the owner's decision to ship 0.1.9 for Windows.
- Lock order in the camera driver, popup fade state machine and arithmetic, security, performance, docs.

## Progress Tracking

| Phase | Tasks | Done |
|---|---|---|
| 1: Low and conventions | 2 | 2 |
| 2: Tests and docs | 4 | 4 |
| Total | 6 | 6 |

---

_Generated by /ks-codereview. Next step: `/codeadvisor-dev:implement specs/archived/popup-transition/codereview.md`_

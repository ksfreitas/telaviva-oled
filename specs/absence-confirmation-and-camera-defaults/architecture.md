# Architecture: Stronger absence confirmation and new camera defaults

**Feature**: Absence confirmation and camera defaults **Date**: 2026-12-25 **Branch**: `feat/absence-confirmation-and-camera-defaults` **Specs**: [spec.md](spec.md), [contracts.md](contracts.md)

## Summary

The core replaces its per-screen count of two no-face checks with one confirmation state for the camera: after a face, three more checks, one per second, must also find nobody. It asks for a retained session (`continuous_return`) during the confirmation and the wait for the return. The camera lifecycle gets one new event, so the shells can keep a one-frame session open while the core decides. "Keep camera on" becomes off by default.

## Technical Context

**Language/Stack**: Rust core with a C ABI, Swift (AVFoundation) and C++/WinRT (MediaCapture) shells. **Key Dependencies**: no new ones. **Storage**: `settings.json`, schema 1, unchanged. **Testing**: `cargo test`, the Windows native tests (`scripts/build-windows.ps1`), and the macOS native tests, which need a Mac or the macOS CI. **Platform**: macOS and Windows; infrared on Windows only.

No external research was needed. The feature uses only parts already in the repository.

## Technical Decisions

### Decision 1: One confirmation state in the core, not one per screen

**What**: Replace `Monitor.misses` and `BuiltIn.misses` with one core field, `misses_since_face: Option<u8>`:

- `None`: there is no presence to lose. The next no-face check is an absence.
- `Some(0)`: the last valid result was a face.
- `Some(n)`, 1 to 3: `n` no-face checks since that face. The confirmation is running.

The no-face check that finds `Some(3)` confirms the absence. That is the fourth in a row: the first one plus the three of FR-005. It dims every protected awake screen at once.

**Why**: One camera answers one question for all screens. The per-screen counts existed to be reset with each screen's state, and D2 gives a simpler rule for those cases. `absence_confirmation_pending` and its eligibility checks go away.

**Alternatives Considered**: Raise the per-screen limit from 2 to 4. Rejected: "was there a face before?" is a camera fact, and FR-009 and FR-010 would need a second state anyway.

**Trade-offs**: A screen that wakes or connects during an absence dims at the next no-face check instead of the second one.

### Decision 2: What erases an earlier presence

**What**: `misses_since_face` returns to `None` when the absence is confirmed, on `insufficient_light`, on `unavailable`, when the selected camera changes, and whenever `reconcile_camera` finds the camera `disabled` or `suspended`. The last case covers launch, wake of all screens, battery pause, camera failure and the app's own lock or screensaver.

A new camera generation alone does **not** erase it.

**Why**: Saving any setting, plugging in the charger or connecting a monitor starts a new generation. None of them means the person left. If they erased the earlier presence, FR-009 would let a single bad check dim the screen right after a settings change.

**Alternatives Considered**: Reuse `last_presence`, which a new generation clears. Rejected for the reason above.

### Decision 3: During the confirmation, everything still reports presence

**What**: A no-face check during the confirmation leaves `last_presence` at `"present"`, does not invalidate the keep-awake evidence and does not touch the lock stage. It updates only the last face confidence, so "Last check" in Settings stays true. All effects run at the confirming check.

**Why**: FR-010, with no new snapshot field and no shell change to status, icon or keep awake.

**Trade-offs**: The keep-awake evidence lasts one check interval plus 15 s from the last face. The confirmation takes at most about 5 s, so it does not expire first.

### Decision 4: `capture_mode` states exactly when the camera stays open

**What**: The core publishes, in this order:

| Condition | `capture_mode` | `next_sample_in_ms` |
|---|---|---|
| Camera disabled or suspended | `stopped` | null |
| Face mode, confirmation running | `continuous_return` | 1000 |
| Face mode, a screen dimmed for absence | `continuous_return` | return interval |
| "Keep camera on" | `continuous_monitoring` | check interval |
| Anything else | `single_frame` | check interval |

The case that returned `continuous_monitoring` for "Keep awake" is removed. The 1 s resume sample and the light-only interval keep their current priority and values.

**Why**: That case is the cause of the gap in the spec. It hid `continuous_return` behind a mode that both shells close when "Keep camera on" is off. Removing it meets FR-013 and FR-017 in one place. It also gives "Keep awake" checks the 5 s dark settle, which exists only for `single_frame`. Today a dark first frame in that setup is reported at once as low light.

**Alternatives Considered**: Make both shells treat `continuous_monitoring` as retained. Rejected: it contradicts D4.

### Decision 5: The session is held while the core decides

**What**: A one-frame session closes as soon as its result is sent, before the core can answer with `continuous_return`. A new lifecycle event, `hold_session {now}`, bridges that gap:

1. After a no-face result that was submitted, from a session that would close, the shell sends `hold_session` and leaves the camera open.
2. While held, `frame` returns `discard_warmup`, so extra frames are not analysed. Both shells already drop such frames.
3. The next `reconcile` ends the hold. It retains the session if the new state keeps sessions open, and otherwise returns stop.
4. If no snapshot comes within 5 s, `frame` returns `assessment_expired`. The shells already close the camera and report it.

The retention rule in `reconcile` also changes: any eligible session on the same camera and sensor is retained when the new capture mode is `continuous_return`. Today it must already be in that mode.

**Why**: FR-014. The rule stays in the core, as [ADR 0014](../../adr/0014-camera-lifecycle-in-the-core.md) requires, and each shell adds one call.

**Alternatives Considered**:
- Keep every one-frame session open until the next snapshot. Rejected: it adds open time to every normal check.
- Make the first confirming check reopen the camera. Rejected: it is the close-and-open cycle the owner asked to remove.

**Trade-offs**: A snapshot produced before the core processed the result, but delivered after it, ends the hold early, and the camera reopens once. The window is a few milliseconds and the confirmation still completes.

### Decision 6: Frame rate of a session that becomes retained

**What**:
- **Windows**: open every session at the 2 fps software limit. The first frame always passes, so a one-frame check is not slower.
- **macOS**: apply the existing 2 fps cap once, when a one-frame session becomes retained.

**Why**: Without this, a session opened for one check would deliver frames at the camera's full rate for the whole absence. On macOS, capping every check would make the camera light flicker each time ([ADR 0003](../../adr/0003-camera-lifecycle-and-display-suspension.md)).

**Trade-offs**: On macOS the camera light may blink once when a confirmation starts, because changing the rate restarts the stream. The next check is a second away. This needs a look on hardware. It is an exception to the ADR 0003 rule that the rate never changes while a session runs.

### Decision 7: Defaults change in place, without migration

**What**: The default of `always_on_camera` becomes `false` in the core and in the fallbacks of both shells. `infrared_presence` stays `true` and its tests stay.

**Why**: D1. A saved value always wins, and the schema version does not change.

### Decision 8: Two diagnostic lines

**What**: The core logs `absence_check_started` at the first no-face check of a confirmation, and `absence_check_cancelled misses=N` when a face ends it. A confirmed absence keeps logging `presence_dim`.

**Why**: SC-007 is judged by use. Without these lines, a false absence that the confirmation prevented leaves no trace. They carry no image, score or identifier.

## Architecture Overview

**Before**: check without a face, camera closes, 0.5 s, camera opens, second check without a face, camera closes, screen dims, camera opens and stays (or keeps closing and opening with "Keep awake").

**After**: check without a face, camera held, core starts the confirmation, three checks one second apart on the same session, screen dims, same session waits for the return. A face at any point ends it, and the camera closes unless "Keep camera on" is on.

### Component Structure

**New Files/Modules:**
- `adr/0057-confirm-absence-on-one-camera-session.md` - decisions 1 to 6

**Modified Files:**
- `crates/telaviva-core/src/core.rs` - confirmation state, capture mode and cadence, diagnostics
- `crates/telaviva-core/src/builtin.rs` - drops `misses`
- `crates/telaviva-core/src/camera_lifecycle.rs` - `hold_session` and the retention rule
- `crates/telaviva-core/src/settings.rs` - default of `always_on_camera`
- `include/telaviva_core.h` - the event list in the comment
- `native/windows/Platform/CameraLifecycleDriver.cpp` and `.h` - hold after a no-face result, open rate
- `native/windows/Platform/JsonCodec.h`, `JsonCodec.cpp`, `SettingsModel.h` - default
- `native/macos/TelaViva/CameraLifecycle.swift` - `holdSession(now:)`
- `native/macos/TelaViva/PresenceCamera.swift` - hold, rate cap on promotion, default
- `native/macos/TelaViva/CoreBridge.swift`, `SettingsView.swift` - default
- Texts on both platforms, tests, and the documents listed in the plan

### Component Relationships

The core decides presence and publishes `capture_mode` and `next_sample_in_ms`. The camera lifecycle, also in the core, decides whether an open session survives a snapshot. The shells open and close the camera, analyse frames and report results. Only the `hold_session` call is new between them.

### Data Flow

**US-002, a turned head** ("Keep camera on" off):
1. The scheduled check opens the camera and finds no face. The shell reports `absent` and holds the session.
2. The core moves from `Some(0)` to `Some(1)`, keeps `presence: "present"`, and publishes `continuous_return` with 1000 ms.
3. `reconcile` retains the session. One second later the same session is checked and finds a face.
4. The core returns to `Some(0)` and publishes `single_frame`. `reconcile` returns stop and the camera closes.

**US-003, leaving and returning**: steps 1 to 3 repeat until the fourth no-face check. The core dims the screens and stays in `continuous_return` at the return interval. The first check with a face restores them and closes the camera.

## Implementation Approach

### User Story Mapping

**US-001: Camera closed between checks** - `settings.rs`, the shells' fallbacks, `core.rs` capture mode, UI texts. Tests: default and saved-value tests on each platform; capture mode for the four combinations of the two settings.

**US-002: Look again before deciding** - `core.rs`, `builtin.rs`. Tests: core tests for the fourth check, a face at each position, each event that erases or keeps the earlier presence, and keep awake and lock during the confirmation.

**US-003: Camera already open on return** - `camera_lifecycle.rs`, both shells. Tests: lifecycle contract tests; Windows driver tests that count `open` and `close` calls; macOS bridge tests. `PresenceCamera.swift` itself has no automated test (ADR 0014), so its wiring is checked by hand.

**US-004: Infrared by default** - no production change. Existing tests cover it; add a Windows driver test for the hold on an infrared session.

**US-005: Saved choices kept** - `settings.rs`. Tests: a file with `true` and a file with `false` load unchanged.

## Integration Points

- **C ABI**: no new function and no version change. `tv_camera_lifecycle_step` accepts one more event type.
- **Snapshot**: no new field. The meaning of `capture_mode`, `next_sample_in_ms` and `presence` during a confirmation is in [contracts.md](contracts.md).
- **Lock and screensaver**: the stage arms at the confirmed absence, as it already does at the dim. No change in `lock.rs`.
- **Infrared**: a failed infrared read still hands the check to color. A sensor change restarts the session, so the camera reopens once in that case.

## Technical Constraints

- The core reads no camera clock; the shell passes `now`.
- Checks never overlap: the next one is scheduled after the previous result. The confirmation therefore takes three one-second waits plus up to 0.5 s of frame wait and up to 10 % timer tolerance for each, about 3 to 5 s in total.
- "Waiting for the return" means that a screen is dimmed for absence. With "Keep awake" on and nothing to dim (protection off, or brightness below the threshold), a confirmed absence only releases "Keep awake", and normal closed-between-checks sampling continues. There is no brightness to restore, and the checks are 5 s or more apart.

## Risks & Mitigations

| Risk | Impact | Mitigation |
|---|---|---|
| One-frame checks cause "low light" events on some cameras (the reason for the 2026-10-22 default) | Protection pauses in low light on new installs | The 5 s dark settle now also covers "Keep awake"; the setting's text explains when to turn it on; hardware check |
| Single bad check with no earlier presence (D2) | One false dim after launch, wake, darkness or camera failure | Decision 2 limits it to those cases; the return check restores within about one return interval |
| macOS wiring not covered by automated tests | A held camera could stay open or close early | The rule lives in the tested lifecycle; the hold ends by itself after 5 s; manual checklist on a Mac |
| macOS work cannot be compiled on the Windows PC | Errors appear late | The macOS CI builds it; the plan marks it as pending until CI passes |
| Many core tests encode two checks | A wrong bulk edit could hide a regression | Named helpers for "leave" and "confirm" in the tests; review of each changed assertion |

## Open Questions

None.

## Next Steps

1. Review this architecture.
2. Follow [plan.md](plan.md) with `/codeadvisor-dev:implement`.

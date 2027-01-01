# Tasks: Code review — mqtt-sensor-sources

**Branch**: mqtt-sensor-sources **Context**: specs/archived/mqtt-sensor-sources/ (spec.md, architecture.md, contracts.md, plan.md) **Target**: branch mqtt-sensor-sources, 146 files **Base**: main @ 9a2123e **Head**: 9c547ff **Reviewed**: 2026-12-30 **Status**: Completed ✅

## Summary

Verdict: **ship after fixes**. The feature does what the spec asks; five requirements are only partly met (FR-007, FR-015, FR-027, FR-027a, FR-033). The one High item can lock the session again right after an unlock in the "camera and sensor" mode. No security problem was found in TLS validation, password storage, logging or parsing of untrusted MQTT input. Findings A08 and F-B02 share one task, and duplicated findings were merged.

| Severity | Count |
|---|---|
| Critical | 0 |
| High | 1 |
| Medium | 10 |
| Low | 24 |
| Info | 3 |

Requirement fit (other criteria are Met):

| Criterion | Status | file:line |
|---|---|---|
| FR-007 live value and arrival time, before and after saving | Partial | native/macos/TelaViva/AddSensorView.swift:96 |
| FR-015 add points both ways, edit them | Partial | native/windows/TelaViva/AutomaticBrightnessPage.xaml.cpp:574 |
| FR-027 unknown releases a dim the sensor caused | Partial | crates/telaviva-core/src/core.rs:1404 |
| FR-027a a stale absence never counts after an unlock | Partial | crates/telaviva-core/src/core.rs:1427 |
| FR-033 both platforms, en-US and pt-BR | Partial | native/macos/TelaViva/Info.plist:17 |

Not checked: runtime UI behavior, real hardware, sleep and wake.

## Phase 1: Critical and High ✅

- [x] T001 [High] Do not re-apply a stale absence after an unlock or screensaver end, and never arm the lock with a stale sensor clock, in crates/telaviva-core/src/core.rs and src/sensors/presence.rs.
  - Problem: in `camera_and_sensor`, the unlock or screensaver end calls `note_someone_here`, which keeps the last confirmed verdict `absent`.
  - Why (trace): core.rs:1013-1015 and 391-396 → sensors/presence.rs:202-205 (`last` kept) → camera is `Checking` → `Verdict::Keep` shows `absent` → core.rs:1430 dims again and arms the lock. Also, an absence that comes from a camera sample arms the lock with the clock of the last sensor command (core.rs:1414), so the next sensor command can end the lock delay at once.
  - Fix direction: `note_someone_here` drops the confirmed verdict and the shown state; the core releases the presence dims and forgets the old camera result at that moment. The lock arms only during a sensor command; otherwise the core asks for an immediate sensor tick (`next_tick_in_ms` = 1).
  - Verify: contract tests for `camera_and_sensor`: unlock and screensaver end with both sources absent stay idle and not dimmed; a camera absence with an old sensor clock waits the full lock delay.

**Checkpoint**: ✋ `cargo test -p telaviva-core`, clippy.

## Phase 2: Medium ✅

- [x] T002 [Medium] Release the presence dims and keep-awake evidence when the sensor source loses its sensor, in crates/telaviva-core/src/core.rs.
  - Problem: with source `sensor`, choosing "None" or removing the sensor while dimmed leaves the screens dimmed.
  - Why (trace): `Binding::of` returns `None` (sensors/presence.rs:52) → core.rs:1404 returns early; source `sensor` disables the camera (core.rs:1799-1804), so nothing lifts the dim.
  - Fix direction: with source `sensor` and no binding, release the dims and reconcile.
  - Verify: contract test with `presence_sensor_id: null` and with the item removed.
- [x] T003 [Medium] Add Edit to the sensor mapping points on both platforms (native/windows/TelaViva/AutomaticBrightnessPage.xaml.cpp, SensorPointDialog.xaml.cpp; native/macos/TelaViva/SensorMappingView.swift).
  - Problem: each point row only has Remove.
  - Why (trace): spec.md:46 and 55-57 show `[Edit] [Remove]`.
  - Fix direction: open the typed dialog prefilled; saving replaces that exact point.
  - Verify: model test that replaces a point by its old value, on both platforms; ui_parity.
- [x] T004 [Medium] Stop the one-second ticks of a held follower in crates/telaviva-core/src/sensors/follow.rs.
  - Problem: a hold with the input 4 to 9 points away asks for a tick every second until the light changes.
  - Why (trace): follow.rs:194 checks `moving` and `far`, not `held`; `hold()` (141-151) leaves `moving` set; release needs 10 points.
  - Fix direction: clear `moving` in `hold()`; while held, tick only while a release can still happen.
  - Verify: unit tests beside follow.rs:530.
- [x] T005 [Medium] Coalesce value-only sensor updates and schedule the pending one, in crates/telaviva-core/src/mqtt/mod.rs.
  - Problem: every changed number produces a full snapshot cycle in both shells; a receipt-only change inside one second is not sent until an unrelated event (Low part of this task).
  - Why (trace): mqtt/mod.rs:257-283 is due at once on any value change and core.rs:438 bumps the revision; `next_deadline` (217-225) ignores the pending emission.
  - Fix direction: connection, error, status, live and boolean changes stay immediate; numeric value and receipt changes go at most once a second, with `last.at_ms + 1000` in the deadline while one is pending.
  - Verify: core tests for a burst of numbers, an immediate boolean change and the pending deadline.
- [x] T006 [Medium] Add `NSLocalNetworkUsageDescription` to native/macos/TelaViva/en.lproj/InfoPlist.strings and pt-BR.lproj/InfoPlist.strings.
  - Problem: the local network prompt is English only.
  - Why (trace): Info.plist:17 has the key; the two string files translate only the camera text.
  - Fix direction: add the key to both.
  - Verify: ui_parity or grep.
- [x] T007 [Medium] Delete the stored MQTT passwords with `-RemoveUserData` in packaging/windows/Uninstall-TelaVivaOLED.ps1 and document them in packaging/windows/README.md.
  - Problem: the Credential Manager entry `TelaVivaOLED/mqtt/<host>:<port>` survives the removal of user data.
  - Why (trace): SensorPasswordStore.cpp:51-71 writes it; Uninstall-TelaVivaOLED.ps1:227-231 removes only the folder and the registry key.
  - Fix direction: delete `TelaVivaOLED/mqtt/*` under the same consent; list it in "Where data lives".
  - Verify: script parses; README matches.

**Checkpoint**: ✋ Rust tests, Windows build and tests, macOS CI.

## Phase 3: Low and conventions ✅

- [x] T008 [Low] Show when the value of a topic arrived in both Add sensor windows (core browse result, contracts.md, AddSensorView.swift:96, AddSensorDialog.xaml.cpp:443).
  - Problem: the value has no arrival time before saving.
  - Why (trace): FR-007; the browse entry carries no receipt time.
  - Fix direction: add `received_at_ms` to the browse topic and show it as the Sensors page does.
  - Verify: core contract test; both builds.
- [x] T009 [Low] Count any sensor curve as use before removing a numeric sensor (native/windows/Platform/SensorSettings.cpp:290, native/macos/TelaViva/SensorSettings.swift:464).
  - Problem: with another brightness source, removal deletes the mappings without asking.
  - Why (trace): `sensorUsage` counts only while the source is `sensor`.
  - Fix direction: count monitors that reference the sensor or hold points for it.
  - Verify: model test on both platforms.
- [x] T010 [Low] Report a password that could not be saved, and replace instead of delete and add on macOS (SensorsPage.xaml.cpp:530, SensorsView.swift:417, SensorPasswordStore.swift:30).
  - Problem: a refused write is silent; on macOS it can also remove the old password.
  - Why (trace): no `else` branch; `SecItemDelete` runs before `SecItemAdd`.
  - Fix direction: localized notice on both; `SecItemUpdate` when the item exists.
  - Verify: store test with a password over 512 bytes.
- [x] T011 [Low] Mark a sensor invalid when the server refuses its availability topic (crates/telaviva-core/src/mqtt/session.rs:656).
  - Problem: the sensor stays `ok` and can never be seen offline.
  - Why (trace): `status_of` checks `denied` only for the value topic.
  - Fix direction: treat it as affected by `subscribe_denied`.
  - Verify: core test with SUBACK `[0x00, 0x80]`.
- [x] T012 [Low] Keep the connection test from closing the Add sensor session (SensorsPage.xaml.cpp:577-646 and the macOS equivalent).
  - Problem: a test that ends while the window is open closes its browse session.
  - Why (trace): both use one browse session; `finishTest` calls `stopSensorBrowse`.
  - Fix direction: disable Add while a test runs.
  - Verify: both builds.
- [x] T013 [Low] End the sensor point session on Windows shutdown (native/windows/TelaViva/Host/AppController.cpp:2083).
  - Problem: quitting with "use current light" open leaves the trial brightness.
  - Why (trace): `shutdown` ends only the laptop calibration.
  - Fix direction: end the session before the bridge drains.
  - Verify: build; manual check by the owner.
- [x] T014 [Low] Reject grouped numbers and parse with the app locale (native/macos/TelaViva/SensorSettings.swift:616, native/windows/TelaViva/SensorPointDialog.xaml.cpp:145).
  - Problem: "1,000" (en-US) and "1.000" (pt-BR) are saved as 1.
  - Why (trace): `parseNumber` turns every comma into a point.
  - Fix direction: accept either decimal separator, but reject the locale's grouping separator followed by three digits; give the Windows NumberBox the app-language formatter.
  - Verify: parse tests.
- [x] T015 [Low] Set TLS 1.2 as the minimum in native/macos/TelaViva/MqttTransport.swift:60.
  - Problem: the floor is the system default.
  - Why (trace): contracts.md asks for TLS 1.2 or later.
  - Fix direction: `sec_protocol_options_set_min_tls_protocol_version`.
  - Verify: macOS CI compiles.
- [x] T016 [Low] Redo the topic list only when it changed (AddSensorView.swift:387, AddSensorDialog.xaml.cpp:245-337).
  - Problem: the list is rebuilt every second.
  - Why (trace): unconditional assignment and full row rebuild.
  - Fix direction: skip equal results; compute candidates once; append rows on Windows.
  - Verify: builds.
- [x] T017 [Low] Add the ellipsis to "Use the current light", "Add a value" and "Rename" buttons in en-US and pt-BR on both platforms, and fix docs/styleguide.md:170.
  - Problem: buttons that open a dialog lack it.
  - Why (trace): docs/styleguide.md:249.
  - Fix direction: separate keys where the same text is a dialog title.
  - Verify: ui_parity.
- [x] T018 [Low] Give the Sensors page rows icons or use child rows (native/windows/TelaViva/SensorsPage.xaml.cpp:212-423).
  - Problem: each row keeps a blank icon column.
  - Why (trace): `MakeSettingRow(L"", ...)` against styleguide.md:203.
  - Fix direction: line icons like the other pages; child rows for continuations.
  - Verify: build.
- [x] T019 [Low] Show "password cannot be read" on Windows (native/windows/Platform/SensorPasswordStore.cpp:82, SensorsPage.xaml.cpp:378).
  - Problem: only macOS has the state.
  - Why (trace): Windows returns `nullopt` for absent and for failure.
  - Fix direction: three-state result and the same notice.
  - Verify: store test.
- [x] T020 [Low] Delete `SensorPasswordStore.load(host:port:completion:)` (swift:69) and `MqttResult.empty` (MqttBridge.swift:23).
  - Problem: unused code.
  - Why (trace): no caller.
  - Fix direction: delete.
  - Verify: macOS CI.
- [x] T021 [Low] Share the duplicated core helpers (sensors/mod.rs:389, mqtt/session.rs:767, mqtt/mod.rs:333, core.rs:1242-1263, mqtt/browse.rs:191).
  - Problem: copies can drift.
  - Why (trace): identical bodies.
  - Fix direction: one definition each.
  - Verify: `cargo test -p telaviva-core`.
- [x] T022 [Low] Add tools/tests/mqtt-test-server.mjs to both path filters of .github/workflows/windows.yml.
  - Problem: a change to the test server does not run the Windows tests.
  - Why (trace): windows.yml:24-49.
  - Fix direction: add the path.
  - Verify: read the workflow.

**Checkpoint**: ✋ Rust tests, Windows build and tests, macOS CI.

## Phase 4: Tests and docs ✅

- [x] T023 [Medium] Correct the combined-absence rule in docs/user-guide.md:282.
  - Problem: it says the camera must also see nobody.
  - Why (trace): `(Absent, CameraPart::Unknown)` is `Absent` (sensors/presence.rs:112).
  - Fix direction: state the verdict table.
  - Verify: compare with contracts.md:245.
- [x] T024 [Medium] Add TLS tests: the core open effect carries `tls: true`; an end-to-end run on each platform against a self-signed certificate gives `tls_untrusted` and no CONNECT.
  - Problem: no test connects with TLS.
  - Why (trace): every test uses `tls: false`.
  - Fix direction: generate the certificate at test time with openssl; commit no key.
  - Verify: tests.exe mqtt_e2e, test-mqtt-end-to-end.sh.
- [x] T025 [Medium] Test the password lifecycle on both platforms, including a macOS Keychain round trip (new tools/tests script wired into macos.yml).
  - Problem: deletion on address change or server removal, and the macOS store, are untested.
  - Why (trace): no test references them.
  - Fix direction: make "which keys to erase" testable without the UI; Keychain test with a test service name.
  - Verify: the new tests.
- [x] T026 [Medium] Test that cancel restores the brightness in the "use current light" session, on both platforms.
  - Problem: FR-015 behavior has no test.
  - Why (trace): SensorMappingView.swift:29-61, SensorPointDialog.xaml.cpp:226-236.
  - Fix direction: move the Windows session into Platform/; test both with fakes.
  - Verify: cancel restores then ends calibration; save does not restore; a second end does nothing.
- [x] T027 [Low] Describe the sensor case of the absence action in docs/user-guide.md:158, README.md:25, api.md:587 and ARCHITECTURE.md:459.
  - Problem: camera-only wording.
  - Why (trace): core.rs:1364-1370.
  - Fix direction: the sensor's confirmed absence replaces the camera and light conditions.
  - Verify: read against `detector_ready`.
- [x] T028 [Low] Document the sensor keep-awake lease in api.md:565 and docs/user-guide.md:66.
  - Problem: only the camera lease is described.
  - Why (trace): core.rs:1445-1471.
  - Fix direction: add a sensor paragraph.
  - Verify: read.
- [x] T029 [Low] Quote the right refused-list message in docs/user-guide.md:298.
  - Problem: wrong message.
  - Why (trace): the window shows `sensors.add.refused`.
  - Fix direction: quote it.
  - Verify: compare with Resources.resw.
- [x] T030 [Low] Add the new modules and feature to AGENTS.md:17, ARCHITECTURE.md:38 and the README highlights, and add a status line to the ARCHITECTURE.md mqtt-sensor-sources section.
  - Problem: the maps omit `src/mqtt/` and `src/sensors/`; the section has no status.
  - Why (trace): AGENTS.md:17, ARCHITECTURE.md:590.
  - Fix direction: short additions.
  - Verify: read.
- [x] T031 [Low] Publish an unreadable payload in both end-to-end tests and expect `invalid`, then `ok`.
  - Problem: invalid messages are not exercised end to end.
  - Why (trace): spec.md testing paragraph.
  - Fix direction: one scenario per platform.
  - Verify: run both.
- [x] T032 [Low] Fail the Windows end-to-end and transport tests in CI when `node` is missing.
  - Problem: they pass having checked nothing.
  - Why (trace): mqtt_end_to_end.cpp:435, mqtt_transport.cpp:348.
  - Fix direction: an environment flag set by windows.yml.
  - Verify: run with the flag and no node.
- [x] T033 [Low] Fix the "keep" cells of crates/telaviva-core/tests/sensor_presence_contract.rs:522.
  - Problem: the expected value comes from the snapshot under test.
  - Why (trace): lines 520-530.
  - Fix direction: read the state before the sensor step.
  - Verify: the test.

**Checkpoint**: ✋ Related tests only.

## Implementation Notes (2026-12-31)

- All 33 tasks are implemented. Commit 05c040b; macOS CI run 52990662196 passed; Windows 1265 tests and Rust 1082 tests passed.
- Not run: the uninstaller's deletion of saved passwords (T007).
- Owner checks by hand: quitting with "Use the current light" open (T013), the new screens on both platforms, and the hardware checklist.

## Needs Verification

- AddSensor browse on macOS: `browseStop` does not cancel a `startBrowse` that waits for its Keychain read (SensorService.swift:89). Needs a delayed Keychain prompt.
- Two sensor edits before the next snapshot could lose the first (SensorsPage.xaml.cpp:484). No user sequence was found.
- What the Windows NumberBox parses when the app and region languages differ (part of T014).

## Diagnostics Coverage

| Source | Status | Notes |
|---|---|---|
| SonarLint | ran | 4 files, 0 issues |
| TypeScript | ran | no TypeScript in scope |
| IntelliJ | ran, partial | through the JetBrains Air MCP, which analyzes .mjs and .yml only here |

Files not covered by any source: all Rust, Swift, C++, XAML, resw, vcxproj and shell files. In tools/tests/mqtt-test-server.mjs the IDE reports 1 warning and 20 weak warnings from a missing Node typing and an intended bit test; no action.

## Not Flagged

- TLS certificates are validated by the system on both platforms, with no override.
- Passwords live only in the system stores; logs carry state words and error codes.
- MQTT input limits hold, and no PUBLISH encoder exists.
- With the feature off there is no session, thread, socket or timer.
- No new third-party dependency.

## Dependencies & Execution Order

- T021 after T001, T002 and T005: same files.
- T019 and T010 touch the same store files; T025 after both.
- T033 after T001: same test file.

## Progress Tracking

| Phase | Tasks | Done |
|---|---|---|
| 1: Critical and High | 1 | 1 |
| 2: Medium | 6 | 6 |
| 3: Low and conventions | 15 | 15 |
| 4: Tests and docs | 11 | 11 |
| Total | 33 | 33 |

---

_Generated by /ks-codereview. Next step: `/codeadvisor-dev:implement specs/codereview/codereview-mqtt-sensor-sources.md`_

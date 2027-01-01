# Tasks: MQTT sensors as brightness and presence sources

**Branch**: `mqtt-sensor-sources` **Specs**: [spec.md](spec.md) **Architecture**: [architecture.md](architecture.md) **Contracts**: [contracts.md](contracts.md) **Status**: In Progress ⏰

Rules for every phase:

- Tests come before the code they verify, and must fail first.
- Every shell change is made on macOS and Windows, with en-US and pt-BR strings.
- macOS tests run in CI, because the work is done on a Windows machine.
- Windows tests that open windows or take focus need the owner's go-ahead first.
- Estimates are agent working time, including local builds and tests. They leave out CI waiting time and the owner's checks.

| Story | Phase |
|---|---|
| US8 off by default and documented | 3, 8 |
| US1, US2, US3, US4 brightness from a sensor | 4 |
| US5 presence without a camera | 5 |
| US6 camera and sensor together | 6 |
| US7 server or sensor offline | 4 and 5 (rules), 7 (end to end) |

## Phase 1: Setup and platform checks ✅ (~15 min)

- [x] T001 [P] Write `adr/0060-mqtt-sensor-sources.md`: the second network use, protocol in the core and sockets in the shells, rejected alternatives, password storage, and the credible-absence rule. AGENTS.md requires it before any network code.
- [x] T002 [P] Create `tools/tests/mqtt-test-server.mjs`, Node built-in modules only: accepts `CONNECT` with optional user and password, answers `SUBSCRIBE` and `PINGREQ`, sends scripted retained and live messages read from standard input, can refuse `#` with 0x80, stop answering, and serve TLS with a given certificate. It exits with an error if a client sends `PUBLISH`.
- [x] T003 Check `StreamSocket` in a throwaway console program outside the repository, built like the app (unpackaged): plain connection, TLS to a public server, TLS with an untrusted certificate, unknown host, refused port, and closing during a pending read. Record the error codes in the notes below.
- [x] T004 [P] Create `specs/archived/mqtt-sensor-sources/validation/hardware-checklist.md` for the owner, with SC-001 to SC-012 on both platforms, plus these macOS checks: local network prompt, Keychain prompt after a rebuild, and TLS with a certificate added to the system.

**Checkpoint**: ✋ T003 confirms `StreamSocket`. If it fails, switch the Windows transport to WinSock with SChannel behind the same interface before Phase 3.

**Notes**:

- The test server is in Node, not Python: this Windows machine has no Python, and Node is also on the CI runners.
- `StreamSocket` works unpackaged; no fallback needed. Certificate failures report `SocketError` status 23 (expired), 24 (untrusted root) or 25 (wrong name), with `ServerCertificateErrorSeverity` 1. A refused port is status 12 after about 2 s. Closing during a pending read ends it with `OperationAborted`. A write completes while a read is pending. A failing TLS connect can stall for 20 s, so the transport needs its own cancel. `Cancel()` makes `GetResults` throw `0x8000000E`. Name resolution failure was not exercised: `HostName` rejects `.invalid` names.

## Phase 2: Foundational — protocol and settings in the core ✅ (~20 min)

⚠️ CRITICAL: blocks everything below

- [x] T005 [P] Write failing tests in `crates/telaviva-core/src/mqtt/codec.rs` for the packets in contracts.md: exact bytes of `CONNECT` (with and without user), `SUBSCRIBE`, `PINGREQ`, `DISCONNECT`; parsing `CONNACK`, `SUBACK`, `PUBLISH`, `PINGRESP` split at every byte; oversized and malformed packets; 10,000 pseudo-random inputs without a panic.
- [x] T006 Implement `codec.rs`, and register `mod mqtt` in `lib.rs`.
- [x] T007 [P] Write failing tests in `src/mqtt/value.rs`: whole message and JSON Pointer, numbers and numeric text, non-finite numbers, boolean pairs ignoring case, unknown text, invalid UTF-8, plain and JSON availability.
- [x] T008 Implement `value.rs`.
- [x] T009 [P] Write failing tests in `src/mqtt/browse.rs`: field discovery, limits and `truncated`, detected kinds and pairs, and the availability suggestion for Zigbee2MQTT, ESPHome and Tasmota topics.
- [x] T010 Implement `browse.rs`.
- [x] T011 Write failing tests in `src/mqtt/session.rs`: subscription only to configured topics, keep-alive and missed `PINGRESP`, both retry schedules, retry reset by `configure` and `resume`, all values `waiting` after a reconnection, `live` false for retained messages, `subscribe_denied`, and stale connection numbers ignored.
- [x] T012 Implement `session.rs` and `src/mqtt/mod.rs` (events, effects, `sensor_state` as `submit_command`).
- [x] T013 Write failing tests in `crates/telaviva-core/tests/mqtt_contract.rs` for the four exported functions: JSON shapes, null and invalid arguments, no `open` effect with the default or a disabled configuration, never a `PUBLISH`, and no password or address in any error.
- [x] T014 Add `tv_mqtt_*` to `src/ffi.rs`, `include/telaviva_core.h` and `tests/header_contract.rs`.
- [x] T015 [P] Write failing tests in `tests/sensor_settings_contract.rs`: every rule of the data model table; the key is absent from the file while default and always present in snapshots; an invalid object on load becomes the default and keeps the other settings; a 0.1.9 file loads unchanged.
- [x] T016 Implement `src/sensors/settings.rs`, and connect it in `settings.rs`, and in `update_settings` and `snapshot_value` in `core.rs`. A change to `sensors` that is not about presence must not start a new camera generation.
- [x] T017 Run `cargo fmt --all -- --check`, `cargo clippy --workspace --all-targets --locked -- -D warnings`, `cargo test --workspace --all-targets --locked`, then `tools\windows\build-rust-dlls.ps1` and `check-dll-exports.ps1`.

**Checkpoint**: ✋ Foundation ready

**Notes**:

- Sensor values carry `received_at_ms` so the shells can show when a value last arrived (FR-007). It was missing from the contract; `contracts.md` has the emission rule.
- The core side of `sensor_state` and `sensor_tick` (part of T040) was done here, because Phase 3 shows live values from the snapshot.

## Phase 3: Connection and Sensors page (US8) ✅ (~35 min)

**Goal**: the user connects to a server, sees what it publishes, and saves sensors. Nothing uses them yet.
**Independent Test**: with the local test server, add one numeric and one boolean sensor and see live values. With the feature off, no connection is opened.

### Tasks: services

- [x] T018 [P] [US8] Write failing tests in `native/windows/Tests/mqtt_driver.cpp` with a fake transport, clock and scheduler: effects, deadlines, stale events, `suspend` and `resume`, reconfiguration only on real changes, the `sensor_tick` timer, and clean shutdown.
- [x] T019 [US8] Implement `Platform/MqttApi.{h,cpp}`, `Platform/IMqttTransport.h` and `Platform/MqttDriver.{h,cpp}`, following `ControlsApi` and `ControlsDriver`.
- [x] T020 [US8] Implement `Platform/StreamSocketTransport.{h,cpp}` with the error mapping from T003, and test it against `mqtt-test-server.py` on `127.0.0.1`.
- [x] T021 [P] [US8] Write failing tests in `Tests/sensor_password_store.cpp` using a test-only target name, then implement `Platform/SensorPasswordStore.{h,cpp}`. The tests remove their entries.
- [x] T022 [P] [US8] Write failing tests in `native/macos/Tests/MqttDriverTests.swift` with the cases of T018, and add `tools/tests/test-mqtt-driver.sh`.
- [x] T023 [US8] Implement `MqttBridge.swift`, `MqttDriver.swift` and `MqttTransport.swift` (`NWConnection`, including the local network refusal).
- [x] T024 [P] [US8] Implement `SensorPasswordStore.swift`: a read must never block the main thread, and a refusal counts as no password.
- [x] T025 [P] [US8] Write failing tests, then implement the settings and snapshot models and editing rules: `Platform/SensorSettings.{h,cpp}`, `JsonCodec`, `SettingsModel` and both JSON fixtures on Windows.
- [x] T026 [P] [US8] The same on macOS: `SensorSettings.swift`, `CoreBridge.swift`, `Tests/SensorSettingsTests.swift` and `Tests/CoreBridgeTests.swift`. Older snapshots must still decode.
- [x] T027 [US8] Start, stop, suspend and resume the driver in `AppController.cpp` and `MenuBarController.swift`. Session lock must not stop it.

### Tasks: interface

- [x] T028 [US8] Add the *Sensors* page to the navigation of both platforms, between *Automatic brightness* and *Advanced*: `SettingsNavigation.swift`, `SettingsWindow.xaml*`, `LineIcon.cpp`, `TelaViva.vcxproj`, `project.pbxproj`, `SettingsNavigationTests.swift` and `ui_parity.rs`.
- [x] T029 [P] [US8] Build `SensorsPage.xaml*`: connection switch, address, port, user, password, encryption with its notice, *Test connection*, status line, and the sensor list with live value, last arrival, rename and remove.
- [x] T030 [P] [US8] Build `SensorsView.swift` with the same content.
- [x] T031 [P] [US8] Build `AddSensorDialog.xaml*`: the topic list with search, manual topic and field, type, name, present and absent values, availability topic, and live preview. The browse session ends with the dialog.
- [x] T032 [P] [US8] Build `AddSensorView.swift` with the same content.
- [x] T033 [US8] Confirm the removal of a sensor in use, naming what stops (FR-010), on both platforms.
- [x] T034 [US8] Add all strings to `Localization.swift` and both `Resources.resw`, with one plain sentence for each connection error, and the local network hint on macOS only.
- [x] T035 [US8] Add `NSLocalNetworkUsageDescription` to `Info.plist`, and the new sources to `packaging/macos/build-app.sh` and `.github/workflows/macos.yml`.
- [x] T036 [US8] Build and run the Windows tests, push to run the macOS CI, and fix what fails.

**Checkpoint**: ✋ Sensors show live values on both platforms

**Notes**:

- The macOS code is written on Windows, so CI is its first compilation.
- The interface tasks of Phases 3 to 6 were committed together, because `ui_parity` fails while only one platform has a text.
- Not verified: the screens were never opened. The UI behaviour needs the owner or a run that may take focus.

## Phase 4: Brightness from a sensor (US1, US2, US3, US4) ✅ 🎯 MVP (~35 min)

**Goal**: monitors follow a light sensor, each with its own mapping.
**Independent Test**: on a computer without a built-in screen, two points make a monitor follow the test server's values. A manual change holds, and stopping the server falls back.

### Tasks: core

- [x] T037 [P] [US1] Write failing unit tests in `src/sensors/follow.rs`: interpolation, first and last brightness held, falling curves, no implicit zero, the filter and the 4-point rule, noise of ±5% for 10 minutes, a full step within 10 s with at most one write per second, hold and its 10-point release, the 30 s tolerance and the fallback.
- [x] T038 [US1] Implement `follow.rs`.
- [x] T039 [US1] Write failing tests in `tests/sensor_follow_contract.rs`: no built-in display, lid closed, two monitors on two sensors, protection during a light change and the restored value, `set_brightness` holding, `sensor_calibration`, disconnected and rediscovered monitors, fallback to the laptop and to manual control, and the source table of Decision 4.
- [x] T040 [US4] Implement `src/sensors/mod.rs`, and in `core.rs`: the `sensor_state`, `sensor_tick` and `sensor_calibration` commands, the source choice in `follow_target`, the hold in `manual_set`, and the snapshot fields. All existing follow tests must pass unmodified.

### Tasks: shells

- [x] T041 [US1] Replace every "followed" decision with `follow_active == "laptop"`: `MonitorPopup.swift`, `MenuBarController.swift`, `AppController.cpp` and `MonitorCard.xaml.cpp`. Extend `HardwareKeyRouterTests.swift`: keys act on a monitor that follows a sensor.
- [x] T042 [P] [US3] Write failing tests for the mapping rules (add, edit, remove, duplicates, order) and the dialog flow (cancel restores the brightness): `Tests/sensor_mapping.cpp` and `Tests/SensorMappingTests.swift`.
- [x] T043 [P] [US3] Change `AutomaticBrightnessPage.xaml*`: *Brightness source*, sensor picker and points for each monitor, and `SensorPointDialog.xaml*` for *Use the current light* and typed values.
- [x] T044 [P] [US3] Change `AmbientBrightnessView.swift`, and add `SensorMappingView.swift`, with the same content.
- [x] T045 [US4] Keep the laptop calibration visible only for its source. When no numeric sensor exists, show a link to the *Sensors* page. Test that switching the source keeps both mappings.
- [x] T046 [US1] Show in the popup and on the page that a monitor follows a sensor, is held by a manual change, or is using the fallback. Add the strings.
- [x] T047 [US1] Run all local tests, push for the macOS CI, and check the flow on Windows with the test server.

**Checkpoint**: ✋ MVP: automatic brightness from a sensor works on both platforms

**Notes**:

- The macOS mapping tests of T042 are in `Tests/SensorSettingsTests.swift`; there is no separate `SensorMappingTests.swift`. The cancel-restores flow of the point dialog has no automated test on either platform.
- The existing `HardwareKeyRouterTests` case for monitors outside the followed set covers T041's router check.

## Phase 5: Presence without a camera (US5) ✅ (~30 min)

**Goal**: a boolean sensor drives protection, the absence action and keep awake.
**Independent Test**: with the source set to *Sensor*, an absent message dims after the wait and a present one restores, while the camera stays off.

- [x] T048 [US5] In `core.rs`, move the present, absent and unknown effects of `presence()` into shared functions, with no change in behavior. All existing core tests must pass unmodified. Commit this step alone.
- [x] T049 [P] [US5] Write failing unit tests in `src/sensors/presence.rs`: the wait (0, 5 and 600 s), present at once, unknown at once, and credibility after launch, a sensor change, an unlock and a screensaver.
- [x] T050 [US5] Implement `presence.rs`.
- [x] T051 [US5] Write failing tests in `tests/sensor_presence_contract.rs`: `camera.mode` stays `disabled`; battery, threshold, low light and lid do not matter; dims and restores, including monitors connected or woken during an absence; lock and screensaver timing on ticks; no repeated lock after an unlock with a stuck sensor; keep-awake lease renewal and release; loss in every state never dims, locks or starts the screensaver.
- [x] T052 [US5] Implement it in `core.rs` and `lock.rs` (`detector_ready`), with the `presence` snapshot block.
- [x] T053 [P] [US5] Add *Presence source*, the sensor picker and the absence wait (0 to 600 s) to `ProtectionPage.xaml*`. Disable camera-only options when the camera is not used, and say why.
- [x] T054 [P] [US5] The same in the Protection tab of `SettingsView.swift`, including keep awake.
- [x] T055 [US5] Show presence from its real source in the popup header, banner, icon and tooltip: `MonitorPopup.swift`, `StatusItemIcon.swift`, `AppController.cpp` and `PopupWindow.xaml.cpp`. The camera texts stay when the source is the camera. Add strings and tests.
- [x] T056 [US5] Confirm on both platforms that the app neither opens the camera nor asks for permission in sensor mode. Run all tests and push for the macOS CI.

**Checkpoint**: ✋ Presence works without a camera

**Notes**:

- For a source other than *Camera*, the switch titles and help of the Protection page no longer mention a face or the camera (`presenceAnySource`, `presenceHelpAnySource`, `keepAwake.toggleAnySource`, `keepAwake.helpAnySource`, `absence.helpAnySource`).

## Phase 6: Camera and sensor together (US6) ✅ (~15 min)

**Goal**: absence needs both, and the camera rests while the sensor detects someone.
**Independent Test**: sensor absent and a face in view keeps the screen lit; both absent dims it.

- [x] T057 [US6] Write failing tests in `tests/sensor_presence_contract.rs`: every cell of the verdict table; the camera suspended while the sensor says present and resumed after; no oscillation below the brightness threshold; camera failure, battery and low light leave the sensor deciding; sensor loss leaves the camera deciding.
- [x] T058 [US6] Implement the combined verdict and the camera rules in `core.rs` and `presence.rs`, with `suspended_sensor_present`.
- [x] T059 [P] [US6] Show the new camera state and the *Camera and sensor* choice on both platforms, with strings and tests.
- [x] T060 [US6] Run all tests and push for the macOS CI.

**Checkpoint**: ✋ All three presence sources work

**Notes**:

## Phase 7: Offline behavior, end to end (US7) ✅ (~15 min)

**Goal**: failures in the network, server or sensor never disturb the user, and everything recovers alone.
**Independent Test**: the scenarios below, with the local test server on Windows.

- [x] T061 [US7] Run these scenarios on Windows and record the times in `validation/results.md`: server stopped and restarted, server not answering, wrong password, refused `#`, sensor offline, retained absence at launch, chatty server.
- [x] T062 [P] [US7] Automate on macOS CI and Windows CI a connection to `mqtt-test-server.py`: connect, value, restart, value again, and no `PUBLISH`.
- [x] T063 [US7] Search both logs and `settings.json` for the address, user, password, topic and sensor names used in T061. Only `settings.json` may contain the address, user, topics and names, and never the password.
- [x] T064 [US7] Fix what T061 to T063 find, each with a test.

**Checkpoint**: ✋ SC-006, SC-007, SC-009 and SC-011 pass on Windows

**Notes**:

- T061 and T063 ran headless (real core, driver and transport against `mqtt-test-server.mjs`), so nothing needed a window; results in `validation/results.md`. No product bug was found. Inspecting `settings.json` on a real profile stays with the owner.
- T062 is `native/windows/Tests/mqtt_end_to_end.cpp` (adds about 75 s to `tests.exe`) and `tools/tests/test-mqtt-end-to-end.sh` on macOS. The server is the Node script, not the Python one named in the task.

## Final Phase: Polish ⏳ (~20 min)

- [x] T065 [P] [US8] Update the "only network request" statements in `AGENTS.md`, `README.md`, `docs/user-guide.md` and `packaging/windows/README.md`.
- [x] T066 [P] Write the user guide sections: connecting, adding sensors, brightness, presence, what happens offline, Home Assistant and retained values, and the security note about who can publish.
- [x] T067 [P] Update `api.md` with the commands, snapshot fields, `sensors` object and `tv_mqtt_*`.
- [x] T068 [P] Update `docs/styleguide.md`: seven pages, text and password fields, source pickers and confirmation dialogs.
- [x] T069 [P] Add the `CHANGELOG.md` entry under Unreleased, with the warning about older versions, and the `ARCHITECTURE.md` section.
- [x] T070 Run the full checks on both platforms: format, clippy, all tests, packaging and smoke test. Review the whole diff for leftovers and unused code.
- [ ] T071 Give the owner the hardware checklist (T004), and record the results in `validation/results.md`. Real sensors, a real Mac, sleep and wake, and visible flicker can only be checked there.

**Notes**:

## Dependencies & Execution Order

```text
Phase 1 -> Phase 2 -> Phase 3 -> Phase 4 (MVP) ----+-> Phase 7 -> Polish
                             \-> Phase 5 -> Phase 6 -/
```

- Phases 4 and 5 are independent stories, but both change `core.rs`, so the core tasks run one after the other. Their shell tasks can overlap.
- T048 must be finished and committed before any other presence change.
- Phase 6 needs Phase 5.
- In every phase, the macOS and Windows tasks marked `[P]` can run in parallel, because they touch different files. Strings for one platform go to a single agent.

## Implementation Strategy

- **MVP**: Phases 1 to 4. It delivers automatic brightness from a sensor and can be released alone: *Presence source* does not exist until Phase 5.
- **Then**: Phase 5 adds presence without a camera, Phase 6 adds the combination, and Phase 7 checks the failures end to end.
- **Review points**: after T003 (Windows transport), T048 (refactoring with no behavior change) and each checkpoint.
- **Commits**: one for each group of tasks, never with failing tests.

## Progress Tracking

⏳ Not Started · ⏰ In Progress · ✅ Completed — update as you go, including the Notes of each phase.

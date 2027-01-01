# Validation results: MQTT sensors on Windows, headless end to end

**Feature**: mqtt-sensor-sources
**Date**: 2026-12-30
**Platform**: Windows 11 Pro 10.0.26300, x64 Release build
**Harness**: `native/windows/Tests/mqtt_end_to_end.cpp`, run as `tests.exe mqtt_e2e`
**Covers**: T061 (Windows), T063, and the Windows part of T062; SC-006, SC-007, SC-009 and SC-011, as far as a headless run can show them.

## What was run

- Build: `tools\windows\build-rust-dlls.ps1 -Configuration Release`, then MSBuild on `native\windows\TelaViva.sln` (`/p:Platform=x64 /p:Configuration=Release`). Exit code 0, no warnings.
- Wiring, as the app does it: the real Rust core through its C ABI (a temporary settings file per test), the real `MqttDriver` with the interrupt clock and the thread-pool timer, the real `StreamSocket` transport, and `tools/tests/mqtt-test-server.mjs` on 127.0.0.1 (Node v26.15.0). The snapshot's sensor tick is forwarded to the driver, as the app does.
- The app was not launched and no window was opened. No other process was stopped.
- The credentials and names are throwaway values. They are never printed. The core diagnostics of every test are checked for them when the test ends.
- Runs: two full runs of `tests.exe mqtt_e2e` with `TELAVIVA_TEST_FIXTURES` set. 10 of 10 tests passed in both, with 0 failed checks, in 75.1 s and 75.3 s. Then each test was run alone to take the times below.

## Results

| # | Scenario | Result | Measured | Notes |
|---|---|---|---|---|
| 1 | Server stopped, then restarted on the same port | Pass | Disconnected at the stop (0.0 s). Connected 0.5 s after the restart, and value 151 arrived 0.5 s after it. The server was down for 2 s. | SC-007 bound: 60 s |
| 2 | Server stops answering (`stall`), then `resume` | Pass | Dropped 35.0 s after the stall, error `closed`. Connected 1.0 s after resume, and value 160 arrived 1.0 s after it. | 35 s = 25 s keep-alive + 10 s pong wait |
| 3 | Wrong password | Pass | Error `auth`. One CONNECT in the 10 s after the first. No sensor reads OK, presence unknown, no dim, no lock request. | Auth retries wait 300 s |
| 4 | Browse against `--deny-wildcard` | Pass | `subscribe_denied` reported 0.1 s after the start. Topic list empty. | |
| 5 | Availability topic says offline | Pass | Sensor offline, presence unknown (`sensor_offline`). Held for 7 s, past the 5 s lock delay: no dim, no lock request. | |
| 6 | Retained "absent" at first connection, then live messages | Pass | Retained absence: presence unknown and no dim, held for 2 s. Live "occupied": present. Live "clear": absent and dimmed. Positive control: the same confirmed absence requests a lock after the 5 s delay. | |
| 7 | Chatty server: 2000 values in a burst | Pass | All 2000 sent. The last one (1999) reached the core 0.06 s after the burst. Connection kept. | No crash |
| 8 | Server stopped while a monitor follows the sensor and presence uses it | Pass | Before the stop: monitor following the sensor, presence present. After the stop, held for 8 s: no absence, no dim, no lock request. Presence problem `server_disconnected`. | |
| 9 | Quit at the end of each server run | Pass | Every run exited 0 on `quit`. No `client published` and no `bad command` on stderr. | Exit 1 would mean a PUBLISH was sent |
| 10 | Diagnostics and settings hold no secrets | Pass | 16 diagnostic lines: none holds the address, the user name, a password, a topic or a sensor name. The settings file holds the address, user, topics and names, and not the password. | T063 |

Wall time per test when run alone (includes process start): 1: 2.8 s; 2: 36.2 s; 3: 10.2 s; 4: 0.2 s; 5: 7.2 s; 6: 8.4 s; 7: 0.2 s; 8: 8.2 s; 9: 0.2 s; 10: 1.7 s. Total: 75.3 s.

## Findings

- No product bug found. Every scenario passes with the working tree as it is.
- Every recovery time is well within the 60 s of SC-007.
- The C++ `Snapshot` does not carry `presence_dimmed`, so the dim checks read that key from the core's raw snapshot JSON. A missing key fails the check, so the checks cannot pass by accident.
- While building, the new file clashed with `CoreBridge.cpp` over the symbol `onSnapshotReady`, which both declare with C linkage. It was renamed in the test file. This is not a product issue.

## Notes on scope and CI

- T063's "logs" are the core's diagnostic lines, which the app writes to its own log. The test server prints the user name and topics in its own output by design. That is the test tool's log, so it is not part of this check.
- Windows CI runs `tests.exe` without a filter (`.github/workflows/windows.yml`), so these tests run there with no workflow change. They add about 75 s to that step. If `node` is missing on the runner, they skip, as `mqtt_transport` does.
- The plan's T062 names `mqtt-test-server.py`; the file is `tools/tests/mqtt-test-server.mjs`.
- During a run the password is on the Node server's command line. It is a throwaway test value, but other processes on the machine can see it for that time.

## Not covered here

These need the app running, real hardware, or another platform.

- `settings.json` on a real profile (`%LOCALAPPDATA%\TelaVivaOLED\settings.json`). Only a temporary settings file was checked.
- UI texts and pages: the Sensors page, Add sensor, the presence source choices and the status texts.
- Real monitors: dimming and sensor following reached only the core's pending brightness actions. No DDC write happened, so no display changed brightness (SC-011).
- Sleep and wake: `suspend` and `resume` were not driven.
- The password store (Windows Credential Manager): the password was given to the driver directly.
- TLS: every test used plain TCP.
- Real sensors and brokers (for example Zigbee2MQTT or Mosquitto). The test server stands in for them.
- The app's own log files and the running app: only the core's diagnostics were checked.
- macOS: the Keychain store, the macOS transport, the local-network permission, and macOS CI (the macOS part of T062).

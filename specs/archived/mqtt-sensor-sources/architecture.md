# Architecture: MQTT sensors as brightness and presence sources

**Feature**: MQTT sensors as brightness and presence sources **Date**: 2026-12-30 **Branch**: `mqtt-sensor-sources` **Specs**: [spec.md](spec.md), [contracts.md](contracts.md)

## Summary

The app reads numeric and boolean sensors from one MQTT server. The MQTT protocol, the mapping, and the presence rules are pure Rust in `telaviva-core`. Each shell only opens the socket, runs timers and stores the password, using operating system facilities. No new third-party dependency is added.

## Technical Context

**Language/Stack**: Rust (core), Swift/SwiftUI (macOS), C++/WinRT and WinUI 3 (Windows)
**Key Dependencies**: none new. Network.framework and Keychain on macOS; `Windows.Networking.Sockets.StreamSocket` and Credential Manager on Windows
**Storage**: `settings.json` for the configuration, the system credential store for the password
**Testing**: Rust unit and contract tests, `tools/tests/*.sh` on macOS, `tests.exe` on Windows
**Platform**: macOS 14+ on Apple Silicon, Windows 11 x64

## Technical Decisions

### Decision 1: MQTT without I/O in the core, sockets in the shells

**What**: A new handle, `tv_mqtt_*`, holds the protocol and session state. It receives bytes and events, and returns effects (`open`, `send`, `close`, `submit_command`) and the next deadline. The shells execute them.

**Why**: It is the pattern of `tv_controls_*`, which both shells already know how to drive. The operating systems provide TLS and certificate checks. The protocol gets tested once, with bytes, without a network.

**Alternatives Considered**:
- `rumqttc`: always brings `tokio`, does not resubscribe after reconnecting, and hides a refused subscription.
- A Rust client with `native-tls`: needs Rust 1.80, and 1.85 for its macOS dependencies, against the workspace's 1.75. It also puts a TLS stack in the core, which ADR 0026 rejected. Its macOS backend uses Secure Transport, limited to TLS 1.2 for clients.
- A third crate and DLL: more build, packaging and export work (ADR 0017) for no benefit.

**Trade-offs**: We maintain a small MQTT 3.1.1 subset: four packets sent, four received. Each platform needs a transport adapter.

### Decision 2: two sessions, main and browse

**What**: The main session subscribes only to configured topics. Listing topics and testing the connection use a second session that exists only while the add-sensor window or a connection test is open.

**Why**: `#` can deliver the whole house's traffic, so it must not run all day. Listing also never interrupts the sensors in use.

**Trade-offs**: Two connections for a short time.

### Decision 3: the core decides, with time given by the shell

**What**: `sensor_state` and `sensor_tick` carry `at_ms`, and the snapshot says when the next tick is due. The clock is monotonic and stops during sleep.

**Why**: The core has no timers, and tests can simulate 600 seconds instantly. A clock that stops during sleep keeps a night's sleep from counting as a 30-second outage.

**Clocks**: `ProcessInfo.systemUptime` on macOS, `QueryUnbiasedInterruptTime` on Windows.

### Decision 4: sensor following reuses the follow target

**What**: `follow_target` picks the source for each monitor and feeds the existing `follow_raw`. The write, ownership and restore logic does not change.

| Source | Sensor condition | Target |
|---|---|---|
| Sensor | configured and following | mapped and smoothed value |
| Sensor | waiting | last target |
| Sensor | held or calibrating | none: manual control |
| Sensor | fallback | laptop target when `ambient_follow_enabled`, otherwise none |
| Sensor | not configured | none |
| Laptop screen | | laptop target, as today |

**Why**: Protection already wins over following, and restores to the followed value (FR-020). A manual change already reaches the core as `set_brightness`, from both the slider and the keys, so holding it is one rule in one place.

**Smoothing**, in mapped brightness points, so it works for any unit:
- The mapped value passes through an exponential filter with a 2 s time constant.
- A change under 4 points from the applied brightness is ignored.
- Once it reaches 4 points, the monitor moves at most once per second, and lands exactly on the mapped value.
- While protection holds the screen, or for the first value after a start, the target is set directly.

**Trade-offs**: A light change worth less than 4 points of brightness is not applied. That is what keeps noise from moving the screen.

### Decision 5: presence becomes a verdict over two sources

**What**: The effects now inside `Core::presence` (dim, clear, keep-awake evidence, absence action) move to shared functions. With the camera as the only source, they are called exactly as today. In the sensor modes, a verdict computed after each command calls them ([table](contracts.md#state-transitions)).

**Rules**:
- **Camera off in sensor mode.** `camera_mode` is `disabled`, so the shells never open it or ask for permission.
- **Camera rests while the sensor says present.** With both, the sensor's presence already decides, so the camera is suspended (`suspended_sensor_present`). It opens when the sensor stops seeing someone. The result is the same as the spec asks, with less camera use.
- **Brightness threshold with both.** While the sensor says absent, the camera check ignores the threshold. Otherwise a dim would start the camera, the camera would clear the dim, stop, and dim again.
- **Camera failures do not clear a dim the sensor supports.** Today's code clears dims in several places for camera reasons (battery, failure, low light). In the sensor modes, those places only make the camera's part unknown.
- **Absence action.** It runs on sensor ticks and uses their clock. `LockFacts.camera_face` becomes `detector_ready`: today's meaning for the camera, and a confirmed absent verdict in the sensor modes.
- **Keep awake.** A present verdict renews the same evidence lease, every 10 s, only while keep awake is on.

### Decision 6: one settings key, written only when used

**What**: Everything goes in one `sensors` object in `settings.json`, omitted while it equals the default.

**Why**: The core needs these settings, so a separate file would need a second load, save and recovery path. An older build resets a file with unknown keys. Omitting the default confines that to people who configured the feature.

**Trade-offs**: Someone who uses sensors and then installs an older version loses their settings, as with earlier features. The CHANGELOG says so.

### Decision 7: absence must be credible

**What**: An absent value counts only as described in [contracts.md](contracts.md#state-transitions). Unlocking the session, or ending a screensaver, is treated as proof that someone is there.

**Why**: Servers keep the last value of a sensor even when its battery is dead. Without this rule, a sensor stuck on "absent" would lock the session again seconds after every unlock, and the user could not reach Settings to turn it off.

**Trade-offs**: If the user unlocks and leaves before the sensor notices them, that absence is missed until the next one.

### Decision 8: password in the system store, tied to the address

**What**: See [contracts.md](contracts.md#stored-password). It is read at launch and on configuration, kept in memory, and passed to `configure` and `browse_start`.

**Trade-offs**: The macOS build is signed ad hoc, so macOS may ask for permission to read the item after an update. If the read is refused or fails, the app shows "enter the password again", and does not retry by itself.

### Decision 9: a seventh Settings page

**What**: *Sensors* (*Sensores*) goes between *Automatic brightness* and *Advanced*, in the same position on both platforms, as `ui_parity.rs` requires. The sidebar grows to seven tiles, and the style guide changes with it.

## Architecture Overview

**Before**: the laptop screen level feeds `follow_raw`, the camera feeds presence, and the update check is the only network use.

**After**: a third input, sensor values, can feed both. It comes from the MQTT handle through each shell's driver.

```text
 server <-- socket --> transport (shell) <-- bytes, effects --> tv_mqtt_* (core)
                                                                     |
                       tv_submit <--- shell driver <--- submit_command (sensor_state)
                           |
                  Core: sensors.rs -> follow_raw      -> existing brightness writes
                                   -> presence verdict -> dims, absence action, keep awake
                           |
                       snapshot -> popup, icon, Settings; next_tick_in_ms -> shell timer
```

### Component Structure

**New Files/Modules:**

Core (`crates/telaviva-core/`)
- `src/mqtt/mod.rs` - handle state, events and effects, JSON input and output
- `src/mqtt/codec.rs` - MQTT 3.1.1 packets and incremental parser
- `src/mqtt/session.rs` - connect, subscribe, keep-alive, backoff
- `src/mqtt/value.rs` - reading values, boolean pairs, availability
- `src/mqtt/browse.rs` - topic list and suggestions
- `src/sensors/mod.rs` - sensor state in the core, clock, next tick
- `src/sensors/settings.rs` - the `sensors` settings object and its validation
- `src/sensors/follow.rs` - mapping, smoothing, hold and fallback for each monitor
- `src/sensors/presence.rs` - sensor presence, credibility and the combined verdict
- `tests/mqtt_contract.rs`, `tests/sensor_follow_contract.rs`, `tests/sensor_presence_contract.rs`, `tests/sensor_settings_contract.rs`

macOS (`native/macos/`)
- `TelaViva/MqttBridge.swift` - wraps the handle
- `TelaViva/MqttDriver.swift` - runs effects and deadlines, plus the `sensor_tick` timer
- `TelaViva/MqttTransport.swift` - `NWConnection` adapter and error mapping
- `TelaViva/SensorPasswordStore.swift` - Keychain
- `TelaViva/SensorSettings.swift` - settings and snapshot models, editing rules
- `TelaViva/SensorsView.swift`, `TelaViva/AddSensorView.swift`, `TelaViva/SensorMappingView.swift`
- `Tests/MqttDriverTests.swift`, `Tests/SensorSettingsTests.swift`, `Tests/SensorMappingTests.swift`, with scripts in `tools/tests/`

Windows (`native/windows/`)
- `Platform/MqttApi.{h,cpp}`, `Platform/MqttDriver.{h,cpp}`, `Platform/IMqttTransport.h`
- `Platform/StreamSocketTransport.{h,cpp}` - `StreamSocket` adapter and error mapping
- `Platform/SensorPasswordStore.{h,cpp}` - Credential Manager
- `Platform/SensorSettings.{h,cpp}` - settings and snapshot models, editing rules
- `TelaViva/SensorsPage.xaml{,.h,.cpp}`, `TelaViva/AddSensorDialog.xaml{,.h,.cpp}`, `TelaViva/SensorPointDialog.xaml{,.h,.cpp}`
- `Tests/mqtt_driver.cpp`, `Tests/sensor_settings.cpp`, `Tests/sensor_mapping.cpp`, `Tests/sensor_password_store.cpp`

Shared
- `tools/tests/mqtt-test-server.py` - small local server for end-to-end checks, standard library only
- `adr/0060-mqtt-sensor-sources.md`

**Modified Files:**
- `crates/telaviva-core/src/core.rs` - new commands and snapshot fields, source choice in `follow_target`, hold in `manual_set`, shared presence effects, camera rules
- `crates/telaviva-core/src/{settings,lock,ffi,lib}.rs` - `sensors` key, `detector_ready`, new exports
- `include/telaviva_core.h`, `crates/telaviva-core/tests/header_contract.rs` - new prototypes
- `crates/telaviva-core/tests/ui_parity.rs` - new page and shared texts
- macOS: `CoreBridge.swift`, `MenuBarController.swift`, `SettingsNavigation.swift`, `SettingsView.swift`, `AmbientBrightnessView.swift`, `MonitorPopup.swift`, `StatusItemIcon.swift`, `Localization.swift`, `Info.plist` (`NSLocalNetworkUsageDescription`), `project.pbxproj`, `packaging/macos/build-app.sh`
- Windows: `JsonCodec`, `SettingsModel`, `AppController`, `SettingsWindow`, `AutomaticBrightnessPage`, `ProtectionPage`, `PopupWindow`, `MonitorCard`, `LineIcon.cpp`, both `Resources.resw`, `TelaViva.vcxproj`
- Docs: `AGENTS.md`, `README.md`, `ARCHITECTURE.md`, `api.md`, `docs/user-guide.md`, `docs/styleguide.md`, `packaging/windows/README.md`, `CHANGELOG.md`

`tools/windows/check-dll-exports.ps1` compares the DLL with the header, so the new functions need no change there.

### Component Relationships

- The driver owns the handle, the transport and the timers, on one serial queue (macOS) or `ThreadExecutor` (Windows). It takes no core lock while calling the handle.
- The core receives the password only in `configure` and `browse_start`, keeps it in memory to build `CONNECT`, and never writes it to the settings, the snapshot or the log. The settings object does hold topics and the server address, so diagnostics must not print it.
- The shells reconfigure the driver when `settings.sensors.server`, `items` or the password changes.

### Data Flow

**Light to brightness**: message → value → `sensor_state` → mapping, filter, 4-point rule → `follow_raw` → existing write queue. The core asks for ticks each second until the movement ends.

**Presence**: message → value → `sensor_state` → credibility → wait → verdict → dims → absence action on ticks.

**Use the current light**: the window opens → `sensor_calibration` active → the user moves the slider (`set_brightness`) → *Save* stores the current sensor value and brightness → `sensor_calibration` inactive. *Cancel* first restores the earlier brightness.

## Implementation Approach

### User Story Mapping

**US-001, US-002: monitors follow a light sensor, without a laptop screen or with the lid closed**
Files: `sensors/follow.rs`, `core.rs`. Testing: core contract tests with no built-in display and with `available: false`.

**US-003: create the mapping**
Files: `SensorMappingView.swift`, `SensorPointDialog`, `AutomaticBrightnessPage`. Testing: editing rules in both shells, dialog checked by hand.

**US-004: each source keeps its mapping**
Files: `sensors/settings.rs`. Testing: switching the source back and forth preserves both.

**US-005: presence without a camera**
Files: `sensors/presence.rs`, `core.rs`. Testing: `camera.mode` stays `disabled` in every sensor-only test.

**US-006: camera and sensor together**
Files: the same. Testing: every cell of the verdict table, and the threshold case that could oscillate.

**US-007: server or sensor offline**
Files: `mqtt/session.rs`, `sensors/*`. Testing: loss in each state never dims or locks; the fallback starts after 30 s.

**US-008: off by default and documented**
Files: docs, ADR 0060. Testing: a default configuration returns no `open` effect.

## Integration Points

- **Depends on**: the brightness write queue, protection levels, the absence action stage, the keep-awake lease and the settings store.
- **Shell hooks**: launch, sleep and wake (`suspend`, `resume`), and quit. Session lock does not stop the driver.
- **Popup**: `presence` replaces the camera line when the source is not the camera. A monitor that follows a sensor shows a caption and keeps its slider.
- **Hardware keys on macOS**: only monitors with `follow_active == "laptop"` pass brightness keys to the system.

## Technical Constraints

- ABI version 1, additive only. Settings schema version 1. Rust 1.75.
- No network use while the feature is off, and never a `PUBLISH`.
- Both platforms in the same change, with en-US and pt-BR strings.
- Logs never contain the address, user, password, topics, sensor names or values. `configure` and `browse_start` payloads are never logged.
- Core time comes only from `at_ms` for the new rules, except the existing keep-awake lease.

## Risks & Mitigations

| Risk | Impact | Mitigation |
|---|---|---|
| Refactoring `presence()` changes camera behavior | High | Move the effects first, with no other change, and require all existing core tests to pass unmodified |
| A sensor that wrongly says "absent" dims in use | Medium | Credible absence, adjustable wait, *Camera and sensor*; the popup slider still raises the brightness |
| macOS asks for the Keychain or the local network again after an update, because of the ad-hoc signature | Medium | Check on a real Mac in Phase 1; clear messages in *Sensors*; documented |
| `StreamSocket` in an unpackaged app behaves differently, or hides certificate errors | Medium | Check first in Phase 1. If it fails, use WinSock with SChannel behind the same `IMqttTransport` |
| Hostile or broken messages | Medium | Size limits, no recursion beyond 4 levels, parser tests with every truncation and random bytes |
| A chatty server while listing topics | Low | Limits on the list, and the session closes with the window |
| macOS code is written on a Windows machine | Medium | The macOS CI runs on every push; the owner runs the hardware checklist |

## Open Questions

None block the plan. Four choices made here go beyond the spec, and the owner can change them:

1. Changes worth less than 4 points of brightness are ignored, and a manual change holds until the light is worth 10 points more or less.
2. Unlocking, or leaving the screensaver, counts as presence until the sensor reports someone again (Decision 7).
3. With both sources, the camera stays off while the sensor detects someone (Decision 5).
4. The app looks for the sensor's online/offline topic by itself, and the user can change it.

## Next Steps

1. Review this architecture.
2. Resolve any open questions.
3. Run `/codeadvisor-dev:plan`.

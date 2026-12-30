# Feature Specification: MQTT sensors as brightness and presence sources

**Feature Branch**: `mqtt-sensor-sources`
**Input**: Owner request in the `/codeadvisor-dev:discover` session of 2026-12-29: connect to an MQTT server, use its numeric sensors to drive automatic brightness through a mapping, and use its boolean sensors to detect presence.

**Status**: discovery settled on 2026-12-30. The owner's decisions are listed in [Clarification Needed](#clarification-needed).

## Context and Understanding

The app has one source for each of its two automatic behaviors:

- **Automatic brightness** follows the brightness of the laptop's built-in screen. The room's light counts only indirectly, when the operating system's adaptive brightness moves that screen. On a computer without a built-in screen (desktop, Mac mini) the switch is disabled, so those users have no automatic brightness at all. With the laptop lid closed, following pauses.
- **Presence** comes from the webcam. It needs a camera, the camera permission, enough light (or an infrared sensor, on Windows only) and a face in view. It uses CPU or GPU time, and turns the camera light on.

People with home automation often already have the missing information on their network: illuminance sensors, and occupancy, motion or mmWave radar sensors. MQTT is the common protocol for publishing it. This feature lets the app read those sensors.

The two uses differ in one important way. The laptop screen is something the user can set during calibration, so today's dialog fixes the monitor and moves the laptop. Room light cannot be set on demand, so the sensor mapping needs its own way of being configured.

The app currently promises that the update check is its only network request, and AGENTS.md requires an ADR for any other network use. This feature adds a second, optional network use.

## Feature Description

### Connection

The user enters the IP address (or host name), port, user name and password of one MQTT server, and turns the connection on. Once it is connected, the app lists what the server is publishing. The connection is off by default, and while it is off the app behaves as today and contacts nothing new. The app only reads: it never publishes anything to the server.

### Sensors

The user adds sensors by choosing a value from that list, or by typing a topic. Each sensor has a name and a type, numeric or boolean, and shows its live value, so the user can see that it is the right one.

### Automatic brightness from a numeric sensor

The *Automatic brightness* page gets one **Brightness source** choice:

- **Off**
- **Laptop screen**: today's behavior and calibration, unchanged
- **Sensor**: numeric MQTT sensors, one chosen for each monitor

Only one source is active, so choosing the sensor turns laptop following off. Each source keeps its own mapping, and switching back needs no new calibration. The sensor source also works on computers without a built-in screen, and with the lid closed.

If a monitor's sensor becomes unavailable, that monitor goes back to how it worked before the sensor source was chosen: it follows the laptop screen again if it did then, and is under manual control otherwise. When the sensor returns, the monitor follows it again.

Each monitor has its own sensor, and several monitors may use the same one. The mapping is per monitor and made of points, as today. Each point pairs a sensor value with a monitor brightness. There are two ways to add a point:

1. **Use the current light.** The dialog shows the live sensor value. The user moves the monitor's brightness slider until it is comfortable, then saves. The point stores both numbers.
2. **Type the values.** The user types the sensor value and the brightness, to prepare for light that is not there now, such as night during the day. Existing points are edited the same way.

```text
Automatic brightness
  Brightness source      ( Off | Laptop screen | Sensor )

  Dell AW3423DW          follows the sensor · now 46%
     Sensor           [ Office light  v ]      now: 142
     Sensor value     Brightness
             5             12%          [Edit] [Remove]
           120             40%          [Edit] [Remove]
           800             85%          [Edit] [Remove]
     [Use the current light…]   [Add values…]
```

Between two points the brightness is interpolated. Below the first point and above the last, it holds that point's brightness.

### Presence from a boolean sensor

The *Protection* page gets a **Presence source** choice:

- **Camera**: today's behavior, and the default
- **Sensor**: the camera is never opened, and its permission is not needed
- **Camera and sensor**: absence counts only when neither detects anyone

A confirmed presence or absence from a sensor has the same effects as one from the camera: dimming and restoring, the absence action (lock or screensaver) and keep awake, each according to its own switch.

## Requirements *(mandatory)*

### Proposed solution

- **US-001**: As a desktop user without a built-in screen, I want my monitors to follow a light sensor in the room, so that I have automatic brightness.
- **US-002**: As a laptop user who works with the lid closed, I want the monitors to keep adapting to the room's light.
- **US-003**: As a user setting up the mapping, I want to save "this light, this brightness" when it feels right, and to type values for light I do not have now.
- **US-004**: As a user who switches between the laptop screen and a sensor, I want each to keep its own mapping.
- **US-005**: As a user with an occupancy sensor, I want presence protection without a camera.
- **US-006**: As a user with both, I want the sensor and the camera to work together, so that the screen does not dim while I am there but out of the camera's view.
- **US-007**: As a user whose server or sensor goes offline, I want automatic brightness to work as it did before I chose the sensor, and my screens never to dim or lock while I am using them.
- **US-008**: As a privacy-minded user, I want this off by default, and documented exactly.

### Functional Requirements

**Connection**

- **FR-001**: The system MUST let the user configure one MQTT server: IP address or host name, port, user name and password (both may be left empty for servers without credentials), and whether the connection is encrypted. An unencrypted connection MUST show a notice, and an encrypted one MUST accept only certificates the operating system trusts. The system MUST offer a connection test that reports success, or the reason for failure in plain words (unreachable, refused credentials, certificate not trusted).
- **FR-002**: The connection MUST be off by default. While it is off, or no server is configured, the app MUST NOT open any connection for this feature.
- **FR-003**: The app MUST only read from the server. It MUST NOT publish messages, including presence, brightness or its own status.
- **FR-004**: The password MUST be stored in the operating system's protected credential storage, never in the settings file. It MUST NOT be shown again after it is saved, and removing the server MUST delete it.
- **FR-005**: The app MUST reconnect by itself after a network loss, a server restart or a wake from sleep, with growing waits between attempts. The current connection state MUST be visible in Settings.

**Sensors**

- **FR-006**: After connecting, the system MUST list the values the server is publishing, and let the user add a sensor by picking it from that list or by typing its topic. For messages with several fields (JSON), the user MUST be able to pick the field. The list MUST NOT depend on a particular publishing system.
- **FR-007**: A sensor MUST show its live value and when it last arrived, before and after it is saved.
- **FR-008**: A numeric sensor MUST accept any finite number, in any unit and range. A message that is not a number MUST be ignored and shown as invalid; it MUST NOT count as zero.
- **FR-009**: A boolean sensor MUST recognize the usual pairs (such as on/off, true/false, 1/0), without regard to letter case, and MUST let the user set which value means "present". Any other value MUST count as unknown, never as absent.
- **FR-010**: The user MUST be able to rename and remove sensors. Removing one that is in use MUST ask for confirmation and say which feature stops.
- **FR-011**: The user MUST be able to choose one numeric sensor for each monitor, and one boolean sensor for presence. Several monitors MAY use the same numeric sensor.

**Automatic brightness**

- **FR-012**: The system MUST offer exactly one active brightness source: off, laptop screen or sensor. Choosing one MUST deactivate the others and keep their mappings; the only exception is the fallback in FR-021. An existing installation MUST keep its current source and calibration after the update.
- **FR-013**: The sensor source MUST be available on computers without a built-in screen, and MUST NOT depend on the lid.
- **FR-014**: Each monitor MUST have its own mapping, tied to its chosen sensor, with at least 2 and at most 32 points. While the sensor source is active, a monitor with no sensor, or with fewer than 2 points, stays under manual control. Selecting another sensor MUST NOT reuse a mapping made for a different one.
- **FR-015**: The system MUST offer both ways of adding a point described above. Canceling a dialog MUST restore the monitor's earlier brightness.
- **FR-016**: The system MUST interpolate between points and hold the first and last brightness outside them. It MUST NOT assume a point at zero, unlike the laptop mapping, so darkness never takes a monitor to 0%.
- **FR-017**: Two points MUST NOT share a sensor value. Brightness MAY fall as the value rises, because some sensors report less in brighter light.
- **FR-018**: Small or brief changes in the reading MUST NOT make the brightness flicker or oscillate. A lasting change MUST be reached gradually, without a stream of commands to the monitor.
- **FR-019**: A manual brightness change, from the slider or the keys, MUST take effect on a monitor that follows a sensor, and MUST hold until the light changes noticeably; then following resumes.
- **FR-020**: Protection MUST take precedence over the sensor. While a screen is dimmed, sensor changes MUST NOT raise it, and on return it MUST go to the brightness for the current light.
- **FR-021**: If a monitor's sensor becomes unavailable, that monitor MUST go back to how it worked before the sensor source was chosen. If the source was the laptop screen, and the monitor is calibrated for it, the monitor MUST follow the laptop screen under today's rules. Otherwise it MUST keep its last brightness under manual control. An interruption shorter than 30 seconds, such as a reconnection, MUST NOT trigger the fallback. When a valid value arrives, the monitor MUST follow its sensor again. Settings and the popup MUST show that the fallback is in use.
- **FR-022**: The sensor source MUST drive external monitors only. The laptop's built-in screen stays under the operating system's control.

**Presence**

- **FR-023**: The system MUST let the user choose the presence source: camera (default), sensor, or both.
- **FR-024**: With the sensor as the only source, the app MUST NOT open the camera or ask for its permission.
- **FR-025**: With both, presence from either MUST count as present, and absence MUST need both. If one is unknown or unavailable, the other MUST decide alone.
- **FR-026**: Absence reported by the sensor MUST last for a time the user sets before it is confirmed: 0 to 600 seconds, 5 by default. Presence MUST take effect at once.
- **FR-027**: Loss of the connection, a sensor reported offline, an invalid value or no value yet MUST count as unknown. Unknown MUST never dim, lock or start the screensaver, and MUST release a dim that the sensor caused and a keep-awake request it sustains, as a camera failure does today.
- **FR-027a**: An "absent" value that may be old MUST NOT count by itself. After the user unlocks the session or leaves a screensaver, the sensor's absence MUST NOT count until it has reported presence again, so a stuck sensor can never lock the user out repeatedly (added in design, 2026-12-30).
- **FR-028**: Silence alone MUST NOT count as a failure, because many sensors publish only when their value changes.
- **FR-029**: A confirmed absence from the sensor MUST be able to trigger the absence action and release keep awake, under the same switches and waits as the camera. Only the origin of the detection changes, not what follows from it. The app MUST never unlock the session or wake the computer because of a sensor.
- **FR-030**: Conditions that exist to save the camera MUST NOT stop the sensor: the battery suspension, the brightness threshold, low light, and the lid rule for the built-in camera. Session lock and display sleep keep their current effects.

**Interface, privacy and compatibility**

- **FR-031**: The popup MUST show presence from its actual source, not as a camera status when the camera is not in use, and MUST show when a monitor follows a sensor. A sensor or server problem MUST be visible there when an active feature depends on it.
- **FR-032**: Server and sensor settings MUST live on a new Settings page, *Sensors* (*Sensores* in pt-BR). The source choices live on the *Automatic brightness* and *Protection* pages, and lead to the *Sensors* page when no suitable sensor exists.
- **FR-033**: The feature MUST ship on macOS and Windows together, with equivalent behavior, strings in en-US and pt-BR, and tests on each.
- **FR-034**: Diagnostic logs MUST record connection changes and source decisions, but MUST NOT contain the server address, user name, password, topics, sensor names or message contents.
- **FR-035**: An ADR MUST record the new network use, and every statement that the update check is the only network request MUST be updated: `AGENTS.md`, `README.md`, `docs/user-guide.md` and `packaging/windows/README.md`.
- **FR-036**: Updating MUST keep all existing settings.

## Success Criteria *(mandatory)*

### Measurable Outcomes

- **SC-001**: With a reachable server, a user can go from no configuration to a monitor following a sensor, with two points, in under 5 minutes and without leaving Settings.
- **SC-002**: After a lasting change of light worth at least 4 points of mapped brightness, a following monitor reaches the mapped brightness (±1 percentage point) within 10 seconds of the message.
- **SC-003**: With a reading that fluctuates by ±5% around a fixed value for 10 minutes, the brightness does not visibly oscillate.
- **SC-004**: At a sensor value of 0, a monitor whose first point is 12% stays at 12%.
- **SC-005**: With the sensor as the only presence source, screens start to dim within 2 seconds after the absence wait ends, and start to restore within 2 seconds of a "present" message. The camera never opens.
- **SC-006**: Stopping the server, unplugging the network or taking the sensor offline never dims a screen, locks the session or starts the screensaver, in every presence source mode that uses the sensor.
- **SC-007**: After the server returns, or the computer wakes, the app is using sensor values again within 60 seconds, without user action.
- **SC-008**: With the feature off, the app opens no new connection, and all existing brightness and presence tests pass unchanged.
- **SC-009**: The password appears in no settings file and no log, on either platform.
- **SC-010**: A settings file from version 0.1.9 with laptop following on and calibrated behaves the same after the update.
- **SC-011**: On a laptop that followed its screen before the sensor source was chosen, stopping the server makes the calibrated monitors follow the laptop screen again within 60 seconds. On a desktop, the monitors keep their brightness and the slider works. In both cases, sensor following resumes when the server returns.
- **SC-012**: With two monitors on different sensors, a change in one sensor changes only its own monitor.

## Clarification Needed

None open. The owner's decisions of 2026-12-30:

- **D1 — Configuration layout.** One source choice on *Automatic brightness*, mapping points added from the current light or typed, and a new *Sensors* page for the server and sensors. If a sensor becomes unavailable, automatic brightness goes back to how it worked before the sensor was chosen (FR-021).
- **D2 — Camera and sensor together.** The user chooses camera, sensor or both; with both, absence needs both to agree.
- **D3 — Manual adjustment while following a sensor.** It holds until the light changes noticeably. Today a monitor that follows the laptop hides its slider, and its brightness keys control the laptop screen; copying that would leave a desktop user with no way to adjust the monitor.
- **D4 — Finding sensors.** The user enters the server's IP address, port, user name and password, and the app then lists what it publishes. Typing a topic stays available.
- **D5 — Number of sensors.** One light sensor per monitor, and one presence sensor.
- **D6 — Wait before the sensor's absence counts.** The user sets it, 0 to 600 seconds, 5 by default.
- **D7 — Lock and keep awake from a sensor.** Both follow the detection as they do with the camera; only its origin changes.
- **D8 — Connection security.** Encrypted and unencrypted connections, with a notice on the unencrypted one. Encrypted connections accept only certificates the operating system trusts.

Stated to the owner as assumptions, with no objection:

- The connection is off by default, there is one server at a time, and the app never publishes to it.
- Loss of a presence sensor counts as unknown, which never dims or locks.
- The pauses that exist to save the camera do not apply to the sensor.
- The sensors drive external monitors only.

Chosen while recording the answers, and open to change in design:

- The fallback in D1 is for brightness only. With the sensor as the only presence source, losing it does not open the camera, because the user chose not to use it. A user who wants the camera as a backup chooses *Camera and sensor*, where the camera decides alone while the sensor is unknown (FR-025).
- The 30-second tolerance before the fallback avoids brightness jumps on short interruptions.
- Client certificates and connections over WebSocket are out of scope.

## Notes

For the design step:

- **The current mapping cannot be reused as is.** It is limited to 0 to 100 on the input side, always starts at (0, 0), and cannot decrease (`crates/telaviva-core/src/core.rs:2609`, `crates/telaviva-core/src/settings.rs:197`). Perceived light is closer to logarithmic, and illuminance can span 0 to over 10,000, so design should check whether linear interpolation between points feels right.
- **Following is tied to the built-in screen.** It needs that screen available, and stops while protection dims it (`core.rs:2153`). A sensor source must not inherit those conditions, but the fallback to the laptop screen must.
- **The fallback needs a remembered source.** Today a single switch says whether laptop following is on (`settings.rs:97`). Choosing the sensor must not lose that answer. The fallback is per monitor, so one monitor can follow its sensor while another follows the laptop screen.
- **Presence is tied to the camera.** The core accepts presence only as a camera observation, and an absence only while the camera is in face mode (`core.rs:951`, `core.rs:1066`). The brightness effects also depend on the battery and brightness-threshold rules (`core.rs:1404`), which FR-030 excludes for the sensor.
- **Unknown versus offline.** Servers can deliver the last known value on connection, and many sensors announce whether they are online. Design must use both where available, since silence is not a failure (FR-028), and decide what to do with an old value when nothing announces the sensor's state.
- **Settings downgrade.** The settings file rejects unknown fields, so an older build that reads a file with new keys resets every setting (ADR 0048). Design must choose between new keys, as earlier features did, and a separate file.
- **No credential storage exists today** in either shell.
- **macOS local network access.** Recent macOS versions can ask for permission before an app reaches devices on the local network, and `Info.plist` has no text for it. Design must verify this and define what the user sees if they refuse.
- **Dependencies** must be open source with their licenses retained. The core has no networking, encryption or asynchronous code today, and ADR 0026 rejected an HTTP client in the core, so where the connection lives is a real design decision.
- **Security.** Anyone who can publish to the server can dim the screens, lock the session or keep the computer awake. They can never unlock it. The user guide must say so. Messages are untrusted input and need size limits.
- **The publishing system is not known.** The owner did not name one, so the list must work with any. Home Assistant does not publish its own entities over MQTT by default, so the user guide should say so. Some servers also restrict what a user may list, and then typing the topic is the only way.

Testing: cover mapping, source selection, combined presence and unknown states with automated tests in the core. Cover connection, reconnection, credentials and invalid messages against a local test server on both platforms. Check real sensors, sleep and wake, and flicker by hand.

# Feature Specification: Home Assistant sensors

**Feature Branch**: `home-assistant-sensors`
**Input**: Owner request of 2027-01-01: replace the MQTT integration with a Home Assistant integration, where the user enters the server address and an API token and picks sensors from a list; automatic brightness is off while a sensor is working and comes back when the sensor goes away. The owner delegated the open decisions.

## Context and Understanding

The MQTT sensor sources ([ADR 0060](../../../adr/0060-mqtt-sensor-sources.md), never published) only see devices that publish on the MQTT server. In the owner's installation the light sensor is a Zigbee device connected straight to Home Assistant, so it never reaches MQTT and cannot be added. The topic list is also hard to use: it shows raw topics and configuration fields instead of sensor names.

Home Assistant already knows every device, with the names the user sees in its dashboard. Reading from Home Assistant solves both problems.

## Feature Description

The user turns on *Connect to Home Assistant*, enters the address and a long-lived access token, and tests the connection. *Add sensor* lists the light, occupancy, motion and presence entities by their Home Assistant names with their current values. A light sensor can set the brightness of each external monitor; an occupancy sensor can give presence, alone or with the camera. The app only reads.

## Requirements

### User stories

- **US-001**: As a user, I connect the app to my Home Assistant with its address and a token.
- **US-002**: As a user, I pick a sensor from a list that shows the same names as Home Assistant.
- **US-003**: As a user, a light sensor sets my monitors' brightness.
- **US-004**: As a user, an occupancy sensor tells the app whether I am there.
- **US-005**: As a user, automatic brightness steps aside while the sensor works, and comes back when the sensor goes away.

### Functional requirements

Connection

- **FR-001**: The feature MUST be off by default. With it off, the app MUST NOT open any connection to Home Assistant.
- **FR-002**: The user MUST be able to enter an address as host, host and port, or `http`/`https` URL. Without a scheme the app MUST use `http` and port 8123.
- **FR-003**: The app MUST keep the token only in the system credential store, keyed by the server's scheme, host and port. It MUST NOT write it to the settings or the logs, and MUST NOT send it to any other address.
- **FR-004**: The app MUST warn that the token travels unencrypted when the address is `http`.
- **FR-005**: The app MUST check HTTPS certificates with the operating system and MUST NOT offer a way to skip the check.
- **FR-006**: The app MUST only read: it MUST NOT call services or change anything in Home Assistant.
- **FR-007**: When the server refuses the token, the app MUST say so and MUST NOT try again until the user changes the address or token or asks for a test, so that Home Assistant does not ban the computer.
- **FR-008**: After other connection failures the app MUST retry by itself, and MUST notice a dead connection within 40 seconds.
- **FR-009**: The settings screen MUST explain where to create the token and recommend a non-administrator user made for the app, because a token can do everything its user can.

Choosing sensors

- **FR-010**: The list MUST show each entity's friendly name, current value with unit, and entity ID as secondary text.
- **FR-011**: By default the list MUST show only light entities (`device_class` illuminance or unit `lx`), occupancy, motion and presence entities, people and toggle helpers. A *Show all* option MUST reveal every numeric and on/off entity.
- **FR-012**: The search MUST match name, entity ID and value.
- **FR-013**: The user MUST be able to type an entity ID that is not listed.
- **FR-014**: The name field MUST be filled with the entity's friendly name, and the sensor type MUST come from the entity, with no type or value mapping to fill.
- **FR-015**: `person` and `device_tracker` entities count as present only in the `home` state.

Brightness and presence

- **FR-016**: The existing rules for mapping points, manual changes, presence sources, absence wait and credibility of an "absent" reading MUST keep working as with MQTT.
- **FR-017**: An `unavailable` entity, an entity that does not exist, or a lost connection MUST count as the sensor being unavailable. An `unknown` state MUST count as waiting.
- **FR-018**: While a monitor follows a working sensor, the app's automatic brightness (following the laptop screen) MUST be off for that monitor.
- **FR-019**: When the sensor stays unavailable for 30 seconds, or is removed, the monitor MUST return to how it worked before the sensor source was chosen. When the sensor returns, the monitor MUST follow it again.

Replacement

- **FR-020**: The MQTT code, screens, strings and documentation MUST be removed. No migration is needed, because the MQTT version was never published; other settings MUST survive the update.

## Success Criteria

- **SC-001**: With a correct address and token, the connection test succeeds within 5 seconds on a local network.
- **SC-002**: A user finds a light sensor in the list by the name shown in Home Assistant, and adds it without typing.
- **SC-003**: A change in Home Assistant reaches the app within 2 seconds.
- **SC-004**: With the feature idle (no value changing), the app exchanges at most one small message pair every 30 seconds.
- **SC-005**: No log line contains the token, the address, entity IDs, names or values.

## Decisions taken for the owner

1. **Replace, not add.** One integration only. MQTT devices still work through Home Assistant.
2. **Automatic brightness** means the app's own (laptop screen following). The operating system's adaptive brightness of a built-in screen and the monitor's own menu settings are not touched; the app cannot restore them reliably.
3. **No discovery of the server** on the network in this version: the user types the address.
4. **No device or area columns**: the friendly name is what Home Assistant shows.
5. **Version 0.3.0**, so the new build is told apart from the unpublished 0.2.0.

## Notes

- A token gives the same access as its user. Home Assistant has no read-only token.
- Hardware and real-server checks stay with the owner (checklist under `validation/`).

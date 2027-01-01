# ADR-0061: Read brightness and presence sensors from a Home Assistant server

**Status:** Accepted
**Date:** 2027-01-01
**Feature:** home-assistant-sensors
**Spec:** [Spec](../specs/archived/home-assistant-sensors/spec.md), [Architecture](../specs/archived/home-assistant-sensors/architecture.md), [Contracts](../specs/archived/home-assistant-sensors/contracts.md)

## Context

AGENTS.md says the app's network uses are the update check and, when the user turns it on, one optional sensor connection, and that any other network use needs an ADR. [ADR 0060](0060-mqtt-sensor-sources.md) chose a read-only connection to one MQTT server for the sensors. It was accepted but never published, and this decision replaces it.

MQTT only sees devices that publish to the MQTT server. A light sensor paired directly with Home Assistant, for example over Zigbee, never reaches MQTT, so it cannot be used. The MQTT topic list also shows raw topics and fields instead of the names the user sees.

Home Assistant already knows every device, under the names its dashboard shows. The app will read from Home Assistant instead. The sensor mapping, the presence rules, the brightness following, the screens and the credential storage stay as they are.

## Decision

1. **This is the app's second network use, and it is off by default.** With the feature off, the app opens no connection to Home Assistant. It replaces the MQTT connection of ADR 0060. MQTT devices still work, through Home Assistant.
2. **The app only reads.** Over the WebSocket API it sends `auth`, `subscribe_entities`, `get_states` and `ping`, and nothing else. It never calls a service and never changes anything in Home Assistant.
3. **The WebSocket API, not REST polling.**
   - `subscribe_entities` with the chosen entity IDs pushes only those entities, so an idle connection costs one ping every 30 seconds.
   - REST would need a poll about every second to meet the 2-second update target.
   - `subscribe_trigger` and the REST event stream do not work for non-administrator users, so they are not used.
4. **The protocol and the rules are in the Rust core, which does no I/O.** The core holds the protocol, the entity list, the address rules, the reading of states, and the presence and brightness rules. It is driven through a `tv_ha_*` handle that follows the pattern of the former `tv_mqtt_*` handle: events in, effects out, and the shell runs the timers.
5. **Each shell opens the WebSocket with operating system facilities.** macOS uses Network.framework with `NWProtocolWebSocket`. Windows uses `Windows.Networking.Sockets.MessageWebSocket`. The core receives whole text messages, so it needs no framing code. HTTPS certificates are checked by the operating system. No new dependency is added.
6. **The address is one normalized string.** The user may type a host, a host and port, or an `http` or `https` URL. Without a scheme the app uses `http` and port 8123. The core normalizes the text, so both shells behave alike. Finding the server on the network is not done in this version.
7. **The access token is kept only in the system credential store.**
   - macOS uses the Keychain and Windows uses Credential Manager. Each entry is keyed by the normalized address.
   - The token is never written to `settings.json` or to logs. It is sent only to its own address, except on Windows, where a redirect on the handshake can move it (see Consequences).
   - The entry is deleted when the address changes or the server is removed.
   - With an `http` address the app warns that the token travels unencrypted. No setting skips the certificate check.
8. **No retry after a refused token.** Home Assistant can ban an address after failed logins. When it refuses the token, the core stays disconnected until the address or the token changes or a test succeeds, and the app says so. Other failures retry with the delays of ADR 0060: 1, 2, 5, 10 and 20 seconds, then every 30 seconds. TLS and subscription refusals wait 300 seconds.
9. **An absence must be credible.**
   - The first state received after a subscription is not live, as a retained MQTT message was not. A state change received on the connection is live.
   - The rule of ADR 0060 decision 7 stays: an "absent" reading counts only when it is credible.
   - An unavailable entity, a missing entity or a lost connection counts as the sensor being unavailable, never as absence.
10. **The names come from Home Assistant.**
    - The list shows each entity's friendly name, its current value with its unit, and its entity ID.
    - By default it shows light, occupancy, motion and presence entities, people and toggle helpers. A *Show all* option also reveals the other entities of the domains `sensor`, `number` and `input_number` (numbers), and `binary_sensor` and `device_tracker` (on/off); switches and lights are never listed.
    - The core filters and orders the list and makes no registry calls. It holds at most 1000 entities.
11. **Replace without migration.** The MQTT build was never published, so no migration is needed. A `sensors` object that holds the removed MQTT fields fails the strict parsing and falls back to the default for `sensors` only. The other settings survive.

## Alternatives Considered

- **Keep MQTT and add Home Assistant as a second source.** Rejected. The owner chose one integration that replaces MQTT.
- **REST polling of the states.** Rejected. It needs about one request per second to meet the 2-second update target, and it costs more while the app is idle.
- **`subscribe_trigger` and the REST event stream.** Rejected. Neither works for non-administrator users, and the app recommends one.
- **Finding the server on the network.** Not in this version. The user types the address.
- **A read-only token.** Not available. Home Assistant has none, so the app's read-only rule is enforced in its code.

## Consequences

- **A token has the full rights of its user.** A stolen token can do whatever its user can do. The token stays in the system store and is never logged, the app never calls a service, and the settings screen recommends a user made for the app that is not an administrator.
- **`http` sends the token unencrypted.** The app warns about it. `https` encrypts the connection, and the operating system checks its certificate.
- **Home Assistant 2022.4 or later is required.**
- **An absence can be missed at first.** After launch, or after a sensor change, an absence counts only once the sensor is credible (decision 9).
- **Two connections for a short time.** While the add-sensor window or a connection test is open, Home Assistant sees a second connection from the app.
- **One socket adapter per platform.** The protocol is shared in the core, but each shell owns its WebSocket code, as it did for the MQTT transport.
- **Network rule updated.** The network rule in AGENTS.md, the user guide and the README are updated in the same change, and the app's second network use is the Home Assistant connection.
- **Known limitation: Windows follows a redirect on the handshake.** On Windows the system WebSocket follows an HTTP redirect on the handshake to an `http://` address, and would send the token there if that address answered like a Home Assistant server. Only the configured server, or someone able to answer for it (on-path on plain `http`), can send such a redirect. The WinRT API offers no way to refuse it, and refusing it would need the transport rewritten on WinHTTP.

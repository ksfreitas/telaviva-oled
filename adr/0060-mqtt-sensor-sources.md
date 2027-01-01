# ADR-0060: Read brightness and presence sensors from one MQTT server

**Status:** Superseded by [ADR-0061](0061-home-assistant-sensors.md)
**Date:** 2026-12-30
**Feature:** mqtt-sensor-sources
**Spec:** [Spec](../specs/archived/mqtt-sensor-sources/spec.md), [Architecture](../specs/archived/mqtt-sensor-sources/architecture.md), [Contracts](../specs/archived/mqtt-sensor-sources/contracts.md)

## Context

AGENTS.md says the update check is the only network request the app makes, and that other network use needs an ADR. ADR 0026 recorded the update check, and ADR 0048 changed when it runs.

The app will read numeric and boolean sensors from one MQTT server that the user configures. A numeric sensor, such as a light sensor, sets monitor brightness. A boolean sensor gives presence, alone or together with the camera. This makes MQTT the app's second network use, so it needs its own decision.

## Decision

1. **This is the app's second network use, and it is off by default.** With the feature off, the app makes no MQTT connection.
2. **The app only reads.**
   - It sends only `CONNECT`, `SUBSCRIBE`, `PINGREQ` and `DISCONNECT`. It never sends `PUBLISH`, and it sets no last will.
   - The main session subscribes only to the configured topics and their availability topics.
   - Listing topics uses a second, temporary session that subscribes to `#`. It exists only while the add-sensor window or a connection test is open.
3. **The protocol and the rules are in the Rust core, which does no I/O.**
   - The core holds the MQTT 3.1.1 subset, the reading of values, the mapping, the smoothing and the presence rules.
   - It takes bytes and events and returns effects, through a new `tv_mqtt_*` handle that follows the pattern of `tv_controls_*`.
   - The core has no timers. The shell passes the time, from a clock that stops during sleep, and runs the deadlines the core returns.
4. **Each shell opens the socket with operating system facilities.**
   - macOS uses Network.framework. Windows uses `Windows.Networking.Sockets.StreamSocket`.
   - TLS 1.2 or later, when the user turns it on, uses the operating system's certificate check.
5. **No new third-party dependency is added.**
6. **The password is kept in the system store, never in the settings.**
   - macOS uses the Keychain, and Windows uses Credential Manager.
   - Each entry is keyed by host and port, so a password is never sent to another server after an address change.
   - The password is read at launch and when the server is configured, kept in memory, and passed in the `configure` and `browse_start` events. It is never written to `settings.json` or to logs. Logs never contain the server address, user name, topics, sensor names or values either.
   - On macOS, the ad-hoc signature may make the system ask for permission again after an update. If the read fails, the app asks for the password again and does not retry by itself.
7. **An absent reading must be credible.**
   - An "absent" value counts only when it is credible. After launch or a change of sensor, it needs a live message or an earlier "present". A message is live unless it was retained. After an unlock, or the end of a screensaver, it needs a new "present".
   - Until then the state stays unknown, and it does not count as absence.
   - Servers keep the last value of a sensor even when its battery is dead. Without this rule, a sensor stuck on "absent" would lock the session again seconds after each unlock, and the user could not reach Settings to turn it off. The rule is in architecture Decision 7 and in the state transitions of `contracts.md`.

## Alternatives Considered

- **rumqttc.** Rejected. It always brings in `tokio`, does not resubscribe after a reconnect, and hides a refused subscription.
- **A Rust MQTT client with native-tls in the core.** Rejected. It needs Rust 1.80, and 1.85 for its macOS dependencies, while the workspace's target is 1.75. It puts a TLS stack in the core, which ADR 0026 already rejected for the update check. Its macOS backend uses Secure Transport, which is limited to TLS 1.2 for clients.
- **A third crate and DLL on Windows.** Rejected. It adds build, packaging and export work, and ADR 0017 chose two Rust DLLs. It gives no benefit.

## Consequences

- **Anyone who can publish to the server can affect the screens.** They can dim the screens, lock the session, or keep the computer awake while the keep-awake option is on. They cannot unlock the session, because the app never unlocks it.
- **Traffic is not encrypted by default.** TLS is off by default, so MQTT traffic is plain unless the user turns TLS on.
- **Absence can be missed.** If the user unlocks and leaves before the sensor reports the absence, that absence is missed until the next one.
- **Two connections for a short time.** While the add-sensor window or a connection test is open, the server sees two connections from the app.
- **A small protocol subset to maintain.** The project maintains the MQTT 3.1.1 subset itself, with four packets sent and four received. Each platform needs its own transport adapter.
- **An older build resets settings that use the new key.** The `sensors` object is written only when it differs from its default, so users who do not use the feature are not affected. A user who uses it and then installs an older build loses their settings: that build renames `settings.json` to `settings.json.corrupt` and resets every setting, as ADR 0048 describes for unknown keys. The CHANGELOG entry must say so.

# Architecture: Home Assistant sensors

**Feature**: home-assistant-sensors **Date**: 2027-01-01 **Branch**: home-assistant-sensors **Specs**: [spec.md](spec.md)

## Summary

The MQTT transport is replaced by a client of the Home Assistant WebSocket API. The protocol stays in the Rust core, which does no I/O; each shell opens the WebSocket with the operating system. The sensor mapping, presence rules, brightness following, screens and credential storage are reused.

## Technical Context

**Stack**: Rust core (1.75), SwiftUI/AppKit, WinUI 3 C++/WinRT. **Dependencies**: none new. **Storage**: `settings.json` and the system credential store. **Testing**: Rust contract tests, native tests, end-to-end tests against a Node fake Home Assistant without packages.

## Technical Decisions

### Decision 1: WebSocket API, not REST polling
`subscribe_entities` with `entity_ids` pushes only the chosen entities, so the idle cost is a ping every 30 s. REST would need polling every second to meet SC-003. It works for non-administrator users; `subscribe_trigger` and the REST event stream do not.

### Decision 2: The operating system does WebSocket
macOS uses Network.framework with `NWProtocolWebSocket` (which keeps the existing `NWConnection` adapter and is not subject to App Transport Security). Windows uses `Windows.Networking.Sockets.MessageWebSocket`. The core sees whole text messages, so no framing code and no new dependency. Certificate checks are the system's.

### Decision 3: The core keeps the driver pattern
`tv_ha_*` replaces `tv_mqtt_*` with the same shape: events in, effects out, shell timers. Effects carry text instead of hex bytes.

### Decision 4: Liveness instead of retained messages
The first snapshot after a subscription is "not live", like an MQTT retained message; a later state change is live. The presence rules that protect against a dead sensor locking the session stay unchanged.

### Decision 5: No retry after a refused token
Home Assistant can ban an address after failed logins. The core remembers the refused address and token and stays disconnected until one of them changes or a test succeeds.

### Decision 6: One address string
The settings hold a normalized URL; the core normalizes what the user types (`normalize_url`), so both shells behave alike. The token is keyed by that URL.

### Decision 7: Names come from `friendly_name`
No registry calls. The list is filtered and ordered by the core.

### Decision 8: Replace without migration
MQTT settings in an existing `settings.json` fail the strict `sensors` parsing, which already falls back to the default for `sensors` only. A test pins this.

## Component Structure

**New**

- `crates/telaviva-core/src/ha/{mod,session,browse,url}.rs` - driver, session, entity list, address rules.
- `crates/telaviva-core/tests/ha_contract.rs`
- `native/macos/TelaViva/{HaBridge,HaTransport,HaDriver}.swift` (replace the `Mqtt*` files) and their tests.
- `native/windows/Platform/{HaApi,HaDriver,IHaTransport,WebSocketTransport}` (replace the `Mqtt*` and `StreamSocketTransport` files) and `Tests/ha_{driver,end_to_end,transport}.cpp`.
- `tools/tests/ha-test-server.mjs`, `test-ha-driver.sh`, `test-ha-end-to-end.sh`.

**Modified**

- `sensors/{mod,settings}.rs`, `ffi.rs`, `include/telaviva_core.h`: new words, settings shape and ABI.
- Both shells: settings mirror, server section, add-sensor dialog, token store, strings.
- `Uninstall-TelaVivaOLED.ps1`: removes the new and the old credential prefixes.
- CI workflows, `README.md`, `docs/user-guide.md`, `docs/styleguide.md`, `ARCHITECTURE.md`, `api.md`, `AGENTS.md`, `CHANGELOG.md`, `adr/0061`, version files.

**Removed**: `crates/telaviva-core/src/mqtt/`, `tests/mqtt_contract.rs`, `Mqtt*` shell files and tests, `tools/tests/mqtt-*` scripts.

## Data Flow

`settings` + token → `configure` → effects `open`/`send` → WebSocket → `tv_ha_receive` → `submit_command sensor_state` → core policy → monitor targets and presence (unchanged).

## Implementation Approach

| Story | Files | Testing |
|---|---|---|
| US-001 | `ha/`, transports, server section, token store | contract tests, transport and end-to-end tests |
| US-002 | `ha/browse.rs`, add-sensor dialog | contract tests, UI parity and string tests |
| US-003, US-004 | existing `sensors/follow.rs`, `presence.rs` | existing contract tests adapted |
| US-005 | existing fallback | contract test that follow is off while the sensor works and returns after 30 s |

## Risks & Mitigations

| Risk | Impact | Mitigation |
|---|---|---|
| No macOS build on the development PC | Swift errors found late | macOS CI runs on every push of the branch |
| A token grants full user rights | Misuse if stolen | Credential store only, never logged, non-admin user recommended, app never calls services |
| Large `get_states` answer | Memory, refused message | 16 MiB cap, list capped at 1000 |
| MQTT leftovers in docs or scripts | Confusion | A final search for `mqtt` is part of the plan |

## Open Questions

None.

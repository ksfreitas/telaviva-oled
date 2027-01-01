# Contracts: Home Assistant sensors

**Specs**: [spec.md](spec.md) **Architecture**: [architecture.md](architecture.md)

This document lists what changes from the [MQTT contracts](../mqtt-sensor-sources/contracts.md). Anything not listed here (monitors, curves, presence source, absence wait, `sensor_state`, `sensor_tick`, `sensor_calibration`, snapshot shape, presence and following state machines) keeps its current rule. All JSON is UTF-8 and rejects unknown fields. ABI stays at version 1: the `tv_mqtt_*` functions were never published and are removed.

## `settings.sensors`

```json
{
  "server": { "enabled": true, "url": "http://homeassistant.local:8123" },
  "items": [
    { "id": "s-1f3a", "name": "Office light", "kind": "numeric", "entity_id": "sensor.office_illuminance" },
    { "id": "s-88c0", "name": "Desk radar", "kind": "boolean", "entity_id": "binary_sensor.desk_occupancy" }
  ],
  "brightness_enabled": true,
  "monitors": {},
  "presence_source": "camera",
  "presence_sensor_id": null,
  "absence_wait_s": 5
}
```

| Field | Rule | Default |
|---|---|---|
| `server.enabled` | boolean | `false` |
| `server.url` | `""`, or the normalized form below; required when `enabled`; at most 300 bytes | `""` |
| `items[].entity_id` | `<domain>.<object>`, both `[a-z0-9_]+`, at most 255 bytes | |
| `items[].kind` | `numeric`: domain `sensor`, `number` or `input_number`. `boolean`: domain `binary_sensor`, `input_boolean`, `person` or `device_tracker` | |

`id`, `name` and the list limits (32 items, 48 KiB) do not change. The fields `host`, `port`, `username`, `tls`, `topic`, `field`, `availability_topic`, `present` and `absent` are removed.

### Normalized address

`http://host[:port]` or `https://host[:port]`: lower-case scheme and host, no user info, path, query or fragment. IPv6 hosts are in brackets. A port equal to the scheme's default (80, 443) is left out.

Input rules (`normalize_url`): surrounding spaces and one trailing `/` are ignored. Without a scheme, the scheme is `http` and the port is 8123 unless given. With a scheme and no port, the scheme's default port applies. `ws`/`wss`, any path other than `/`, user info, a query or a fragment are refused.

The WebSocket address is the normalized address with `ws` or `wss` instead of `http` or `https`, plus `/api/websocket`.

## Stored token

| Platform | Store | Key |
|---|---|---|
| macOS | Keychain, generic password | service `com.telaviva.oled.homeassistant`, account `<normalized url>` |
| Windows | Credential Manager, `CRED_TYPE_GENERIC`, `CRED_PERSIST_LOCAL_MACHINE` | target `TelaVivaOLED/homeassistant/<normalized url>` |

At most 2048 UTF-8 bytes. Changing the address, or removing the server, deletes the old entry.

## Core handle (`telaviva_core.h`)

```c
typedef struct TvHa TvHa;
int32_t tv_ha_create(uint32_t abi_version, TvHa **out_ha);
int32_t tv_ha_step(TvHa *ha, const uint8_t *event, size_t event_len, TvBuffer *out);
int32_t tv_ha_receive(TvHa *ha, uint64_t connection, uint64_t now_ms,
                      const uint8_t *data, size_t data_len, TvBuffer *out);
void tv_ha_destroy(TvHa *ha);
```

Same rules as the removed `tv_mqtt_*`. `tv_ha_receive` takes **one complete WebSocket text message**, at most 16 MiB. An event for `tv_ha_step` is at most 64 KiB.

### Events (all carry `now_ms`)

| `type` | Fields | Meaning |
|---|---|---|
| `configure` | `server`, `token`, `items` | Configuration of the main session. `enabled: false` stops it. |
| `browse_start` | `url`, `token` | Opens a temporary session that reads all entities once. Also the connection test. |
| `browse_stop` | | Closes it and forgets the list. |
| `browse_list` | | Returns the current list in `browse`. |
| `normalize_url` | `text` | Returns `url`: the normalized address, or null when the input is refused. |
| `opened` | `connection` | The WebSocket is open. |
| `closed` | `connection`, `error` | The WebSocket failed or closed. `error` is a transport code or null. |
| `tick`, `suspend`, `resume` | | As before. |

### Output of `step` and `receive`

```json
{ "effects": [
    { "type": "open", "connection": 7, "url": "ws://homeassistant.local:8123/api/websocket" },
    { "type": "send", "connection": 7, "text": "{\"type\":\"ping\",\"id\":3}" },
    { "type": "close", "connection": 7 },
    { "type": "submit_command", "command_json": "{\"type\":\"sensor_state\"}" } ],
  "next_deadline_ms": 150500,
  "browse": null,
  "url": null }
```

### `browse`, after `browse_list`

```json
{ "state": "connected", "error": null, "truncated": false,
  "entities": [
    { "entity_id": "sensor.office_illuminance", "name": "Office light", "kind": "numeric",
      "device_class": "illuminance", "unit": "lx", "text": "52", "relevant": true } ] }
```

- `state`: `connecting`, `connected` (the list is ready) or `failed`. The temporary session is one-shot: it closes its connection after the list, and does not retry.
- Listed: `numeric` entities whose state is a finite number or that have a `unit_of_measurement`; `boolean` entities of the four domains.
- `name`: `friendly_name`, else the entity ID. `name` is cut at 64 characters on a character boundary, `text` and `unit` too.
- `relevant`: numeric with `device_class` `illuminance` or unit `lx`; `binary_sensor` with `device_class` `occupancy`, `motion` or `presence`; every `person` and `input_boolean`.
- Order: relevant first, then `name` ignoring case, then `entity_id`.
- At most 1000 entities (relevant ones are kept first); `truncated` is true when some were left out.

## Home Assistant protocol

WebSocket API only. The app sends `auth`, `subscribe_entities`, `get_states` and `ping`, and nothing else.

1. Server `auth_required` → client `{"type":"auth","access_token":"…"}`.
2. Server `auth_ok` → the session is `connected`. `auth_invalid` → error `auth`, close, no retry (FR-007).
3. Main session with at least one item: `{"id":N,"type":"subscribe_entities","entity_ids":[…]}` (unique IDs). With no item it MUST NOT send the command, because an empty filter means every entity.
4. Events: `{"id":N,"type":"event","event":{"a":{…},"c":{…},"r":[…]}}`. `a` maps entity ID to `{"s":state,"a":attributes,…}`; `c` maps entity ID to `{"+":{"s"?:state,…},"-":{…}}`; `r` lists removed IDs. Unknown keys are ignored.
5. A `result` with `success: false` for the subscription → `subscribe_denied`.
6. Keep-alive: 30 s without a received message → `{"id":N,"type":"ping"}`; 10 s more without any message → close with `closed`. No `auth_ok` within 10 s of `opened` → close with `closed`.
7. Message IDs increase from 1 on each connection. Messages in an array (coalesced) are not requested.

A changed set of entity IDs reconnects the main session.

### Reading a state

| State | Numeric | Boolean |
|---|---|---|
| `unavailable` | `offline` | `offline` |
| `unknown` or empty | `waiting` | `waiting` |
| entity absent from the first event, or in `r` | `offline` | `offline` |
| other | finite number → `ok`, else `invalid` | `binary_sensor`, `input_boolean`: `on` → present, `off` → absent, else `invalid`. `person`, `device_tracker`: `home` → present, anything else → absent |

`live` is true only after a `c` message changed the state text of that entity on this connection. A state received in `a` is not live. `received_at_ms` is the time of the last message that carried the entity's state.

A connection that is not open 15 s after `open` fails with `unreachable`. When `tv_ha_receive` returns `TV_SIZE_LIMIT`, the shell closes the socket and reports `closed`. `browse.state` is `disabled` when there is no temporary session.

## Errors

| Code | Source | Retry |
|---|---|---|
| `unreachable` | transport: refused, no route, timeout | normal |
| `host_not_found` | transport: name resolution | normal |
| `local_network_denied` | transport, macOS only | normal |
| `tls_untrusted`, `tls_failed` | transport | slow |
| `auth` | `auth_invalid`, or empty token | none |
| `subscribe_denied` | refused subscription | slow |
| `protocol` | a message that is not the expected JSON, or too large | normal |
| `closed` | the server closed, or stopped answering | normal |

The MQTT code `rejected` is removed. Delays do not change: normal 1, 2, 5, 10, 20, then every 30 s; slow every 300 s.

## Screen strings

Keys are identical on both platforms. Keys about topics, fields, values, availability, TLS, user name and port are removed. `sensors.password.*` keys become `sensors.token.*`.

| Key | en-US | pt-BR |
|---|---|---|
| `sensors.server.title` | Home Assistant | Home Assistant |
| `sensors.server.toggle` | Connect to Home Assistant | Conectar ao Home Assistant |
| `sensors.address.label` | Address | Endereço |
| `sensors.address.invalid` | Enter an address such as http://homeassistant.local:8123. | Informe um endereço como http://homeassistant.local:8123. |
| `sensors.address.insecure` | With http, the token crosses your network unencrypted. | Com http, o token trafega pela rede sem criptografia. |
| `sensors.token.label` | Access token | Token de acesso |
| `sensors.token.help` | Create a long-lived access token in Home Assistant, in your profile under Security. A token can do everything its user can: use a non-administrator user made for this app. | Crie um token de acesso de longa duração no Home Assistant, no seu perfil, em Segurança. O token pode tudo o que o usuário dele pode: use um usuário sem administração criado para este app. |
| `sensors.token.saved` | Saved. Type to replace it. | Salvo. Digite para substituir. |
| `sensors.token.saveFailed` | The token could not be saved. | Não foi possível salvar o token. |
| `sensors.token.unreadable` | The saved token could not be read. Enter it again. | Não foi possível ler o token salvo. Informe-o novamente. |
| `sensors.error.unreachable` | The server did not answer. Check the address and port. | O servidor não respondeu. Confira o endereço e a porta. |
| `sensors.error.auth` | Home Assistant refused the token. | O Home Assistant recusou o token. |
| `sensors.error.tlsFailed` | The encrypted connection failed. Check that the address accepts https. | A conexão criptografada falhou. Confira se o endereço aceita https. |
| `sensors.error.subscribeDenied` | This user is not allowed to read the chosen entities. | Este usuário não pode ler as entidades escolhidas. |
| `sensors.add.search` | Search by name, value or ID | Buscar por nome, valor ou ID |
| `sensors.add.entities` | Sensors found | Sensores encontrados |
| `sensors.add.showAll` | Show all | Mostrar todos |
| `sensors.add.typeEntity` | Type an entity ID | Digitar um ID de entidade |
| `sensors.add.entityId.label` | Entity ID | ID da entidade |
| `sensors.add.entityId.invalid` | Enter an ID such as sensor.office_illuminance. | Informe um ID como sensor.office_illuminance. |
| `sensors.add.listing` | Listing sensors… | Listando sensores… |
| `sensors.add.empty` | No sensor found. | Nenhum sensor encontrado. |
| `sensors.add.truncated` | Only part of the list is shown. Type the entity ID to add one that is missing. | Só parte da lista é mostrada. Digite o ID da entidade para adicionar o que faltar. |

Removed add-dialog keys: `sensors.add.topics`, `typeTopic`, `topic`, `field`, `type`, `present`, `absent`, `availability`, `refused`. Kept: `sensors.add.title`, `confirm`, `open`, `name`, `current`, `sensors.test.*`, `sensors.server.remove`, `sensors.list.title` and the remaining `sensors.error.*` (`hostNotFound`, `tlsUntrusted`, `protocol`, `closed`).

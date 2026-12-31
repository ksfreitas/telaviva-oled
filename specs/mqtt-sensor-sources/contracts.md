# Contracts: MQTT sensors as brightness and presence sources

**Specs**: [spec.md](spec.md) **Architecture**: [architecture.md](architecture.md)

All JSON is UTF-8 and rejects unknown fields, as the existing commands do. ABI stays at version 1: everything here is additive.

## Data Models

### `sensors` (new key of `Settings`)

One nested object. It is written to `settings.json` only when it differs from the default (architecture Decision 6). Snapshots always carry it, at `settings.sensors`.

```json
{
  "server": { "enabled": true, "host": "192.168.1.10", "port": 1883, "username": "telaviva", "tls": false },
  "items": [
    { "id": "s-1f3a", "name": "Office light", "kind": "numeric",
      "topic": "zigbee2mqtt/office", "field": "/illuminance", "availability_topic": "zigbee2mqtt/office/availability" },
    { "id": "s-88c0", "name": "Desk radar", "kind": "boolean",
      "topic": "zigbee2mqtt/desk", "field": "/occupancy", "availability_topic": "",
      "present": "true", "absent": "false" }
  ],
  "brightness_enabled": true,
  "monitors": {
    "<monitor id>": {
      "sensor_id": "s-1f3a",
      "curves": { "s-1f3a": [ { "value": 5, "brightness": 12 }, { "value": 800, "brightness": 85 } ] }
    }
  },
  "presence_source": "camera",
  "presence_sensor_id": null,
  "absence_wait_s": 5
}
```

| Field | Rule | Default |
|---|---|---|
| `server.host` | 0 to 253 bytes, no whitespace, `/`, `@` or scheme; required when `enabled` | `""` |
| `server.port` | integer 1 to 65535 | 1883 |
| `server.username` | 0 to 128 bytes, no NUL | `""` |
| `server.enabled`, `server.tls` | boolean | `false` |
| `items` | at most 32, unique `id` | `[]` |
| `items[].id` | 1 to 32 of `[a-z0-9-]`, made by the shell | |
| `items[].name` | 1 to 64 characters after trimming, no control characters | |
| `items[].kind` | `numeric` or `boolean` | |
| `items[].topic`, `availability_topic` | up to 256 bytes, no `#`, `+` or NUL; `topic` not empty | |
| `items[].field` | `""` (the whole message) or a JSON Pointer (RFC 6901), up to 256 bytes | `""` |
| `items[].present`, `absent` | boolean sensors only, both required, 1 to 64 characters, different ignoring case | |
| `monitors` | at most 128 entries, monitor id 1 to 512 bytes, at most 16 curves each | `{}` |
| `monitors[].sensor_id` | null, or the id of a numeric item | null |
| curve key | id of a numeric item | |
| curve points | at most 32; `value` finite and strictly ascending; `brightness` 1 to 100, in any direction | |
| `presence_source` | `camera`, `sensor` or `camera_and_sensor` | `camera` |
| `presence_sensor_id` | null, or the id of a boolean item | null |
| `absence_wait_s` | whole number 0 to 600 | 5 |
| whole object | at most 48 KiB serialized, because a command is limited to 64 KiB | |

- `update_settings` replaces the whole `sensors` object. An invalid object rejects the update.
- On load, an invalid or mistyped `sensors` object becomes the default, and the other settings survive.
- The password is never part of this object.

The brightness source of the user interface maps to two switches:

| Choice | `ambient_follow_enabled` | `sensors.brightness_enabled` |
|---|---|---|
| Off | false | false |
| Laptop screen | true | false |
| Sensor | unchanged: it is the remembered previous source | true |

### Stored password

| Platform | Store | Key |
|---|---|---|
| macOS | Keychain, generic password | service `com.telaviva.oled.mqtt`, account `<host>:<port>` |
| Windows | Credential Manager, `CRED_TYPE_GENERIC`, `CRED_PERSIST_LOCAL_MACHINE` | target `TelaVivaOLED/mqtt/<host>:<port>` |

- The host and port are part of the key, so a password is never sent to another server after an address change.
- At most 512 UTF-8 bytes. Changing the address, or removing the server, deletes the old entry.

## API Contracts

### Core commands (`tv_submit`)

`at_ms` is milliseconds on a monotonic clock that does not advance while the computer sleeps. A value lower than the last accepted one is treated as equal to it.

**`sensor_state`** — full state of the configured sensors, sent on every change.

```json
{ "type": "sensor_state", "at_ms": 120500, "connection": "connected", "error": null,
  "values": [ { "id": "s-1f3a", "status": "ok", "value": 142.0, "live": true, "received_at_ms": 120400 },
              { "id": "s-88c0", "status": "waiting", "value": null, "live": false, "received_at_ms": null } ] }
```

- `connection`: `disabled`, `connecting`, `connected`, `disconnected`.
- `error`: null, or a code of the [error table](#connection-errors).
- `status`: `ok`, `waiting` (no message since this connection), `offline` (the availability topic says so), `invalid` (last message not usable, or the server refused its value topic or its availability topic).
- `value`: a number for numeric sensors and a boolean for boolean ones when `ok`, otherwise null.
- `live`: false when the last message was a retained one.
- `received_at_ms`: the time, on the same clock as `at_ms`, of the last message received on the sensor's own topic in this connection; null when none.
- Emission (sent by the core, not by the shell): a `sensor_state` is sent at once when the connection, the error, or a sensor's status, `live` or boolean `value` differs from the last one sent. A change of a numeric `value` or of `received_at_ms` alone is sent only if at least 1000 ms have passed since the last one; while such a change waits, the core reports that time as its `next_deadline_ms`, so a tick sends the latest values. The first `sensor_state` is always sent at once.
- A sensor that is not listed, or an unknown id, is accepted and counts as `waiting` or is ignored.

**`sensor_tick`** — `{ "type": "sensor_tick", "at_ms": 121500 }`. Sent when the snapshot's `sensors.next_tick_in_ms` elapses.

**`sensor_calibration`** — `{ "type": "sensor_calibration", "monitor_id": "...", "active": true }`. While active, the sensor does not move that monitor. `false` resumes following.

### Snapshot additions

```json
"sensors": {
  "connection": "connected", "error": null, "next_tick_in_ms": 1000,
  "values": [ { "id": "s-1f3a", "status": "ok", "value": 142.0, "live": true, "received_at_ms": 120400 } ]
},
"presence": { "source": "camera_and_sensor", "state": "present", "by": "sensor", "problem": null }
```

- `next_tick_in_ms`: null when no timer is needed.
- `values` has one entry per configured sensor, in settings order. A sensor that has never been reported is `waiting`, with null `value`, `live` false and null `received_at_ms`. A sensor that is removed, or whose settings change beyond the name, drops its stored state; one that is added again starts as `waiting`.
- `presence.state`: `present`, `absent`, `waiting` (absence not confirmed yet), `unknown` or `off`.
- `presence.by`: `camera`, `sensor`, `both` or null.
- `presence.problem`: null, `no_sensor`, `server_disconnected`, `sensor_offline`, `sensor_waiting`, `sensor_invalid`.

Each monitor gains:

| Field | Values |
|---|---|
| `follow_active` | `none`, `laptop`, `sensor`: what sets its brightness now |
| `sensor_follow` | `off`, `not_configured` (no sensor or fewer than 2 points), `following`, `held` (manual change), `calibrating`, `waiting` (no value, within the tolerance), `fallback` |

`ambient.active` keeps its meaning for the laptop source only. The shells must decide "followed" from `follow_active == "laptop"`, not from `ambient.active` and `follow`.

`camera.display_status` gains `suspended_sensor_present`.

### MQTT handle (`telaviva_core.h`)

```c
typedef struct TvMqtt TvMqtt;
int32_t tv_mqtt_create(uint32_t abi_version, TvMqtt **out_mqtt);
int32_t tv_mqtt_step(TvMqtt *mqtt, const uint8_t *event, size_t event_len, TvBuffer *out);
int32_t tv_mqtt_receive(TvMqtt *mqtt, uint64_t connection, uint64_t now_ms,
                        const uint8_t *data, size_t data_len, TvBuffer *out);
void tv_mqtt_destroy(TvMqtt *mqtt);
```

Same rules as `tv_controls_*`: no thread, no callback, no I/O, the caller serializes calls, and a panic returns `TV_INTERNAL`.

**Events** (all carry `now_ms`):

| `type` | Fields | Meaning |
|---|---|---|
| `configure` | `server`, `password`, `items` | New configuration for the main session. `enabled: false` stops it. |
| `browse_start` | `server`, `password` | Opens the second, temporary session that lists topics. Also the connection test. |
| `browse_stop` | | Closes it and forgets the list. |
| `browse_list` | | Returns the current list in `browse`. |
| `opened` | `connection` | The socket, and TLS when used, is ready. |
| `closed` | `connection`, `error` | The socket failed or closed. `error` is a transport code, or null. |
| `tick` | | A deadline elapsed. |
| `suspend`, `resume` | | Sleep and wake. |

**Output** of `step` and `receive`:

```json
{ "effects": [
    { "type": "open", "connection": 7, "host": "192.168.1.10", "port": 1883, "tls": false },
    { "type": "send", "connection": 7, "hex": "c000" },
    { "type": "close", "connection": 7 },
    { "type": "submit_command", "command_json": "{\"type\":\"sensor_state\", ...}" } ],
  "next_deadline_ms": 150500,
  "browse": null }
```

`browse`, after `browse_list`:

```json
{ "state": "connected", "error": null, "truncated": false,
  "topics": [ { "topic": "zigbee2mqtt/office", "retained": true,
    "fields": [ { "field": "/illuminance", "text": "142", "kinds": ["numeric"] },
                { "field": "/occupancy", "text": "true", "kinds": ["boolean"], "pair": ["true", "false"] } ],
    "availability_topic": "zigbee2mqtt/office/availability", "received_at_ms": 120400 } ] }
```

Each topic has `received_at_ms`: the time, on the same clock as `at_ms`, of the last message received on that topic in the browse session.

Limits: 500 topics, 64 fields per topic, 4 levels of nesting, 64 characters per shown text. `truncated` is true when any was reached.

## Integration Contracts

### MQTT server

- MQTT 3.1.1 over TCP, or TLS 1.2 or later with the operating system's certificate check.
- Sent packets are only `CONNECT`, `SUBSCRIBE`, `PINGREQ` and `DISCONNECT`. There is no `PUBLISH` and no last will.
- `CONNECT`: clean session, keep-alive 30 s, client id `telaviva` plus 12 random hexadecimal digits, new for each launch.
- The main session subscribes at QoS 0 to the configured topics and their availability topics only. The browse session subscribes to `#`, which never matches `$` topics.
- An incoming packet over 256 KiB closes the connection with `protocol`. A message over 64 KiB is skipped, and its sensor becomes `invalid`.

### Reading a value

1. The message must be UTF-8. With a `field`, it must be JSON containing that pointer.
2. **Numeric**: a JSON number, or text that parses as a finite number. Anything else is `invalid`.
3. **Boolean**: the text form (`true`, `1`, `ON`) is compared with `present` and `absent`, ignoring case and surrounding spaces. Anything else is `invalid`.
4. **Availability**: `online` or `offline`, plain or as `{"state": ...}`, ignoring case. Anything else is ignored.

Pairs offered while adding a sensor: on/off, true/false, 1/0, yes/no, occupied/clear, detected/clear, home/not_home, present/absent.

The suggested availability topic is the first of these that was listed with an online or offline message: `<topic>/availability`; for each parent of the topic, nearest first, `/availability`, `/status`, `/LWT`; for `tele/<device>/SENSOR` and `/STATE`, `tele/<device>/LWT`.

### Connection errors

| Code | Source | Retry |
|---|---|---|
| `unreachable` | transport: refused, no route, timeout | normal |
| `host_not_found` | transport: name resolution | normal |
| `local_network_denied` | transport, macOS only | normal |
| `tls_untrusted` | transport: certificate not trusted, expired or for another name | slow |
| `tls_failed` | transport: other TLS failure | slow |
| `auth` | `CONNACK` 4 or 5 | slow |
| `rejected` | `CONNACK` 1, 2 or 3 | slow |
| `subscribe_denied` | `SUBACK` 0x80 | the connection stays; a sensor whose value topic or availability topic is refused is `invalid`, and the browse list is refused |
| `protocol` | malformed or oversized packet | normal |
| `closed` | the server closed, or stopped answering | normal |

Normal: 1, 2, 5, 10, 20, then every 30 s. Slow: every 300 s. A new configuration or a wake retries at once. The wait returns to 1 s after 60 s connected.

## State Transitions

**MQTT session**

- `disabled` --configure enabled--> `connecting`
- `connecting` --`CONNACK` 0--> `connected`; every sensor starts as `waiting`
- `connecting` or `connected` --failure--> `disconnected` --wait elapsed--> `connecting`
- any --configure disabled--> `disabled`

**Sensor presence** (core)

- `unknown` --present--> `present`
- `present` --absent--> `waiting` --`absence_wait_s` elapsed--> `absent`
- `waiting` or `absent` --present--> `present`, at once
- any --status other than `ok`--> `unknown`, at once
- An absent value counts only when it is **credible**. After launch or a change of sensor, it needs a live message or an earlier present. After an unlock, or the end of a screensaver, it needs a new present. Until then the state is `unknown`.

**Combined verdict** (`camera_and_sensor`)

| | Camera present | Camera checking | Camera absent | Camera unknown |
|---|---|---|---|---|
| **Sensor present** | present | present | present | present |
| **Sensor waiting** | present | no change | no change | no change |
| **Sensor absent** | present | no change | absent | absent |
| **Sensor unknown** | present | no change | absent | unknown |

"No change" keeps the previous verdict.

**Sensor following**, for each monitor

- `not_configured` --sensor and 2 points--> `waiting` --value--> `following`
- `following` --manual change--> `held` --mapped brightness moves 10 points--> `following`
- `following` --value lost--> `waiting` --30 s--> `fallback` --value--> `following`
- any --`sensor_calibration` active--> `calibrating` --inactive--> `following`

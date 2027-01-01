# Public API

This page records the consumer-facing native interfaces that exist in the repository. The Rust core C ABI is implemented; the inference C ABI is also implemented. The JSON snapshot schema is an implementation contract consumed by the native macOS shell and by the Windows shell in the repository; the Windows status is in the [windows-version](#windows-version) section. The two C headers are checked against the Rust ABI by the `header_contract` tests.

## external-monitor-control-and-oled-presence-protection

### Native shell core ABI

Header: [`include/telaviva_core.h`](include/telaviva_core.h). ABI version: `1` (`TV_CORE_ABI_VERSION`). The interface uses opaque `TvCore` handles, UTF-8 JSON inputs, a revision-only snapshot callback, and Rust-owned snapshot buffers. C++ callers may include the header under `extern "C"`.

| Function | Contract |
|---|---|
| `tv_abi_version()` | Returns the supported ABI version. |
| `tv_create(version, options, options_len, callback, userdata, out_core)` | Creates a core when the requested version matches. Optional UTF-8 JSON options accept `config_path` and `os_locale`; `NULL`/zero length selects defaults. `os_locale` is still accepted for ABI compatibility but no longer affects snapshot content. |
| `tv_submit(core, json, json_len)` | Submits a UTF-8 JSON command, with a maximum input size of 64 KiB. Commands after shutdown return `TV_CLOSED`, except hardware results needed to complete pending work. |
| `tv_snapshot(core, out_buffer)` | Copies the current revisioned UTF-8 JSON snapshot into a Rust-owned buffer, capped at 8 MiB. |
| `tv_diagnostics_drain(core, out_buffer)` | Returns and clears the pending diagnostic lines as a UTF-8 JSON array of strings, copied into a Rust-owned buffer capped at 8 MiB; an empty ring returns `[]`. Each line names a monitor only by its hashed `id-xxxxxxxx`. Free the buffer with `tv_buffer_free`. Additive to ABI version 1. |
| `tv_shutdown(core)` | Stops new callbacks/commands and emits best-effort ownership-checked restore actions. Parked dims are discarded, not restored. |
| `tv_destroy(core)` | Destroys a handle after the host handles shutdown actions; callers must not race it with other calls. |
| `tv_buffer_free(buffer)` | Frees and clears a buffer returned by `tv_snapshot`, `tv_camera_lifecycle_step` or `tv_controls_step`. |
| `tv_camera_lifecycle_create(out)` | Creates an inactive `TvCameraLifecycle` handle (mode `disabled`, no deadlines). Additive to ABI version 1. |
| `tv_camera_lifecycle_step(handle, json, len, out_buffer)` | Applies one UTF-8 JSON lifecycle event (maximum 64 KiB) and copies its result into a Rust-owned buffer. Additive to ABI version 1. |
| `tv_camera_lifecycle_destroy(handle)` | Destroys a lifecycle handle; callers must not race it with other calls on the same handle. Additive to ABI version 1. |
| `tv_controls_create(out)` | Creates an empty `TvControls` handle. Additive to ABI version 1. |
| `tv_controls_step(handle, json, len, out_buffer)` | Applies one UTF-8 JSON controls event (maximum 64 KiB) and copies its result into a Rust-owned buffer. Additive to ABI version 1. |
| `tv_controls_destroy(handle)` | Destroys a controls handle; callers must not race it with other calls on the same handle. Additive to ABI version 1. |
| `tv_core_version(out)` | Writes the core version as UTF-8 without a terminator to a Rust-owned buffer; free it with `tv_buffer_free`. Additive to ABI version 1. |
| `tv_update_evaluate(installed, installed_len, http_status, body, body_len, out)` | Compares the installed version with a GitHub `releases/latest` answer and writes an UpdateOutcome JSON to a Rust-owned buffer. Pure: no network and no state. Additive to ABI version 1. |

Return codes are `TV_OK=0`, `TV_INVALID_ARGUMENT=1`, `TV_ABI_MISMATCH=2`, `TV_CLOSED=3`, `TV_INTERNAL=4`, and `TV_SIZE_LIMIT=5`. The callback receives a revision and caller-owned `userdata`; it does not transfer a snapshot. Core buffers and pointers must follow the lifetimes stated in the header. Do not destroy a core concurrently with another call.

Implemented command envelope types are `monitor_discovered`, `monitor_disconnected`, `monitor_observed`, `monitor_display_state`, `presence_observation`, `infrared_status`, `keep_awake_session`, `camera_status`, `builtin_display`, `power`, `screensaver`, `set_brightness`, `set_volume`, `update_settings`, `hardware_result`, `lock_result`, and `shutdown`. Unknown fields and duplicate JSON keys are rejected. The snapshot currently includes `revision`, `settings`, `monitors`, `pending_actions`, `camera`, `keep_awake`, `power`, `screensaver`, `ambient`, `lock`, and top-level `status`. The snapshot no longer carries a `messages` field: the core returns status codes and no translated text, and each native shell owns its UI strings (see [ADR 0015](adr/0015-native-shells-own-ui-strings.md)). Pending hardware actions are dispatched by the native host; automatic ownership checks use `read_brightness` and require the raw readback to be returned as a `hardware_result`.

Each monitor snapshot reports `id`, `name`, `identity_status`, `connection_path`, `generation`, `display_state`, `presence_dimmed`, `brightness`, `volume`, `follow`, and `protected`. Each brightness/volume feature reports `supported`, `normalized`, `raw`, `min`, `max`, `observed`, `desired`, `status`, `owned`, and `reasons`. Each pending action reports `id`, `monitor_id`, `generation`, `kind`, `value`, and `target`. Discovery identities are `stable` or `ambiguous`; camera status inputs are `unknown`, `ready`, `unavailable`, `busy`, `permission`, or `error`. Presence observations currently accept `present`, `absent`, `insufficient_light`, `unavailable`, and `usable_light`; observation freshness and camera generation gate whether an event is applied. The `presence_observation` command also accepts an optional `sensor` key, `color` (the default) or `infrared`; any other value is rejected with `invalid presence sensor`. With `sensor` set to `infrared` only `present` and `absent` are accepted, and `insufficient_light`, `usable_light` and `unavailable` are rejected with `invalid infrared presence status`, because infrared failures are reported with `infrared_status`. The intake rules are the same for both sensors. Effects do not depend on the sensor, except that infrared observations do not change `low_light` or `usable_light_samples`, and they set `presence_sensor` (see the camera snapshot below).

Settings schema version `1` uses locale `auto`, `en-US`, or `pt-BR` (the core stores this setting and each native shell reads it to choose its own UI strings; the core translates nothing); presence sampling interval 5–300 seconds (default 10); return sampling interval 0.25–5 seconds (default 0.5; it was 1 before 2026-10-29, and stored values are kept); Boolean presence, screensaver, battery-suspension, launch-at-login, `always_on_camera`, `hardware_keys_enabled`, `osd_brightness_enabled`, `osd_volume_enabled`, and `infrared_presence` options (the on-screen indicator switches are described in the [External monitor hardware keys](#external-monitor-hardware-keys) section, and `infrared_presence` in the infrared paragraphs after the camera snapshot below); integer `brightness_key_step` and `volume_key_step` options (1–15 percentage points, default 5; additive in schema 1 with no ABI change, and out-of-range values are rejected by `update_settings`); the numeric `presence_min_brightness_percent` threshold (1–90 percentage points, default 20; a stored value in [0, 1) loads as 1; additive in schema 1 with no ABI change, a missing key loads as 20, and out-of-range values are rejected by `update_settings`; see the camera lifecycle section); optional selected camera ID and read-only `camera_history` (see below); per-monitor normalized screensaver targets 0–100, applied as the 1–50 percent protection level (see [Setting `screensaver_targets` as the protection level](#setting-screensaver_targets-as-the-protection-level)); and the brightness follow and protection settings described in the brightness follow section below. Defaults disable presence and screensaver protection, enable battery suspension, disable launch at login, hardware-key routing and always-on capture, and enable infrared presence. Missing `always_on_camera` (Keep camera on) defaults to false (it was true before 2026-12-25) and missing `hardware_keys_enabled` defaults to false when loading existing settings (a saved value is kept); older binaries that reject unknown fields may not accept files saved by this version. Brightness and volume control commands use normalized values 0–100; device actions/readbacks use adapter-reported raw values and ranges. `set_brightness` and `set_volume` map the value to the device raw range, round it to a whole raw unit and clamp it, so desired and baseline are whole units.

The implemented camera snapshot has mode `disabled`, `suspended`, `light_only`, or `face`; capture mode is `stopped`, `single_frame`, `continuous_return`, or `continuous_monitoring`. It reports status, display status, generation, `next_sample_in_ms` (null while disabled or suspended), and `retry_in_ms`. `retry_in_ms` is a number of milliseconds: 30000 after the first consecutive `busy` or `unavailable` report, 60000 after the second, and 300000 from the third on. It is null unless the status is `busy` or `unavailable`, presence protection is on and the core is open. While it is not null, the native shell arms one timer for the current camera generation; when the timer elapses, the shell sends `camera_status` with status `unknown` for that generation, which starts a new probe (see [Camera selection history and resume sampling](#camera-selection-history-and-resume-sampling)). The counter resets on an accepted `ready` sample and on each resume trigger. The field is additive to ABI version 1. This is policy output; the native adapter performs capture. The core ABI carries no frame data. `display_status` is presentation-only: `disabled`, `checking`, `ready`, `insufficient_light`, `unavailable`, `busy`, `permission`, `error`, `suspended_battery`, `suspended_power_unknown`, `suspended_no_monitor`, `suspended_display_sleep`, `suspended_low_brightness`, or fallback `unknown`. Each native shell maps these codes to its own localized text. It must not be used to override acquisition policy; consumers use `mode` and `capture_mode` for that.

The `camera` object also reports `presence`, the latest presence sample for UI. It is additive to schema 1, and older shells ignore it. It is `present` after a face was detected, `absent` after a sample found no face (face mode only, and not during an absence confirmation), and `insufficient_light` while the camera is in the light-only mode or after an insufficient-light sample. It is `null` when presence is disabled or suspended, before the first sample after a start or resume, after any camera generation change (settings change, monitor or display-state change, power change), and after an unavailable, busy, permission or error status. `presence` does not change `display_status`, the absence confirmation (see [Absence confirmation](#absence-confirmation-2026-12-25)) or dimming; it only reports the latest sample.

The `camera` object also reports the infrared fields below. They are additive to schema 1 and ABI 1, and older shells ignore them. Infrared is a Windows feature: the macOS shell never reports an infrared capability, so `camera.sensor` is always `color` there and its behavior is unchanged.

| Field | Type | Values | Meaning |
|---|---|---|---|
| `sensor` | string | `color`, `infrared` | Sensor the shell opens for the next sample. `infrared` only when `infrared_presence` is on, the shell reported infrared as available and no retry is pending. Always `color` on a shell that never reports infrared. |
| `presence_sensor` | string or null | `color`, `infrared`, `null` | Sensor of the accepted observation behind `presence`. `null` when `presence` is `null` or `insufficient_light`. |
| `infrared_available` | Boolean | | The shell reported a paired infrared source for the selected camera. |
| `infrared_status` | string | `off`, `none`, `ready`, `active`, `unusable`, `permission`, `busy`, `unsupported`, `error` | `off`: the setting is off. `none`: no partner is known. `ready`: a partner is known and no infrared failure is waiting for its retry (or the retry time has passed). `active`: the last infrared attempt produced a result. The other values are the last infrared failure; color is in use until the retry. |

Example (infrared in use, a person present):

```json
"camera": {
  "mode": "face", "capture_mode": "single_frame", "status": "ready", "display_status": "ready",
  "next_sample_in_ms": 15000, "generation": 7, "presence": "present", "retry_in_ms": null,
  "sensor": "infrared", "presence_sensor": "infrared",
  "infrared_available": true, "infrared_status": "active"
}
```

Example (infrared blocked, dark room):

```json
"camera": {
  "mode": "light_only", "presence": "insufficient_light", "display_status": "insufficient_light",
  "sensor": "color", "presence_sensor": null,
  "infrared_available": true, "infrared_status": "busy"
}
```

The `infrared_status` command reports the outcome of the shell's infrared attempt for the selected camera:

```json
{ "type": "infrared_status", "status": "available", "captured_at_ms": 1765300000000, "camera_generation": 7 }
```

| Key | Type | Rule |
|---|---|---|
| `type` | string | `infrared_status` |
| `status` | string | `available`, `none`, `unusable`, `permission`, `busy`, `unsupported` or `error`. Other values are rejected with `invalid infrared status`. |
| `captured_at_ms` | u64 | Epoch milliseconds of the attempt. The future-time and 60 s age rules of `presence_observation` apply, and ordering is checked separately from presence (`last_infrared_ms`). |
| `camera_generation` | u64 | A stale generation is ignored silently: `tv_submit` returns `TV_OK` without a change, as for presence. |

Unknown keys are rejected. The command never changes `last_presence`, the absence confirmation, dims, keep awake, lock, `camera_status` or `camera_failures`. An infrared failure is a non-result: the color sample that follows decides presence. Errors follow the existing pattern: `tv_submit` returns `TV_INVALID_ARGUMENT` and the snapshot is unchanged.

The core keeps the infrared state for the selected camera. `available` sets the capability, and `none` clears it. An `unusable` result sets a retry time 60 s, then 5 min, then 10 min after consecutive failures (10 min is the cap), and `permission`, `busy`, `unsupported` or `error` set it to 10 min. While the retry time is pending, `camera.sensor` is `color`. The first accepted observation at or after the retry time switches it back to `infrared`. A failure report is ignored while the capability is `none`, so a late report after the partner was lost starts no retry. An infrared success resets the failure count. A settings save that changes settings, a camera change and a camera resume clear the retry time and the failure count, so the next sample tries infrared at once; a camera change also resets the capability to `none`. Other camera generation changes (power, display state, brightness gate and lock) do not clear the retry time. While `infrared_presence` is off, `infrared_status` is `off` and `sensor` is `color`; the infrared state is kept for when the setting is turned on again.

`infrared_presence` is a Boolean setting, default `true`. A settings file without the key loads with `true`. `update_settings` rejects a non-Boolean value with `setting must be boolean`. Saving a different value bumps the camera generation and clears the infrared retry time, so turning the setting on tries infrared at once. The Windows shell sets `infrared_available` from its own pairing of the selected color camera with an infrared source: first an infrared source in a device group that also holds the color source, otherwise an infrared source of an infrared-only group with the same container id. A device listed in several groups counts once. When more than one device remains, nothing is paired and the camera stays on color. The stored `selected_camera_id` stays a color device id. The rules are in [ARCHITECTURE.md](ARCHITECTURE.md#infrared-presence-detection--2026-12-09).

The change is additive: `TV_CORE_ABI_VERSION` stays `1` and settings schema stays `1`. An older build that rejects unknown fields treats a `settings.json` that contains `infrared_presence` as corrupt: it renames the file to `settings.json.corrupt` and starts from defaults, as it does for the earlier additive keys.

### Camera lifecycle ABI

The camera lifecycle is a separate opaque `TvCameraLifecycle` handle, not a `TvCore`, and it carries no snapshot and no frame data. It owns only the session timing for the mode the core reports: the acquisition and assessment deadlines, the exposure settle window, the assessment token and the dark settle of a camera that has just opened. The core's `camera_mode` and `capture_mode` remain the only policy for whether the camera runs; the shell passes them in through a `reconcile` event. The shell supplies every time value, in seconds from its own monotonic clock, with each event, and the core reads no clock. Native timers, the clock and AVFoundation stay in the shell. This surface is additive to core ABI version 1: `tv_abi_version()` still returns `1`, `TV_CORE_ABI_VERSION` is unchanged, and the return codes are the ones listed above.

Each event is one UTF-8 JSON object with a `type` string and the fields below. Unknown types, unknown fields, duplicate keys at any depth, and missing or wrongly typed fields are rejected. `now` is a finite number of seconds, `generation` and `token` are non-negative integers, and `camera_id` must be present but may be `null`.

| Event | Fields | Result `value` |
|---|---|---|
| `reconcile` | `mode` and `capture_mode` (strings), `generation` (integer), `camera_id` (string or `null`), `always_on` (Boolean), and the optional `sensor` (`color`, the default, or `infrared`; any other value is rejected with `field sensor must be color or infrared`) | Boolean: `true` when the existing session must stop before the new state is used; the deadlines are then cancelled. A change of `sensor` with the same `camera_id` counts as a different camera (same camera id and same sensor), so the value is `true` when the session is eligible. |
| `begin_acquisition` | `now` | `null` |
| `acquired_frame` | none | `null` |
| `begin_light_assessment` | `now` | `null` |
| `begin_dark_settle` | `now` | Boolean: `true` when a dark settle started. It starts only in `face` mode, once per `begin_acquisition`, and only while no later frame of the session has been assessed. A settle that `cancel_deadlines` cuts short may start again. The shells send it for `single_frame` and `continuous_monitoring` face samples, not for `continuous_return`. |
| `is_current_assessment` | `token` | Boolean: `true` when the token is the latest one and its deadline is still armed. |
| `frame` | `now` | String: `discard_warmup`, `assess_light` (in `light_only` mode), `assess_presence` (in any other mode), or `assessment_expired`. |
| `timed_out` | `now` | Boolean: `true` when the acquisition or assessment deadline has passed; passing a deadline cancels all deadlines. |
| `cancel_deadlines` | none | `null` |
| `accepts_callback` | `generation` | Boolean: `true` when the mode is `face` or `light_only` and the generation is the current one. |
| `hold_session` | `now` | `null`. Starts the hold described below. |

`begin_acquisition` arms a 5 s deadline for the first usable frame, and `acquired_frame` clears it. `begin_light_assessment` and each started dark settle run a 5 s exposure settle followed by a 5 s deadline for the post-settle frame, and each one supersedes the earlier token. A `frame` event returns `assessment_expired` and cancels the deadlines when the post-settle deadline has passed, returns `discard_warmup` while the settle window is still running, and otherwise clears the settle and the deadlines and returns the assessment kind.

`hold_session` takes `now` (validated like the other timed events) and is sent by the shell after an `absent` face result was submitted, when the session would otherwise close. It is not sent for a dropped report, a light check or any other result, and it does nothing outside `face` or `light_only` mode. While the hold is active, `frame` returns `discard_warmup` before `now + 5 s` and `assessment_expired` from then on, which ends the hold. `reconcile` also ends the hold and returns `false` when the new state retains the session and `true` otherwise, even if nothing else changed. `cancel_deadlines` and `begin_acquisition` end the hold too. The `state` object has no new key.

An open session is retained by `reconcile` when the new mode is eligible, the camera and sensor are the same, and one of these holds: the new `capture_mode` is `continuous_return` (the previous capture mode does not matter); `always_on` was true or the previous capture mode was `continuous_monitoring`, and the new `capture_mode` is `continuous_monitoring`, or `always_on` with a continuous capture mode; or nothing changed and no hold is active.

Every successful event returns one object, `{"value": <event-specific>, "state": {...}}`. The `state` object is flat, has the same keys for every event, and is read after the event is applied: `generation`, `camera_id`, `mode`, `capture_mode`, `always_on`, `eligible` (true in `face` or `light_only` mode), `acquisition_pending`, `should_keep_session` (true when `eligible` is set and the capture mode is `continuous_monitoring`, or `continuous_return` with `always_on` set), `settling_until`, `assessment_deadline` and `acquisition_deadline` (seconds on the shell's clock, or `null` when not armed), and `assessment_token` (which wraps after `u64::MAX`). A shell also keeps a `continuous_return` session open when `should_keep_session` is false.

A rejected event returns `TV_INVALID_ARGUMENT` and leaves the lifecycle unchanged, because each event is fully validated before any field changes. Input larger than 64 KiB returns `TV_SIZE_LIMIT` before parsing, as `tv_submit` does. A null handle or output pointer, or null input with a non-zero length, returns `TV_INVALID_ARGUMENT`. A panic or a poisoned internal lock returns `TV_INTERNAL`. On `TV_OK` the caller owns the returned buffer and frees it with `tv_buffer_free`. Do not use a handle after `tv_camera_lifecycle_destroy`.

### Controls ABI

The controls machine is a separate opaque `TvControls` handle, not a `TvCore`. It owns the manual-control queue for slider and hardware-key changes: it decides which command the shell submits to the core and which DDC primitive the shell runs next, and it reports each outcome back through events. The shell runs the DDC primitives and every `tv_submit` call. This surface is additive to core ABI version 1 and changes no existing function.

Each event is one UTF-8 JSON object with a string `type` and a number `now`. Unknown fields, duplicate keys, non-finite numbers and trailing data are rejected, and a rejected event leaves the state unchanged.

- `now`: monotonic seconds from the shell clock (`CMClockGetHostTimeClock` on macOS, `steady_clock` on Windows). It must be finite. A `now` smaller than the previous one is clamped to the previous one, so a mis-ordered event never moves a deadline backward.

| `type` | Fields | When the shell sends it |
|---|---|---|
| `configure` | `brightness_step` and `volume_step` (required finite numbers, each clamped to whole points 1 to 15; a non-finite value is rejected), `keys_enabled` (required Boolean; `false` also clears the volume owner, and a `volume_owner` in the same event is then ignored), `volume_owner` (optional string or null; absent leaves it unchanged, null clears it) | At start and when the key step setting or key routing changes |
| `observe` | `revision` (u64), `monitors` (array), `pending_actions` (array) | After every snapshot publish, in snapshot order |
| `monitor_profile` | `monitor_id`, `manufacturer` (EDID code, may be empty) | After discovery of a DDC-capable monitor |
| `monitor_removed` | `monitor_id` | When the shell drops a monitor |
| `display_power` | `on` (Boolean) | When the session reports displays off or on |
| `slider` | `monitor_id`, `feature` (`brightness` or `volume`), `value` (number) | On every slider value change |
| `key` | `key`, `phase` (`down` or `up`), `repeat` (Boolean), `fine` (Boolean), `owner` (object or null) | On every decoded volume, mute or brightness key event |
| `submitted` | `token` (u64), `accepted` (Boolean) | After the shell passed a `command_json` or `result_json` to `tv_submit` |
| `attempt_done` | `token` (u64), `ok` (Boolean), `error` (`none`, `unsupported`, `io`, `disconnected`; present when `ok` is false), `value` (number or null; raw readback for reads) | After the shell ran one DDC primitive |
| `tick` | none | When the shell timer for `next_deadline` fires |
| `query_draft` | `monitor_id`, `feature` | When the UI needs the value to draw |
| `shutdown` | none | On application exit |

### `observe` and `key` details

- `observe` carries the snapshot's `monitors` and `pending_actions`. In each channel, `observed` is the normalized 0 to 100 percentage (the snapshot's `normalized` field), and `min` and `max` are the raw device range. A snapshot older than the last applied revision is ignored; an equal revision is accepted. Each array is capped at 64 monitors and 128 pending actions; more is rejected. `kind` is one of `set_brightness`, `set_volume` or `read_brightness`; an action of another kind fails with `unsupported` and the failure is reported. A pending action's `value` is the raw device target, which the machine rounds.
- A channel is eligible when it is supported, its observed value is non-null, the display is not `asleep`, the identity is `stable`, and `max` is greater than `min`.
- `key` is `volume_up`, `volume_down`, `mute`, `brightness_up` or `brightness_down`; the matching feature is derived from the key. `owner` is the target the shell resolved. A `null` owner, or one that does not resolve to a supported, awake target with a known level from 0 to 100, means there is no eligible target, so the machine answers `{"consume": false, "acted": false}` for the whole sequence. A change of the `volume_owner` set by `configure` clears all remembered mute levels; a different `owner` on a key event does not.
- `acted` is true when the core acted on the event: it was consumed and the press was not cancelled. A held key's repeat, or the release of its press, that the core consumed but cancelled (its owner is no longer live, or its level is unknown) is swallowed without acting. Shells show the on-screen indicator only for a key-down with `consume` and `acted` both true.
- The shell owns the swallow decision on Windows; macOS uses the returned `consume`.

### Controls result

Every successful event returns one object:

```json
{
  "value": null,
  "effects": [ ],
  "next_deadline": null
}
```

- `next_deadline` is the absolute monotonic time, in seconds, of the next `tick` the machine needs, or `null`. The shell keeps exactly one timer armed for it and re-arms it from every result. A `tick` before the deadline does nothing harmful.
- `value` depends on the event:

| Event | `value` |
|---|---|
| `slider` | `{ "draft": <number>, "status": "pending" }`, or `null` when the target was ignored (unknown monitor, ineligible, asleep, draft cap, non-finite) |
| `key` | `{ "consume": <Boolean>, "acted": <Boolean> }` |
| `query_draft` | `{ "has_draft": <Boolean>, "draft": <number>, "status": "ready", "pending" or "failed" }` |
| any other event | `null` |

- For an idle control, `draft` is the latest observed value, so the UI can always draw `draft`.

Effects are an ordered array. The shell executes them in order, outside any lock it holds for its own state.

| `type` | Fields | Shell action |
|---|---|---|
| `submit_command` | `token`, `command_json` | Pass `command_json` verbatim to `tv_submit`; then send `submitted {token, accepted}`, where `accepted` is true when `tv_submit` returned `TV_OK`. |
| `run_attempt` | `token`, `monitor_id`, `op` (`read` or `write`), `code` (VCP code: 16 brightness, 98 volume), `value` (raw; present for `write`) | Run exactly one DDC primitive on the DDC worker; then send `attempt_done {token, ...}`. The primitive's internal framing (macOS write-twice and checksum seed fallback, Windows single call) is a shell detail and counts as one attempt. |
| `submit_result` | `token`, `result_json` | Pass `result_json` verbatim to `tv_submit`; then send `submitted {token, accepted}`. |
| `draft_changed` | `monitor_id`, `feature` | Repaint the control by calling `query_draft`. |

- Tokens are unique per effect and are never reused during a run. An `attempt_done` or `submitted` with an unknown or already-finished token is accepted and ignored.
- `command_json` is exactly one of `{"type":"set_brightness",...}` or `{"type":"set_volume",...}`, with the fields the core already accepts, including `connection_generation`. `result_json` is a `hardware_result` the core already accepts: `{"type":"hardware_result","action_id":N,"generation":G,"ok":true,"value":RAW}`, or the same with `"ok":false` and `"error"` set to `io`, `unsupported`, `disconnected` or `ambiguous`. `value` is a raw readback, never a percentage.
- `command_json` and `result_json` are passed to `tv_submit` exactly as the machine produced them. The outcome is reported back to the machine with `submitted`, so the machine can resubmit or drop a result.

### Controls errors and threading

| Condition | Result |
|---|---|
| Malformed JSON, unknown `type`, unknown field, duplicate key, non-finite number, missing or mistyped field | `TV_INVALID_ARGUMENT`, state unchanged |
| Event over 64 KiB | `TV_SIZE_LIMIT`, state unchanged |
| Null handle or null `out` | `TV_INVALID_ARGUMENT` |
| Panic inside a step, or a poisoned lock | `TV_INTERNAL`; the shell should stop using the handle. The Windows wrapper instead returns an empty reply on any non-OK status and ignores that event |
| Unknown `monitor_id` on `slider` or `monitor_removed` | Accepted, ignored (`value` null) |
| `key` whose `owner` is null or unknown | Accepted; `value` is `{"consume": false, "acted": false}` |
| `submitted` or `attempt_done` with an unknown token | Accepted, ignored |
| Event after `shutdown` | Accepted, ignored |

- Failures write nothing to `out`. On `TV_OK` the caller owns the returned buffer and frees it with `tv_buffer_free`.
- The handle holds one `Mutex`, so calls are serialized. The lock is a leaf lock: it is never held across I/O, and callers must not hold another lock that a step could wait on. The shell must never take its core lock for a controls call.
- `tv_controls_destroy` must not race other calls on the same handle, and the handle must not be used after it.
- For the rationale behind this protocol, see [ADR 0029](adr/0029-core-owned-manual-control-queue-and-ddc-dispatch.md).

### Update check ABI

The core evaluates an update check and nothing else. The native shell performs the HTTPS request to the GitHub releases API, off the UI thread, and passes the installed version, the HTTP status and the response body to `tv_update_evaluate`. Both functions are pure: they perform no network access and keep no state, and nothing is written to disk. `tv_core_version` returns the installed core version. These functions are additive to ABI version 1: `tv_abi_version()` still returns `1` and `TV_CORE_ABI_VERSION` stays `1`.

`tv_core_version(out)` writes the core version as UTF-8 without a terminator. `out` is written only on `TV_OK`.

`tv_update_evaluate(installed, installed_len, http_status, body, body_len, out)` takes these parameters:

- `installed` and `installed_len`: the installed version as UTF-8, in `MAJOR.MINOR.PATCH` form (optionally `MAJOR.MINOR.PATCH.REVISION`) with an optional `-prerelease`. Empty input, invalid UTF-8 or a malformed version is rejected. The length may not exceed 64 bytes.
- `http_status`: the HTTP status code of the GitHub response.
- `body` and `body_len`: the response body. The pointer may be null only when `body_len` is `0`. The body may not exceed 1 MiB.
- `out`: receives the UpdateOutcome JSON.

Return codes:

- `TV_OK`: `out` is written, including for non-success outcomes such as `rate_limited`.
- `TV_INVALID_ARGUMENT`: null `out`, a null pointer with a non-zero length, or an empty, malformed or non-UTF-8 `installed`.
- `TV_SIZE_LIMIT`: `body_len` greater than 1 MiB, or `installed_len` greater than 64 bytes.
- `TV_INTERNAL`: a panic was caught.

`out` is written only on `TV_OK`. The caller owns the written buffer and frees it with `tv_buffer_free`.

UpdateOutcome is UTF-8 JSON:

```json
{"status":"update_available","remote_version":"0.2.0","release_url":"https://github.com/ksfreitas/telaviva-oled/releases/tag/v0.2.0"}
```

| `status` | Meaning | Fields |
|---|---|---|
| `update_available` | The remote version is newer than the installed version. | `remote_version`, `release_url` |
| `up_to_date` | The remote version is the same as or older than the installed version. | `remote_version` |
| `no_release` | HTTP 404, or the release is a draft or pre-release. | none |
| `rate_limited` | HTTP 403 or 429. | none |
| `http_error` | Any other non-200 status. | none |
| `invalid_response` | HTTP 200 with an unusable body. | none |

On a 200 response the core reads `tag_name`, `draft` and `prerelease`; all other fields are ignored. `tag_name` must match `^[vV]?[0-9A-Za-z.+-]+$` after trimming, and `remote_version` is the tag without its leading `v` or `V`.

`release_url` is always built by the core as `https://github.com/ksfreitas/telaviva-oled/releases/tag/<tag_name>`. The `html_url` sent by the server is never used.

Version comparison rules:

- A version is `MAJOR.MINOR.PATCH`, optionally followed by a fourth numeric revision for compatibility with existing release tags such as `v0.1.3.1`. Each component is an unsigned decimal number without leading zeros. An optional `-prerelease` uses dot-separated `[0-9A-Za-z-]+` identifiers; optional `+build` metadata is ignored. A single leading `v` or `V` is accepted for tags only.
- Two or more than four numeric parts, empty parts, signs or spaces are malformed.
- Versions compare numerically in major/minor/patch/revision order; a missing revision is zero. Thus `0.1.3` equals `0.1.3.0`, `0.1.3.1` is newer than `0.1.3`, and `0.1.4` is newer than both. With equal numbers, a pre-release is lower than the release.
- A remote pre-release is never offered as an update.

### Camera lifecycle and display sleep

`monitor_display_state` accepts `monitor_id`, the current monitor connection `generation`, and `state` (`unknown`, `awake`, or `asleep`). Invalid states and unknown monitor IDs are rejected; stale connection observations are ignored. Each monitor snapshot reports `display_state`. Unknown state is not classified as asleep. When all eligible external monitors (stable identity, supported brightness, known baseline) are asleep, camera mode is `suspended`, capture is `stopped`, and the next-sample delay is null. Any awake eligible monitor above the brightness threshold permits monitoring. Brightness zero does not indicate display sleep.

The brightness threshold `presence_min_brightness_percent` (default 20, range 1 to 90; the comparison is strict, so a monitor exactly at the threshold does not count) applies in the same way. Presence checking needs at least one eligible monitor that is awake and above the threshold. Otherwise the camera is `suspended` with capture `stopped` and a null next-sample delay. Display status is `suspended_low_brightness` when an eligible monitor exists, and `suspended_no_monitor` when none does. When several suspension reasons apply, battery states take precedence, then `suspended_display_sleep`, then `suspended_low_brightness`, then `suspended_no_monitor`. The existing no-eligible-monitor suspension is unchanged. The level compared is the monitor's `baseline` while the app owns its brightness or a protection reason is active (presence or screensaver dimming, or a pending restore write), and the observed level otherwise. A monitor with `presence_dimmed` set always counts as above, so its return check keeps running; an unknown observed level also counts as above. There is no per-monitor absence count: the absence confirmation is one state for the camera, so a monitor crossing the threshold does not reset it unless that suspends the camera. A connected monitor that rises above the threshold, or a threshold lowered below it, starts a resume as described below. Newly discovered monitors do not trigger a resume.

`always_on_camera` (Keep camera on, off by default) retains an eligible capture session in `continuous_monitoring` mode during face and light-only checks. It does not bypass presence enablement, battery suspension, display sleep, camera errors, no-monitor suspension, or shutdown. Inference follows the configured intervals, and frames between checks are discarded. The absence confirmation and the wait for the return hold capture in `continuous_return` mode regardless of this setting. With it off, the camera closes between normal checks, also when keep awake is on. Presence observations received while disabled or suspended, or carrying an obsolete camera generation, are ignored.

Light-only retries keep `next_sample_in_ms` at 10000. The native adapter then holds capture for five seconds before assessing a fresh frame; completed assessments are approximately 15 seconds apart plus acquisition latency. Warmup uses a monotonic clock, performs no face inference, and does not count as absence. Initial acquisition and acquisition after settling each have a separate bounded timeout. Two usable-light results resume face checks.

Known-asleep targets receive no hardware writes. Sleep invalidates outstanding target actions; wake uses fresh brightness readback and existing ownership rules before protection or restoration writes. Screensaver protection remains an independent reason. Native detection follows OS-reported sleep and cannot guarantee detection of manual power-off when a monitor retains its logical connection.

### Camera selection history and resume sampling

`camera_history` is a read-only settings list of up to 8 camera IDs that the user selected, most recent first. Its first entry always equals `selected_camera_id`. A payload containing `camera_history` is rejected by `update_settings` with the error `camera_history is read-only`. Selecting a camera moves it to the front without duplicates, and selecting the camera already at the front changes nothing. `update_settings` bumps the camera generation only when the settings actually changed. Setting `selected_camera_id` to `null` (the system default camera) clears both the selection and the history. Files without the key load with an empty history, and a file that contains only `selected_camera_id` loads with that ID as a one-entry history. The key is additive to schema 1 and does not change ABI 1, but it carries the same compatibility caveat as the settings paragraph above: an older binary that rejects unknown fields may back up and reset a settings file that contains `camera_history`.

The native macOS shell resolves the effective camera when capture starts and when a camera connects or disconnects. It uses the first history entry that is currently connected and otherwise the system default camera. This fallback is a runtime decision and is never written back to settings, so a temporarily disconnected camera keeps its place at the front of the history and is used again after it reconnects. The settings picker shows the same effective camera.

A resume is triggered by an event rather than by a camera-mode transition: an eligible display going from asleep to awake, a monitor rising above the brightness threshold (or the threshold being lowered below it), power returning from battery to AC while battery suspension is on, or presence protection being re-enabled. On a trigger the core clears stale low-light state and resets `busy` or `unavailable` camera status to `unknown`; `permission` and `error` are not reset. The `retry_in_ms` timer for `busy` and `unavailable` (see the camera snapshot above) also ends here: when it elapses, the shell sends `unknown`, and the next sample follows after 1 second. In face mode, the snapshot reports `next_sample_in_ms` as 1000 until the first accepted camera report, instead of the configured interval. Later samples keep the configured interval, and `presence_sampling_interval_s` is unchanged. `light_only` keeps its existing cadence. In face mode, during an absence confirmation `next_sample_in_ms` is 1000, and while a screen is dimmed for absence it is `return_sampling_interval_s * 1000` (see [Absence confirmation](#absence-confirmation-2026-12-25)).

In face mode, when the camera has just opened for a single-frame or `continuous_monitoring` sample and its frame is assessed as `insufficient_light`, the native adapter keeps the camera session open for five seconds and discards frames while exposure settles. It assesses one frame at the end of that window and reports only that final result to the core. A usable frame is assessed normally. A dark final frame is reported as `insufficient_light`, so `low_light` and the `light_only` cycle start only when the settled sample is also dark. Once a later frame of the same session has been assessed, a dark frame is reported at once, and `continuous_return` never settles. In a dark room each single-frame face sample keeps the camera on about five seconds longer before it reports.

### Absence confirmation (2026-12-25)

After a face, a screen is dimmed only when four checks in a row find no face: the first check without a face, then three more, one per second, on the same camera session. Each of the three runs in `capture_mode` `continuous_return` with `next_sample_in_ms` at 1000. A face at any of them cancels the confirmation at once: `presence` is `present` again, the screen is not dimmed, and the normal checks resume. The fourth check confirms the absence and dims every protected awake screen at once. While a screen stays dimmed, the camera stays in `continuous_return` at the return interval until a face is found; the return interval setting now sets only this wait.

Without an earlier face, such as after launch or wake, or after a dark image or a camera failure cleared the last result, the first check without a face is an absence at once, with no confirmation. While "Keep awake" is checking presence, battery pause and display sleep do not suspend those checks, so the earlier face is kept. A check with no valid result (insufficient light, unavailable, camera lost) does not count as an absence, and it ends a confirmation.

While a confirmation runs, `presence` stays `present`, and the keep awake request and the lock stage do not change for a no-face check; they react only to the confirmed absence. Outside a confirmation and a dim for absence, the camera follows `always_on_camera`, and keep awake does not keep it open.

The core writes two lines for the confirmation to its diagnostic log, which `tv_diagnostics_drain` returns:

```
absence_check_started
absence_check_cancelled misses=2
```

`absence_check_started` is written at the first no-face check of a confirmation. `absence_check_cancelled misses=N` is written when a face ends it, where `N` is the number of no-face checks so far (1 to 3). A confirmed absence keeps writing `presence_dim`. The lines carry no image, score or identifier.

### Built-in display brightness follow

The native shell reports the built-in display with `builtin_display`, a runtime command that is not persisted. It takes `available` (Boolean, required), `brightness` (number or `null`), and `calibrating` (Boolean, required). `brightness` is a finite percentage from 0 to 100, or `null` when the level is unknown; the core keeps no stale level, so follow targets are computed only from a known level. An unknown key, a wrong type, or a `brightness` outside 0–100 or not finite returns a command error and leaves the state unchanged. A successful command increments the revision.

Follow is *active* when `ambient_follow_enabled` and `available` are both true. It is *applying* when it is active, `brightness` is known and `calibrating` is false. While applying, each eligible monitor gets `follow_raw = round(normalized_to_raw(curve(brightness)))`, clamped to the monitor's raw range. A monitor is eligible when its brightness feature is supported, its identity is stable, and `ambient_curves` holds a complete curve for its ID, meaning at least two points. `curve` is piecewise linear through the knots (MacBook level, monitor percent): the origin (0, 0), then each saved point as (`builtin`, `monitor`) in ascending order, where each `builtin` is the MacBook level at which the monitor looks equal to the monitor at `monitor`% of its range. Below the first point it interpolates from the origin. Above the last point the monitor stays at the last point's `monitor` percent, so a last point below 100 caps the monitor there; add a 100% point to let it reach full brightness. Inputs below 0 or above 100 are clamped.

When follow is not applying, `follow_raw` is cleared and the monitor keeps its current baseline; follow issues no writes. When `follow_raw` is set, the baseline becomes `follow_raw` and `manual_override` is unchanged. A write is queued only when the monitor is awake, not dimmed by a protection reason, not already within one raw unit of `follow_raw` (observed or desired), and the bounded hardware queue accepts it. Presence or screensaver dimming keeps the dimmed level and updates only the baseline; when protection ends, the existing restore writes the baseline, which is the mapped value.

`set_brightness` is unchanged and still sets `manual_override` and the baseline, both as the whole raw unit. The calibration uses it to set the monitor to each point; the calibration slider for the MacBook screen is written by the native shell, not through this command. While calibration is in use the shell reports `calibrating: true`, which pauses follow as described above. `monitor_discovered` also recomputes `follow_raw` for the new monitor.

The top-level `ambient` snapshot object reports `enabled` (the `ambient_follow_enabled` setting), `available`, `active`, `calibrating`, and `builtin_percent`:

```json
"ambient": { "enabled": true, "available": true, "active": true, "calibrating": false, "builtin_percent": 44 }
```

`active` equals `enabled && available`, and `builtin_percent` is `null` when unknown. Each connected monitor reports `follow` and `protected`. `follow` describes eligibility whether or not follow is enabled: `eligible` (supported, stable identity, complete curve), `uncalibrated` (supported and stable, curve missing or incomplete), `unsupported` (no DDC brightness), or `unstable` (ambiguous identity; writes are blocked). The popup hides the brightness slider when `ambient.active` is true and `follow` is `eligible`. `protected` is `false` when the monitor ID is in `protection_disabled`.

Settings add `ambient_follow_enabled` (Boolean, default `false`), `ambient_curves` (a map from monitor ID to an AmbientCurve, default `{}`), and `protection_disabled` (default `[]`). An AmbientCurve has `points`, a list of objects `{ monitor, builtin }`. `monitor` is a finite number greater than 0 and at most 100 (the monitor's brightness percent), and must be strictly ascending across the list, so there are no duplicates. `builtin` is a finite number from 0 to 100 (the MacBook level percent at which the monitor looks equal to the monitor at `monitor`%), and must be non-decreasing across the list. A curve holds at most 32 points and is complete with at least 2. Legacy objects with the fixed keys `p1`, `p5`, `p10`, `p15`, `p20`, `p25`, `p50`, `p75` and `p100` are accepted on input and read as points `{ monitor: N, builtin: pN }`, skipping null keys; they are never emitted. The map holds at most 128 entries, each key 1–512 bytes. `protection_disabled` is stored as a sorted, unique set of monitor IDs, at most 128 entries, each 1–512 bytes. An ID's absence from `protection_disabled` means protection is on for that monitor. Entries for monitors that are not connected are kept. A settings update larger than the 64 KiB `tv_submit` limit is rejected.

`update_settings` replaces `ambient_curves` and `protection_disabled` as a whole when present, as it does `screensaver_targets`. Omitted keys are untouched, and unknown keys remain an error. After a change to `ambient_follow_enabled`, `ambient_curves` or `protection_disabled`, follow targets and protection reasons are recomputed. A monitor newly added to `protection_disabled` has its presence dim and screensaver dim cleared, and those are restored through the existing restore path. Removing an ID restores protection with no immediate dim; the next evaluation applies normally.

As with the earlier additive schema-1 fields, a build without these fields treats a `settings.json` that contains them as corrupt, because it rejects unknown fields. It renames the file to `settings.json.corrupt` and starts from defaults. Older files load with defaults in newer builds. The `points` curve form follows the same rule for builds from before this change.

Built-in display writes use DisplayServices and the automatic brightness setter.

### Local inference C ABI

Header: [`include/telaviva_inference.h`](include/telaviva_inference.h). `TvInferenceResult` contains integer `status` and floating-point `confidence`. `tv_inference_create` and `tv_inference_create_with_provider` load absolute app-bundled runtime/model paths. Provider values currently implemented are CPU (`0`), CoreML candidate (`1`, macOS builds only) and DirectML candidate (`2`, see the [windows-version](#windows-version) section); candidate selection may fall back to CPU and does not promise that every operation runs on CoreML or DirectML.

`tv_inference_detect_bgra` accepts caller-owned top-down BGRA8 bytes with length, width, height, and stride, and returns status: absent `0`, present `1`, or insufficient light `2`; negative values indicate invalid argument `-1`, runtime `-2`, model `-3`, or panic `-4`. It never returns `3` (unavailable), which only the create functions return, and it never returns `4` (unusable), which only `tv_inference_detect_gray8` returns. `tv_inference_assess_light_bgra` performs quality-only light assessment, returning `0` for sufficient light, `2` for insufficient light, or a negative error. `tv_inference_coreml_available` reports runtime capability, while `tv_inference_selected_provider` reports the selected provider. Call `tv_inference_destroy` to release the handle. Frame data is processed synchronously and is not retained or logged.

`tv_inference_detect_gray8` is the single-channel entry point for infrared frames. It takes caller-owned, top-down, 8-bit single-channel bytes with `len`, `width`, `height` and `stride` (`stride >= width`), and writes `out_result` as the other detect functions do:

```c
int32_t tv_inference_detect_gray8(TvInferenceHandle *handle, const uint8_t *bytes, size_t len,
                                  uint32_t width, uint32_t height, size_t stride,
                                  TvInferenceResult *out_result);
```

The header adds the status constant `TV_INFERENCE_UNUSABLE` with the value `4`. Return values:

| Return | When |
|---|---|
| `TV_INFERENCE_ERROR_INVALID_ARGUMENT` (`-1`) | A null pointer, a zero dimension or one over 8192, `stride < width`, `len < stride * height`, or a frame larger than 256 MiB. |
| `TV_INFERENCE_UNUSABLE` (`4`) | The sampled mean is below `IR_MIN_MEAN` (12), or the fraction of samples at or above 250 is above `IR_MAX_SATURATED_FRACTION` (0.30). The model does not run and the confidence is `0`. |
| `1` (present) or `0` (absent) | As for BGRA: the maximum score is at or above the model threshold (0.50 for RetinaFace). |
| `-2`, `-3`, `-4` | Runtime, model and panic errors, as for BGRA. |

The usability check runs on the same roughly 64 by 64 sampling grid as the existing luma measurement. A usable frame goes to the same model session and the same letterbox and RetinaFace preprocessing, with the gray value replicated into B, G and R. The preprocessing contract is therefore that, for a usable frame, the result equals `tv_inference_detect_bgra` on the same frame with the gray value replicated into B, G and R. `out_result->status` mirrors the return value. The change is additive: no inference ABI version constant is added, and `tv_inference_detect_bgra` and `tv_inference_assess_light_bgra` do not change.

`tv_inference_detect_bgra_scored` and `tv_inference_detect_gray8_scored` take the same arguments as the two functions above, plus the minimum face confidence:

```c
int32_t tv_inference_detect_bgra_scored(TvInferenceHandle *handle, const uint8_t *bytes, size_t len,
                                        uint32_t width, uint32_t height, size_t stride,
                                        float min_confidence, TvInferenceResult *out_result);
int32_t tv_inference_detect_gray8_scored(TvInferenceHandle *handle, const uint8_t *bytes, size_t len,
                                         uint32_t width, uint32_t height, size_t stride,
                                         float min_confidence, TvInferenceResult *out_result);
```

`min_confidence` is a fraction from `0.05` to `1`; a value outside that range, or not finite, returns `TV_INFERENCE_ERROR_INVALID_ARGUMENT`. The status is present when the best score is at or above the minimum. `out_result->confidence` is that best score even when the status is absent, and `0` when no score reaches `0.05` or the model did not run. The other statuses and errors are those of the functions above, which do not change and keep the model threshold of 0.50. The shells use the scored functions for camera frames ([ADR 0055](adr/0055-user-adjustable-face-confidence.md)), and the device self-test keeps the unscored ones.

NPU providers are not implemented.

## External monitor hardware keys

Settings schema 1 adds `hardware_keys_enabled` (Boolean, default false) and the integer `brightness_key_step` and `volume_key_step` settings (1–15 percentage points, default 5), which set how far each brightness or volume key press moves the monitor. Older files load with routing disabled and the default steps; older binaries that reject unknown fields may reject newly saved settings. Enabling keyboard routing does not enable presence protection or camera access. Shift+Option moves a fixed 1 point.

Settings schema 1 also adds `osd_brightness_enabled` (Boolean, default true) and `osd_volume_enabled` (Boolean, default false), which control the on-screen indicator that the native shells draw when a hardware key press is accepted. The shells read them from the snapshot `settings` object and save them with `update_settings`. The core only stores them and carries no text. Older files load with the defaults, and toggling either one does not change the camera generation. No ABI function was added; the ABI version and header are unchanged.

`set_brightness` and `set_volume` optionally accept `connection_generation`, an unsigned integer matching the target monitor's current connection generation. Missing values preserve the existing manual-control API. A malformed or stale supplied generation is rejected before any action, desired value, baseline, or revision changes. Manual state changes only after the bounded hardware queue accepts the action. This is additive to core ABI version 1.

The native macOS shell reserves brightness keyboard intent only for an eligible external monitor under the cursor, reserves volume keyboard intent only for the external monitor that is the current default sound output, and submits both through these manual-control commands. The mute key reserves a volume intent of 0 or the remembered level for the sound-output monitor. The initial down event selects the monitor; repeats retain that target through release. Supported brightness and speaker volume controls are independent. Values use normalized 0–100; retained intent accumulates repeat steps until readback catches up. Sleeping, disconnected, ambiguous, or unsupported targets do not receive keyboard writes. Brightness keys for a monitor that ambient follow controls (`follow` is `eligible` while `ambient.active` is true) are passed through unchanged instead. Input permission/status presentation and the event tap are native-shell concerns, outside the Rust snapshot contract. Brightness keys sent as plain key-down and key-up events with key codes 144 and 145 are recognized too; the event tap acts only on those key codes and never reads typed characters.

## windows-version

### Local inference C ABI additions

Header: [`include/telaviva_inference.h`](include/telaviva_inference.h). These additions are backward compatible: existing functions and values are unchanged, and the core ABI version (`TV_CORE_ABI_VERSION`) stays `1`.

Provider values:

| Constant | Value | Contract |
|---|---|---|
| `TV_INFERENCE_PROVIDER_CPU` | `0` | CPU. Always available. |
| `TV_INFERENCE_PROVIDER_COREML_CANDIDATE` | `1` | CoreML candidate. Only macOS builds register it; other builds fall back to CPU. |
| `TV_INFERENCE_PROVIDER_DIRECTML_CANDIDATE` | `2` | DirectML candidate. An unavailable or failing DirectML registration falls back to CPU. |
| `3` | reserved | Reserved. NPU providers are out of scope. The create functions reject it with `-1`. The value `3` is also the create-function unavailable status and is not a provider value. |

```c
int32_t tv_inference_create_with_provider_device(const char *runtime_abs_path,
                                                 const char *model_abs_path,
                                                 int32_t provider,
                                                 uint32_t device_index,
                                                 TvInferenceHandle **out_handle);

int32_t tv_inference_directml_available(void);
```

`tv_inference_create_with_provider_device` is `tv_inference_create_with_provider` with a DirectML adapter index added. It has the same paths, return codes and handle rules as `tv_inference_create`. `device_index` is an index into the DXGI adapter enumeration order (`IDXGIFactory1::EnumAdapters1`) as seen by ONNX Runtime for provider `2`. For provider `1` (CoreML), it selects compute units: `0` = `ALL`, `1` = `CPUAndNeuralEngine`, `2` = `CPUAndGPU`; other values return `-1`. Provider `0` ignores the index. Registration failure falls back to CPU and `tv_inference_selected_provider` reports `0`. Index `0` gives the same session as `tv_inference_create_with_provider`. An index that ONNX Runtime cannot register falls back to CPU: the return value is still `0` and `tv_inference_selected_provider` reports `0`. On the Windows development desktop the `EnumAdapters1` index selected the same physical adapter as the DXGI and DXCore LUID classification (index 0 the discrete RTX, index 1 the integrated Radeon, confirmed by per-LUID GPU utilisation); this is one machine, so the Windows shell still takes the index from the live DXGI catalog and never assumes it.

`tv_inference_directml_available` returns `1` only when all of these hold: the build was compiled with the `directml` cargo feature (off by default; the shipped Windows `telaviva_inference.dll` enables it), the platform supports DirectML, a successful create call has initialized the runtime, and the loaded runtime lists the DirectML provider. In every other case it returns `0`, including builds without the `directml` feature and calls made before the runtime is initialized. It never returns an error and does not need a created detector.

`tv_inference_selected_provider` returns `2` when the session was built with DirectML.

The shipped Windows runtime is the DirectML build of ONNX Runtime 1.20.1, installed as `onnxruntime.dll`. Its DirectX and DirectML dependencies are delay-loaded, so the CPU provider works where DirectML is missing, and a single runtime serves every device (the runtime path is bound once per process). `DirectML.dll` is the operating system's copy and is not redistributed. Which device runs detection is chosen by the setting below.

## inference-device-selection

### Setting `inference_device`

Settings schema 1 adds `inference_device`, a string with default `"auto"`. Older files load with `auto`; as with the earlier additive schema-1 fields, a build without this field treats a `settings.json` that contains it as corrupt, because it rejects unknown fields. This is additive to core ABI version 1 and changes no function signature.

| Value | Meaning | Used on |
|---|---|---|
| `auto` | The platform chain, validated, with CPU fallback | both |
| `cpu` | CPU provider only | both |
| `ane` | CoreML with the Neural Engine preference | macOS |
| `gpu` | CoreML with the GPU preference | macOS |
| `gpu:<vendor>:<device>:<ordinal>` | A specific GPU: 4 lowercase hex digits for the PCI vendor and device ids, then the decimal ordinal among adapters with the same ids (1 to 3 digits) | Windows |

`update_settings` accepts `inference_device` as a string of at most 32 characters in exactly one of the shapes above, and rejects anything else (empty, uppercase, a missing segment, a non-string) with an error that names `inference_device`, leaving the settings unchanged. The core accepts every shape on every platform and does not know the platform; a shell that cannot map a stored value to a present device behaves as `auto` for that run, reports it as unavailable, and keeps the stored value.

### Windows behavior

- `auto` uses the first non-software adapter that DXCore reports as integrated (`IsIntegrated`, matched to the DXGI adapter by LUID) and has no failure marker, and the CPU otherwise. A discrete GPU, or an adapter whose kind could not be classified, is never chosen by `auto`, but can be chosen by its id.
- An accelerated device is used only after it creates a session with provider `2`, returns present for the bundled self-test frame as a CPU reference session does, and answers within 250 ms. It does not need to be faster than the CPU. On any failure, and on a runtime error later, detection moves to the CPU and the failed frame is retried there.
- Under `auto` a failure writes a marker `(device id, driver, app version)` to `inference-failures.json`, which later launches respect until the driver or app version changes. An explicit choice neither reads nor writes markers.
- The shell exposes a report (requested id, active id and label, a state of `ok`, `auto_cpu`, `unavailable` or `failed`, and the failure reason) to the Advanced page. It is not part of the core snapshot.

The Windows Advanced page lists Automatic, each hardware GPU by name and kind, and CPU.


### macOS behavior

The Advanced page lists Automatic, Neural Engine preference, GPU preference and CPU. The shell forwards changes through `PresenceCamera.setInferenceDevice`, releases the detector, and creates the new session lazily at the next face-detection request. A shell-owned observable report carries requested/active ids, active label, state (`ok`, `auto_cpu`, `unavailable`, `failed`), failure reason and whether the session has been decided; none of this enters the shared core snapshot.

CoreML uses the provider's string `MLComputeUnits` option through the versioned runtime API. macOS bundles ONNX Runtime 1.23.0 with unchanged `ort` rc.9/API 20 bindings; Windows retains 1.20.1. The initial macOS 1.22.0 target was replaced after reproducing a runtime process-exit mutex abort, including CPU-only sessions.

The shell checks the bundled self-test frame against a CPU reference and a 250 ms budget for the first detection of each preference session on both platforms, because the first CoreML inference compiles lazily. A candidate failure selects CPU; a runtime accelerator error retries the same frame on CPU and retains CPU for the preference session, including after idle detector release. Successful validation is also retained across idle recreation. A changed preference resets the decision. A foreign-platform id is retained, behaves as Automatic and reports `unavailable`. CoreML preferences do not prove which physical compute unit executed individual operators. No network use is added.

## Laptop display protection

The laptop's built-in screen is a protectable display in the shared core, under the reserved id `"builtin"`. The core decides and the macOS shell applies. The change is JSON only: ABI version `1` (`TV_CORE_ABI_VERSION`) and settings schema `1` are unchanged, no function signature changes, and the built-in screen never appears in the snapshot `monitors` object. The behavior is in [ARCHITECTURE.md](ARCHITECTURE.md) and the decision is in [ADR 0035](adr/0035-laptop-display-protection-and-auto-brightness.md).

This section supersedes the earlier ranges for `presence_min_brightness_percent` (now 1 to 90, not 10 to 90 or 0 to 90) and the protection level (1 to 50 percent, not 0 to 100).

### Command `builtin_display`

The command in [Built-in display brightness follow](#built-in-display-brightness-follow) gains two optional keys. It remains a runtime command and is not persisted.

```json
{ "type": "builtin_display", "available": true, "brightness": 62, "calibrating": false, "protectable": true, "holding": false }
```

- `protectable` (Boolean, optional, default `false`): the shell has a built-in screen whose brightness it can adjust. It stays `true` while the lid is closed, so the camera and display-sleep logic still see the screen.
- `holding` (Boolean, optional, default `false`): the shell holds the screen dimmed and has not finished restoring it. It is ignored unless `protectable` is `true`.
- A non-boolean `protectable` or `holding` returns a command error (`protectable must be boolean` or `holding must be boolean`) and changes no state. The validation of `available`, `brightness` and `calibrating` is unchanged.
- Freeze: while `holding` is `true` or any reason is active, `brightness` does not replace `builtin_percent`, which keeps the last undimmed level. Follow pauses until the freeze ends and then uses the next fresh report.
- `available: false` clears the built-in presence dim.

### Snapshot `builtin_protection`

A top-level object next to `ambient`:

```json
"builtin_protection": { "protectable": true, "protected": true, "available": true, "reasons": ["presence"], "target_percent": 1.0, "hold_auto_brightness": false, "holding": true }
```

- `protectable`: the last `protectable` value from `builtin_display`; `false` for a shell that never sends it.
- `protected`: `protectable` is `true` and `"builtin"` is not in `protection_disabled`.
- `available`: the last reported availability.
- `reasons`: `"presence"` and/or `"screensaver"`, in that order. Empty unless the screen is protected, available and not calibrating, and the core is open.
- `target_percent`: `null` without reasons; otherwise the protection level of `"builtin"` (see below).
- `hold_auto_brightness`: `true` when `builtin_auto_brightness_off_on_protection` is `true` and `reasons` is not empty.
- `holding`: the last `holding` value reported by the shell. It is `false` unless `protectable` is `true`.

### Snapshot `monitored_display`

A top-level object, next to `builtin_protection`:

```json
"monitored_display": { "id": "builtin", "automatic": true }
```

`id` is the selected display: the first connected entry of `monitored_display_history`, otherwise Automatic. Automatic picks the external monitor flagged `primary`, then the first usable external monitor by id, then the built-in screen when it is protectable and available. An external monitor is usable when its identity is stable and its brightness is supported. `id` is `null` when nothing resolves. `automatic` is `true` when `monitored_display_history` is empty.

The camera gate uses the first candidate in that order that is awake (the gate display), so a sleeping display falls through to the next one. The camera runs while the gate display is above its threshold or its level is unknown, and also while any display is presence-dimmed so that the return check continues. It is suspended for display sleep only when every candidate sleeps and no display is dimmed. Absence counting and dimming still cover every protected screen.

### Command `monitor_discovered` `primary`

The `monitor` object of `monitor_discovered` accepts an optional `primary` Boolean (default `false`; `primary must be boolean` otherwise). The macOS shell sets it from `CGDisplayIsMain`. It is a hint for Automatic only. A repeated `monitor_discovered` for the same id replaces the flag, so a change of the main display reaches the core at the next discovery of that monitor. Snapshot monitor objects report `primary`.

### Setting `builtin_auto_brightness_off_on_protection`

Boolean, default `false` (`setting must be boolean` otherwise). When `true`, the shell turns the system's automatic brightness off while protection dims the built-in screen, and turns it back on afterwards unless a fresh read says it is already on (a nil or off read still turns it on). When `false`, protection never reads or writes automatic brightness. The core publishes the decision as `hold_auto_brightness`. The notices for an unreadable or unchangeable automatic-brightness state are shell text in en-US and pt-BR, not core fields.

### Setting `monitored_display_id` and `monitored_display_history`

- `monitored_display_id`: a monitor id or `"builtin"`, or `null`. `null` selects Automatic and clears the history. A string moves to the front of the history, which holds at most 8 unique ids. Any other non-null value returns `monitored_display_id must be string or null`; an empty or over-long id returns `invalid monitored display ID`.
- `monitored_display_history`: read-only, most recent first. Its first entry always equals `monitored_display_id`. Setting it returns `monitored_display_history is read-only`.

Files without these keys load as Automatic with an empty history.

### Setting `presence_min_brightness_by_display`

A map from display id (a monitor id or `"builtin"`) to a threshold from 1 to 90 percent. Default `{}`. A stored entry in [0, 1) loads as 1. Keys are 1 to 512 bytes, and the map holds at most 128 entries. `update_settings` replaces the whole map, as it does `screensaver_targets`. A value out of range returns `invalid presence threshold by display`. Entries for disconnected displays are kept. The camera gate compares the level of its gate display (the first awake candidate, which is the monitored display unless it sleeps) with that display's entry, or with `presence_min_brightness_percent` when it has none. The Settings slider edits the monitored display's entry, or the global value when no display resolves.

### Setting `presence_min_brightness_percent`

The valid range is now 1 to 90 (the sections above give 10 to 90 and 0 to 90, which this section supersedes). The default stays 20. Out-of-range values, including 0, return `presence brightness threshold out of range` and nothing is stored. A stored value in [0, 1) is raised to 1 on load and the other settings are kept; a stored value below 0 or above 90 still fails validation as before.

### Setting `screensaver_targets` as the protection level

Keys are display ids, including `"builtin"` for the built-in screen. Stored values from 0 to 100 are accepted; a non-finite or out-of-range value returns `invalid screensaver target`. The applied level is clamped to 1 to 50 percent, and a display without an entry uses 1. The same level applies to presence absence and to the screensaver, for each protected monitor and for the built-in screen. Presence absence now uses this level too, which earlier builds did not.

### Setting `protection_disabled` with `"builtin"`

`protection_disabled` accepts `"builtin"` as a display id, validated like a monitor id. Adding it turns protection off for the built-in screen: the core clears the built-in presence dim, and the shell restores the screen. Removing it turns protection on again with no immediate dim.

### Diagnostics

- `builtin_protection reasons=<csv or none> target=<percent or none>` is written when the set of reasons changes.
- `presence_dim` for the built-in screen uses the reserved id, hashed like a monitor id (`monitor=id-xxxxxxxx`, see [ADR 0034](adr/0034-local-diagnostic-logs.md)).
- Shell lines (`builtin_dim`, `builtin_restore`, `builtin_restore_failed`, `builtin_recovery`, `auto_brightness_unknown`, `auto_brightness_not_changed`, `auto_brightness_restore_failed` and `auto_brightness_recovered`) are written by the shell to the unified log, not returned by `tv_diagnostics_drain`.
- Reconnect lines from the core: `dim_resumed monitor=id-xxxxxxxx baseline=N` (a parked dim restored after the monitor returned at the dimmed level), and `ownership_dropped` with `reason` `read_mismatch`, `read_failed`, `restore_failed` or `write_failed`. See the [reconnect section](#external-monitor-reconnect-restore--2026-10-21).

### Compatibility

- ABI version stays `1`. All changes are JSON fields and settings keys.
- Settings schema stays `1`. The new keys are optional with defaults, and older files load with those defaults. An older build that rejects unknown fields treats a file containing these keys as corrupt, renames it to `settings.json.corrupt` and starts from defaults, as it does for the earlier additive keys.
- Windows sends neither `protectable` nor `holding`, so the built-in policy is inert there. It receives the protection level applied to presence, the 1 to 90 threshold range and snapshot objects it ignores.
- The DisplayServices writes and the automatic-brightness setter are private macOS APIs.

## external-monitor-reconnect-restore — 2026-10-21

The command contract is unchanged, and the behavior below is runtime only: nothing is persisted. The rule and its rationale are in [ARCHITECTURE.md](ARCHITECTURE.md#external-monitor-reconnect-restore-and-whole-unit-manual-values--2026-10-21) and [ADR 0006](adr/0006-keep-brightness-restore-pending-after-failed-wake-readback.md#amendment-2026-10-21-restore-a-dim-after-reconnect).

### `monitor_discovered` and `monitor_disconnected`

- `monitor_disconnected` bumps the monitor's connection generation, drops its pending actions and removes it from the snapshot. Before removal, a dim the core holds on it is parked: the app owns the brightness and the device value differs from the baseline by more than 0.5 raw units. The parked entry keeps the baseline (rounded) and the dimmed raw value. Parking writes no log line.
- `monitor_discovered` for a known id bumps the connection generation and the camera generation and drops that id's pending actions, as before. A dim held by the monitor being replaced is parked first, then the rule below applies.
- Resume rule: the parked entry for the id is consumed only when the discovered identity is `stable` and brightness is supported. If the discovered raw value is within 0.5 of the dimmed raw value, the parked baseline is restored through the normal ownership path, which reads first and then writes. Otherwise the discovered raw value becomes the baseline and nothing is restored. An ambiguous or unsupported rediscovery leaves the entry parked. A parked entry is never used for another id.
- Log lines: `monitor_discovered` (with `raw` and `baseline`, both the device reading before any resume), `dim_resumed monitor=id-xxxxxxxx baseline=N` (only when a parked dim is restored), and `monitor_disconnected monitor=id-xxxxxxxx`.

### Lifetime and limits

- At most 16 parked entries. When a new entry would exceed the cap, the first id in key order is dropped, not the oldest.
- An entry lasts until a stable, supported discovery of its id, shutdown, or eviction. `tv_shutdown` discards every entry, so a parked dim is never restored on quit. A quit before the monitor returns loses the dim, and the next launch adopts the dimmed reading.
- A resumed monitor starts with no presence reason. If the user is still away, it dims again at the next absent check, or after the absence confirmation when a face was seen before (see [Absence confirmation](#absence-confirmation-2026-12-25)).
- On macOS the monitor id is vendor, product, serial and display UUID, without the connector location or the EDID UUID ([ADR 0045](adr/0045-macos-monitor-id-without-connector-path.md)), so a monitor on another port or dock keeps its id and is restored.

### Whole-unit manual values

`set_brightness` and `set_volume` store the mapped raw value as a whole unit (round, then clamp). The `desired` and `baseline` fields are therefore whole numbers that a DDC readback can match.

### Diagnostics

- `dim_resumed monitor=id-xxxxxxxx baseline=N`
- `ownership_dropped` with `reason` `read_mismatch`, `read_failed`, `restore_failed` or `write_failed`.

## Keep awake with presence

Settings schema 1 adds `keep_awake_with_presence`, a Boolean defaulting to false when absent. Enabling it adds an independent camera consumer: monitoring bypasses battery, display brightness and eligible-monitor gates, and keeps the configured inference cadence. Its checks are single-frame unless `always_on_camera` is on, and the camera stays open during an absence confirmation and while a screen is dimmed for absence (see [Absence confirmation](#absence-confirmation-2026-12-25)). It does not rewrite `always_on_camera`, `suspend_presence_on_battery` or protection settings. Brightness dimming retains its independent eligibility and the absence confirmation.

The strict command `{"type":"keep_awake_session","active":true}` reports native camera-monitoring eligibility. The field is required and Boolean, and unknown fields are rejected. Eligibility starts false until the shell reports it. Repeated identical values do not invalidate evidence. Changes while enabled invalidate camera generation and positive evidence; when disabled, the value is remembered without disturbing brightness-only camera behavior. Native shells veto activity separately for screensaver/display state without unnecessarily stopping local camera monitoring. A known locked/inactive/unknown-lock session or actual system sleep disables monitoring. Supported external-camera clamshell operation stays eligible while the OS session is awake. Native effects always require fresh evidence after a veto ends.

The additive `keep_awake` snapshot contains `enabled`, `requested`, `observation_id`, `generation`, `valid_for_ms` and `reason`. `requested` means current-generation positive evidence with an unexpired monotonic lease, not proof of OS acceptance. `observation_id` is the accepted positive capture timestamp (zero without evidence); pair it with camera `generation`. A positive sample grants the normal sampling interval plus 15000 ms, capped at 315000 ms. `valid_for_ms` reports only the remaining duration. Snapshot reads never renew it. A confirmed absence, not a single no-face check, revokes the request, as do low light, unavailable detection, generation invalidation, disabled setting or inactive session. `usable_light` alone cannot grant it.

With a sensor source (`presence_source` `sensor` or `camera_and_sensor`, see [home-assistant-sensors](#home-assistant-sensors)), the core renews this evidence itself, every 10 s on the sensor clock, while the sensor state is `present`, or `waiting` after a `present`. The camera light does not apply. Silence is not a failure: a sensor that last reported `present` keeps the evidence, with no time bound, until its state becomes `absent` or `unknown`. `unknown` covers a status other than `ok`, an unreadable value and a lost server connection.

Native drivers mirror the remaining lease with independent monotonic expiry and cannot extend it from a repeated token. They own temporary energy requests and guarded activity pulses, stop on explicit session/saver/power transitions, and expose local permission/policy status. These do not change global OS settings or the ABI version. The Windows shell consumes the same settings key, `keep_awake` snapshot and `keep_awake_session` command; it uses `SetThreadExecutionState` and zero-displacement `SendInput` mouse moves, reports a policy-blocked status when synthetic input resets are blocked, and is covered by native fake-backend tests. See [ADR 0040](adr/0040-presence-driven-idle-inhibition.md) and the [detailed contracts](specs/archived/keep-awake-with-presence/contracts.md).

## lock-on-absence — 2026-10-29

The opt-in lock after confirmed absence adds settings, a snapshot `lock` block and one command. The core decides when an absence action is due; the shell performs it, confirms it and reports the result. The action is either locking the session (`lock`, the default) or starting the operating system's screensaver (`screensaver`), chosen with `absence_action`. The screensaver action was added on 2026-12-21. The rule and its reasons are in [ADR 0041](adr/0041-lock-session-on-confirmed-absence.md) and the [feature contracts](specs/archived/masked-face-detection-and-lock-on-absence/contracts.md). The lock is implemented on macOS and Windows.

### Settings `lock_on_absence`, `absence_action` and `lock_delay_s`

| Key | Type | Default | Validation |
|---|---|---|---|
| `lock_on_absence` | Boolean | `false` | None. Enables the lock stage after a confirmed absence. |
| `absence_action` | string | `"lock"` | `"lock"` locks the session; `"screensaver"` starts the operating system's screensaver. `update_settings` rejects any other value with `unsupported absence action`, and nothing is stored. On load a missing value, or an unknown stored value, is read as `"lock"`. |
| `lock_delay_s` | number | `5` | `update_settings` accepts 1 to 300 and rejects any other value, with nothing stored. On load a stored value is clamped into 1 to 300. The shells show whole seconds. Both actions share this wait. |

All three keys are whitelisted in `update_settings` and default when absent from a file. Example:

```json
{"type":"update_settings","settings":{"lock_on_absence":true,"absence_action":"screensaver","lock_delay_s":120}}
```

The lock stage runs only while `lock_on_absence` is true, presence protection is on, a display is presence-dimmed, the session is active and the camera is in face mode. With a sensor source, the presence verdict takes the place of the camera's face mode and light check: the stage runs only while the verdict is a confirmed absence. These conditions are the same for both actions. `lock_delay_s` is the time between arming (the absent sample that dimmed the display) and the confirming absent sample. Insufficient light, a present sample, an unavailable camera or a disabled option return the stage to `idle`, so no action is requested in unfavorable light. For `screensaver`, the request can come later than the delay; see [Screensaver action](#screensaver-action).

### Snapshot `lock`

```json
"lock": {
  "enabled": true,
  "stage": "armed",
  "requested": false,
  "token": null,
  "action": "lock"
}
```

| Field | Type | Meaning |
|---|---|---|
| `enabled` | boolean | Mirrors `settings.lock_on_absence`. |
| `stage` | string | `idle`, `armed`, `requested`, `locked` or `failed`. `idle` when the option is off. `locked` means that the absence action is in effect. |
| `requested` | boolean | `true` only in stage `requested`; the shell must run the action now. |
| `token` | number or null | Unique per request, a counter starting at 1 for each core instance. Non-null only in the stages `requested`, `locked` and `failed` for the current episode. |
| `action` | string | `"lock"` or `"screensaver"`. While a token exists, the action fixed when that request was made; otherwise `settings.absence_action`. The shell takes the executor from the snapshot that carries the token, never from its own settings. |

- `idle`: no absence episode is being timed.
- `armed`: a display was dimmed by an absent sample and the delay is running.
- `requested`: the absence action is due. For `action` `lock` the shell must lock the session now; for `action` `screensaver` it must start the screensaver now. A shell executes a request once per token and remembers the last token it handled; a snapshot with the same token and `requested: true` is not executed again.
- `locked`: the absence action is in effect. For `action` `lock`, the shell confirmed the lock; while the session is inactive the camera is `suspended`, and the stage stays `locked` until the session becomes active again or no display is presence-dimmed any more. For `action` `screensaver`, the screensaver the app started is running; the camera is `suspended` while it runs or while the session is inactive, and the stage stays `locked` until the screensaver has ended and the session is active, or no display is presence-dimmed any more.
- `failed`: the shell reported `ok: false`. The display stays dimmed, and no second request is made in the same absence episode.

When the session becomes active again (`lock`), or when the screensaver has ended with the session active (`screensaver`), the stage returns to `idle`, the camera generation changes and the camera resumes; the first sample follows about 1 second later.

### Command `lock_result`

```json
{"type":"lock_result","token":3,"ok":true}
```

| Field | Type | Rule |
|---|---|---|
| `token` | number | Must equal the current request token. Any other token is accepted and ignored. |
| `ok` | boolean | `true` only when the shell confirmed that the absence action is in effect: the session is locked, or the screensaver the app started is running. `false` when the request failed or was not confirmed in time. |
| `error` | string, optional | Short code such as `unavailable` or `not_confirmed`, for either action. No identifiers; at most 64 characters. |

Unknown fields are rejected, as in the other commands.

For the screensaver action the shell sends the screensaver state before the result, in this order:

```json
{"type":"screensaver","state":"active"}
{"type":"lock_result","token":3,"ok":true}
```

A `lock_result` with `ok: true` that arrives while the screensaver is not reported as active leaves the stage `locked`, and the next sync releases it. The camera then resumes, and the presence dim stays until a present sample. This fails safe.

### Screensaver action

With `absence_action` set to `screensaver`, the trigger is the same as for the lock. The request has one extra condition: it waits until every presence-dimmed display has no brightness write pending, for at most 10 seconds beyond `lock_delay_s`. A write that failed counts as settled. The lock action does not wait for this.

- The shell starts the screensaver that the operating system is configured to use. The app does not pick one, does not dismiss it, and does not change any operating system preference, including whether a password is required on resume. On Windows, when no screensaver is configured, the blank screensaver that ships with Windows is started.
- The shell confirms the start within 3 seconds, and then reports it with the ordering rule above.
- While the stage is `locked` with `screensaver`, the camera is `suspended` while the screensaver runs or the session is inactive. It resumes when the screensaver ends with the session active.
- The presence dim is kept while the screensaver runs. Brightness is restored only by the normal presence path, after a face is seen again.
- The `screensaver` input also re-evaluates the lock stage. Each shell must submit `{"type":"screensaver","state":"inactive"}` when the screensaver it started ends.
- A screensaver that the user or the operating system started never enters `locked`, so it never holds the camera.
- Diagnostics: `lock_armed`, `lock_requested`, `lock_ok` and `lock_failed` carry `action=lock` or `action=screensaver`, and a failure logs `lock_failed action=<action>`, followed by `error=<code>` when the shell gives one. `lock_released action=<action>` is logged when the held stage ends.

### Session state reporting

When `lock_on_absence` or `keep_awake_with_presence` is on, each shell reports `{"type":"keep_awake_session","active":<bool>}` on every session lock, unlock, fast user switch and screensaver change. `active` is `false` while the session is locked. The core relies on this report to suspend the camera while locked and to resume after unlock. With a sensor that decides presence (`presence_source` `sensor` or `camera_and_sensor`), an unlock or the end of a screensaver also releases the presence dims and forgets the last camera result and the last verdict, so an earlier absence is discarded: the sensor's absence counts again only after the sensor reports presence.

### Compatibility

- ABI version stays `1`. The C headers do not change, and no function signature changes. The settings, the `lock` block and `lock_result` are JSON.
- Settings schema stays `1`. The three keys are optional with defaults. A 0.1.7 file, which has no `absence_action`, loads as `"lock"`, with its enable state and wait kept. An older build that rejects unknown fields treats a `settings.json` that contains `absence_action` as corrupt: it renames the file to `settings.json.corrupt` and starts from defaults, as it does for the earlier additive keys.
- With the option off (the default) the stage is always `idle`, and the snapshot differs from the previous release only by the `lock` block, with `enabled: false` and `action: "lock"`.

## infrared-presence-detection

Windows only. The decision is recorded in [ADR 0053](adr/0053-infrared-presence-detection-on-windows.md). The field and command rules are in the paragraphs after the camera snapshot and in the `presence_observation` and inference entries above. This section lists the interfaces that other modules and consumers may depend on.

| Interface | Kind | Consumer | Purpose |
|---|---|---|---|
| `infrared_presence` | Boolean setting, schema 1, default `true` | Windows shell (the macOS shell carries it through its codec) | Turns infrared presence on or off. A change bumps the camera generation. |
| `camera.sensor`, `camera.presence_sensor`, `camera.infrared_available`, `camera.infrared_status` | Snapshot fields | Native UI | The sensor for the next sample, the sensor behind the latest presence result, whether a partner exists, and the infrared state. |
| `infrared_status` | Command through `tv_submit` | Windows shell | Reports the outcome of the shell's infrared attempt. |
| `presence_observation.sensor` | Optional key | Windows shell | `color` (the default) or `infrared`. Infrared accepts only `present` and `absent`. |
| `reconcile.sensor` | Optional key of the lifecycle `reconcile` event | Windows shell | The sensor of the camera session. A change restarts the session. |
| `tv_inference_detect_gray8` and `TV_INFERENCE_UNUSABLE` (`4`) | Inference C ABI export and status | Windows shell | Face detection on a top-down 8-bit single-channel frame. A dark or saturated frame returns `TV_INFERENCE_UNUSABLE`. |

The additions are additive: `TV_CORE_ABI_VERSION` stays `1`, the settings schema stays `1`, and the inference ABI gets no version constant. The macOS shell never reports an infrared capability, so its `camera.sensor` stays `color`. The pairing of an infrared source with the selected camera is internal to the Windows shell and is not a public interface.

## face-confidence

Both platforms. The decision is recorded in [ADR 0055](adr/0055-user-adjustable-face-confidence.md).

| Interface | Kind | Consumer | Purpose |
|---|---|---|---|
| `face_confidence_percent` | Number setting, schema 1, default `50`, from `30` to `90` | Both shells | The minimum face confidence, passed to the detector on every frame. |
| `presence_observation.confidence` | Optional number from `0` to `1` | Both shells | The best score of the frame. |
| `camera.face_confidence` | Snapshot field, number or `null` | Settings UI | The score of the last accepted `present` or `absent` observation. |
| `tv_inference_detect_bgra_scored`, `tv_inference_detect_gray8_scored` | Inference C ABI exports | Both shells (gray8 on Windows) | Detection with a minimum, returning the best score (see [Local inference C ABI](#local-inference-c-abi)). |

`update_settings` rejects a value outside the range with `face confidence out of range`. On load, a missing value is read as `50` and a stored value outside the range is clamped. A change applies from the next frame and does not restart the camera.

`confidence` is accepted only with `status` `present` or `absent`. A `null`, a string, a number outside `0` to `1`, or the key with any other status is rejected, including on a stale observation. An observation without it sets `camera.face_confidence` to `null`. The field is also `null` whenever `presence` is not `present` or `absent`. The core keeps only the last value, in memory, and writes it to no file or log.

```json
{"type":"presence_observation","status":"absent","captured_at_ms":1765300000000,"camera_generation":7,"confidence":0.56}
```

Both additions are additive: `TV_CORE_ABI_VERSION` stays `1` and settings schema stays `1`. An older build that rejects unknown fields treats a `settings.json` that contains `face_confidence_percent` as corrupt: it renames the file to `settings.json.corrupt` and starts from defaults.

## home-assistant-sensors

Home Assistant entity states as brightness and presence sources. The decision is recorded in [ADR 0061](adr/0061-home-assistant-sensors.md), which replaces the MQTT sensor source of [ADR 0060](adr/0060-mqtt-sensor-sources.md). The design reference is [specs/archived/home-assistant-sensors/contracts.md](specs/archived/home-assistant-sensors/contracts.md), and the hardware status is in [validation/hardware-checklist.md](specs/archived/home-assistant-sensors/validation/hardware-checklist.md). Everything here is additive to ABI version 1 and settings schema 1.

### Native shell Home Assistant ABI

Header: [`include/telaviva_core.h`](include/telaviva_core.h). The handle opens no socket, starts no thread, does no I/O and reads no clock. The shell reports its socket events, passes `now_ms` from its own monotonic clock, and performs the returned effects in order.

```c
typedef struct TvHa TvHa;
int32_t tv_ha_create(uint32_t abi_version, TvHa **out_ha);
int32_t tv_ha_step(TvHa *ha, const uint8_t *event, size_t event_len, TvBuffer *out);
int32_t tv_ha_receive(TvHa *ha, uint64_t connection, uint64_t now_ms,
                      const uint8_t *data, size_t data_len, TvBuffer *out);
void tv_ha_destroy(TvHa *ha);
```

| Function | Contract |
|---|---|
| `tv_ha_create` | Creates an idle handle: nothing configured, nothing connected. Returns `TV_ABI_MISMATCH` when `abi_version` is not 1, and `TV_INVALID_ARGUMENT` when `out_ha` is NULL. |
| `tv_ha_step` | Applies one UTF-8 JSON event (at most 64 KiB) and writes the JSON result to `out`. |
| `tv_ha_receive` | Feeds one complete WebSocket text message received on one `connection` (at most 16 MiB per call) and writes the JSON result to `out`. |
| `tv_ha_destroy` | Destroys the handle; NULL is ignored. Sockets the shell still holds are not closed. |

- Every written buffer is Rust-owned; free it with `tv_buffer_free`. A rejected event or message changes nothing and writes no buffer.
- The caller serializes calls on one handle. Do not destroy a handle while other calls run, and do not use it afterwards.
- `TV_INVALID_ARGUMENT`: malformed JSON, an unknown type or field, invalid server or sensor settings, or a NULL pointer. `TV_SIZE_LIMIT`: an event over 64 KiB, a token over 2048 bytes, or a message over 16 MiB. `TV_INTERNAL`: a panic or a poisoned lock.
- A message that arrives on a connection that is no longer current is ignored.

### Events

Each event is a JSON object with a `type` and a `now_ms` (unsigned integer). Unknown types and fields are rejected.

| `type` | Fields | Meaning |
|---|---|---|
| `configure` | `server`, `token`, `items` | Sets the main session. It connects only when `server.enabled` is true and `server.url` is not empty. A changed address or token connects at once, and a changed set of entity IDs reconnects; a sensor's name alone keeps the connection. `enabled: false` stops it. |
| `browse_start` | `url`, `token` | Opens the temporary session, which reads all entities once and also serves as the connection test. `url` must be normalized (see `normalize_url`). The same address and token keep a test that is already running; otherwise it restarts and its list is cleared. |
| `browse_stop` | none | Closes the temporary session and forgets its list. |
| `browse_list` | none | Returns the current list in `browse` of the same result. |
| `normalize_url` | `text` | Returns `url` in the result: the normalized address, or null when the input is refused. |
| `opened` | `connection` | The WebSocket is open. The core then waits for `auth_required`. |
| `closed` | `connection`, `error` | The WebSocket failed or closed. `error` is one of the codes in [Errors](#errors), or null. |
| `tick` | none | A deadline elapsed. |
| `suspend` | none | Sleep. Both sessions close their sockets with no retry, and a browse list still being read fails. |
| `resume` | none | Wake. The main session reconnects at once and clears its failure history, unless the token was refused. |

Result of `tv_ha_step` and `tv_ha_receive`:

```json
{ "effects": [
    { "type": "open", "connection": 7, "url": "ws://homeassistant.local:8123/api/websocket" },
    { "type": "send", "connection": 7, "text": "{\"type\":\"ping\",\"id\":3}" },
    { "type": "close", "connection": 7 },
    { "type": "submit_command", "command_json": "{\"type\":\"sensor_state\", ...}" } ],
  "next_deadline_ms": 150500,
  "browse": null,
  "url": null }
```

| Effect | Fields | Shell action |
|---|---|---|
| `open` | `connection`, `url` | Open a WebSocket to `url`: the normalized address with `ws` or `wss` in place of `http` or `https`, and the path `/api/websocket`. With `wss`, the operating system checks the certificate. |
| `send` | `connection`, `text` | Send one text message on the WebSocket. |
| `close` | `connection` | Close the WebSocket. |
| `submit_command` | `command_json` | Pass `command_json` verbatim to `tv_submit`. |

- Effects are performed in order. `next_deadline_ms` is the absolute time of the next `tick`, or null: keep one timer armed for it and re-arm it from every result.
- `browse` is null except after `browse_list`. `url` is set only by `normalize_url`.
- `tv_ha_receive` ignores messages for a connection that is not current or has not been reported `opened`.
- A result can end with a `submit_command` carrying a `sensor_state`, when one is due: at once when the connection, the error, or a sensor's status, `live` flag or boolean value changed; a numeric value or a `received_at_ms` change is sent at most once a second (see `sensor_state` under Core commands). Nothing is reported before the first `configure`.
- `now_ms` and the `at_ms` of the sensor commands must come from the same monotonic millisecond clock, which does not advance while the computer sleeps.

### Connection

- The Home Assistant WebSocket API only, from Home Assistant 2022.4. The app sends `auth`, `subscribe_entities`, `get_states` and `ping`, and nothing else. It never calls a service and never changes anything in Home Assistant.
- Handshake: the server sends `auth_required`, and the core answers `{"type":"auth","access_token":"..."}`. `auth_ok` makes the session connected. `auth_invalid` ends it with `auth`, and the core does not try again until the address or the token changes, or a browse test with the same address and token succeeds.
- The main session, with at least one item, sends `subscribe_entities` with the sorted, unique entity IDs of its items. With no item it sends nothing, because an empty filter would mean every entity. A `result` with `success: false` for the subscription ends the session with `subscribe_denied`.
- Events arrive as `event` messages. `a` maps each entity ID to its state (`s`) and attributes (`a`); `c` maps each entity ID to changes (`+` and `-`) received on this connection; `r` lists removed entity IDs. Unknown keys are ignored. Coalesced array messages are not requested.
- Keep-alive: after 30 s without a message the core sends `{"id":N,"type":"ping"}`, and 10 s more without any message closes the connection with `closed`. No `auth_ok` within 10 s of `opened` closes it with `closed`. A connection that is not open 15 s after `open` fails with `unreachable`.
- Message IDs increase from 1 on each connection. A message that is not the expected JSON closes the connection with `protocol`. A message over 16 MiB is refused by the shell, which closes the connection with `closed`.

### Errors

| `error` | Source | Retry |
|---|---|---|
| `unreachable` | transport: refused, no route, timeout | normal |
| `host_not_found` | transport: name resolution | normal |
| `local_network_denied` | transport, macOS only | normal |
| `tls_untrusted` | transport: certificate not trusted, expired or for another name | slow |
| `tls_failed` | transport: other TLS failure | slow |
| `auth` | `auth_invalid`, or an empty token | none |
| `subscribe_denied` | refused subscription | slow |
| `protocol` | a message that is not the expected JSON | normal |
| `closed` | the server closed, stopped answering, or sent a message over 16 MiB | normal |

Normal retries wait 1, 2, 5, 10 and 20 s, then every 30 s. Slow retries wait 300 s. `auth` never retries. A failure after a connection that lasted 60 s starts again at 1 s. A new configuration retries at once, and a resume retries at once unless the token was refused. Errors never repeat the address or the token.

### Reading states

| State | Numeric | Boolean |
|---|---|---|
| `unavailable` | `offline` | `offline` |
| `unknown` or empty | `waiting` | `waiting` |
| entity absent from the first event, or listed in `r` | `offline` | `offline` |
| other | finite number → `ok`, otherwise `invalid` | `binary_sensor` and `input_boolean`: `on` → present, `off` → absent, otherwise `invalid`. `person` and `device_tracker`: `home` → present, anything else → absent |

- `live` is true only after a `c` message changed the state of that entity on this connection. A state received in `a` is not live. `received_at_ms` is the time of the last message that carried the entity's state.
- A sensor's status is `ok`, `waiting`, `offline` or `invalid`, as in `sensor_state` below. A lost connection counts as the sensor being unavailable, never as absence.

### Browse session

```json
{ "state": "connected", "error": null, "truncated": false,
  "entities": [
    { "entity_id": "sensor.office_illuminance", "name": "Office light", "kind": "numeric",
      "device_class": "illuminance", "unit": "lx", "text": "52", "relevant": true } ] }
```

- `state` is `connecting`, `connected` (the list is ready) or `failed`, and `disabled` when there is no temporary session. `error` is a code from [Errors](#errors), or null.
- The temporary session reads the states once with `get_states`, then closes its connection. It does not retry: a refused token, a refused subscription or a connection cut off before the list is complete fails it at once.
- Listed: `numeric` entities in the domains `sensor`, `number` and `input_number` whose state is a finite number or that have a `unit_of_measurement`; `boolean` entities in the domains `binary_sensor`, `input_boolean`, `person` and `device_tracker`.
- `name` is the `friendly_name`, or else the entity ID. `name`, `text` and `unit` are cut at 64 characters on a character boundary.
- `relevant`: a numeric entity with `device_class` `illuminance` or unit `lx`; a `binary_sensor` with `device_class` `occupancy`, `motion` or `presence`; every `person` and `input_boolean`.
- Order: relevant first, then `name` ignoring case, then `entity_id`. At most 1000 entities are kept, relevant ones first; `truncated` is true when some were left out.
- A message over 16 MiB makes the shell close the socket and report `closed`.

### Core commands

`tv_submit` accepts three sensor commands. None is persisted. A rejected command returns `TV_INVALID_ARGUMENT` and changes nothing.

- `sensor_state`: `{ "type": "sensor_state", "at_ms": 120500, "connection": "connected", "error": null, "values": [ { "id": "s-1f3a", "status": "ok", "value": 142.0, "live": true, "received_at_ms": 120400 } ] }`. `connection` is `disabled`, `connecting`, `connected` or `disconnected`. `error` is null or a connection error code. `values` has at most 32 entries, each with `id`, `status` (`ok`, `waiting`, `offline` or `invalid`), `value` (a number or boolean exactly when `ok`, otherwise null), `live` and `received_at_ms` (null or an unsigned integer); all are required. A configured sensor that is not listed counts as `waiting`, and unknown ids are ignored.
- Emission: a `sensor_state` is sent at once when the connection, the error, or a sensor's status, `live` flag or boolean value changes. A numeric value, or a `received_at_ms` change alone, is sent only once a second has passed since the last `sensor_state` sent; while such a change waits, the result's `next_deadline_ms` is the time it is due.
- `sensor_tick`: `{ "type": "sensor_tick", "at_ms": 121500 }`. Sent when `sensors.next_tick_in_ms` elapses.
- `sensor_calibration`: `{ "type": "sensor_calibration", "monitor_id": "...", "active": true }`. While active, the monitor gets no target from the sensor or the laptop screen, and a configured monitor's `sensor_follow` is `calibrating`; `false` resumes following. Any monitor id is accepted, and at most 64 are kept as calibrating at once.
- The sensor clock, shared by `sensor_state` and `sensor_tick`, moves forward only. Follow changes happen only while `sensors.brightness_enabled` is true.

### Settings `sensors`

The object is the `sensors` key of the settings. It is written to `settings.json` only when it differs from the default, so the key is absent while it is default. The snapshot always carries it as `settings.sensors`. `update_settings` replaces the whole object. An invalid object rejects the update with a fixed message that names no address, token, entity ID or sensor. On load, an invalid or mistyped object becomes the default and the other settings survive. The token is not part of the object: the shell keeps it in the operating system's credential store.

```json
"sensors": {
  "server": { "enabled": true, "url": "http://homeassistant.local:8123" },
  "items": [
    { "id": "s-1f3a", "name": "Office light", "kind": "numeric", "entity_id": "sensor.office_illuminance" },
    { "id": "s-88c0", "name": "Desk radar", "kind": "boolean", "entity_id": "binary_sensor.desk_occupancy" } ],
  "brightness_enabled": true,
  "monitors": { "<monitor id>": { "sensor_id": "s-1f3a",
    "curves": { "s-1f3a": [ { "value": 5, "brightness": 12 }, { "value": 800, "brightness": 85 } ] } } },
  "presence_source": "camera",
  "presence_sensor_id": null,
  "absence_wait_s": 5
}
```

| Field | Rule | Default |
|---|---|---|
| `server.enabled` | Boolean | `false` |
| `server.url` | `""`, or the normalized address (see [Address and token](#address-and-token)); required when `enabled`; at most 300 bytes | `""` |
| `items` | At most 32; `id` unique; the list is at most 48 KiB serialized | `[]` |
| `items[].id` | 1 to 32 bytes of `a-z`, `0-9` and `-` | required |
| `items[].name` | 1 to 64 characters after trimming, no control characters | required |
| `items[].kind` | `numeric` or `boolean`, and it must fit the domain of `entity_id` (below) | required |
| `items[].entity_id` | `<domain>.<object>`, both `[a-z0-9_]+`, at most 255 bytes | required |
| `brightness_enabled` | Boolean: the sensors drive monitor brightness | `false` |
| `monitors` | At most 128 entries keyed by monitor id (1 to 512 bytes); each has `sensor_id` (null or a numeric item) and `curves` (at most 16, keyed by numeric item id) | `{}` |
| curve points | At most 32; `value` finite and strictly ascending; `brightness` 1 to 100, in any direction | none |
| `presence_source` | `camera`, `sensor` or `camera_and_sensor` | `camera` |
| `presence_sensor_id` | Null or the id of a boolean item | `null` |
| `absence_wait_s` | Whole number, 0 to 600 | `5` |
| whole object | At most 48 KiB serialized; unknown fields are rejected at every level | none |

- `items[].kind` must fit the domain of `entity_id`: `numeric` needs the domain `sensor`, `number` or `input_number`; `boolean` needs `binary_sensor`, `input_boolean`, `person` or `device_tracker`. Other domains are rejected.

#### Address and token

The settings hold the normalized address: `http://host[:port]` or `https://host[:port]`, with a lower-case scheme and host, and no user info, path, query or fragment. IPv6 hosts are in brackets, and a port equal to the scheme's default (80, 443) is left out. The `normalize_url` event applies the input rules: surrounding spaces and one trailing `/` are ignored; without a scheme the scheme is `http` and the port is 8123 unless one is given; with a scheme and no port, the scheme's default port applies. `ws`, `wss`, any path other than `/`, user info, a query and a fragment are refused. The WebSocket address is the normalized address with `ws` or `wss` in place of `http` or `https`, plus `/api/websocket`.

The token is kept in the operating system's credential store, keyed by the normalized address. On macOS it is a Keychain generic password with the service `com.telaviva.oled.homeassistant` and the address as the account. On Windows it is a generic Credential Manager entry with the target `TelaVivaOLED/homeassistant/<normalized address>`, persisted on the local machine. It is at most 2048 UTF-8 bytes. Changing the address, or removing the server, deletes the old entry.

### Snapshot

- Top-level `sensors`: `connection`, `error`, `next_tick_in_ms` (the earlier of the follow and presence timers, or null) and `values`, one entry per configured sensor in settings order, with `id`, `status`, `value`, `live` and `received_at_ms`. A sensor that was never reported is `waiting`, with null `value`, `live` false and null `received_at_ms`. A sensor that is removed, or whose settings change beyond its name, loses its state.
- Top-level `presence`:

```json
"presence": { "source": "camera_and_sensor", "state": "present", "by": "sensor", "problem": null }
```

`source` is `camera`, `sensor` or `camera_and_sensor`. `state` is `present`, `absent`, `waiting` (absence not confirmed yet), `unknown`, or `off` when neither presence protection nor keep awake is on. `by` is `camera`, `sensor` or `both` for the detectors that agree with `state`, or null. `problem` is null, `no_sensor`, `server_disconnected`, `sensor_offline`, `sensor_waiting` or `sensor_invalid`, and always null for the camera source.

- Each monitor gains `follow_active`, which is `none`, `laptop` or `sensor` and names what sets its brightness now. When the sensor source is off, in fallback, or not configured (a removed sensor, no sensor, or fewer than 2 points), `laptop` applies as long as the laptop screen applies. `sensor_follow` is `off` (sensor source off); `not_configured` (no sensor or no curve for the monitor, a curve of fewer than 2 points, or a monitor that is not eligible); `waiting` (no target yet, or the value lost for up to 30 s); `following`; `held` (after a manual change, until the mapped brightness moves 10 points); `calibrating`; or `fallback` (value lost for 30 s).
- `ambient.active` now describes only the laptop source. Shells decide that a monitor follows the laptop from `follow_active == "laptop"`.
- With `presence_source` `sensor`, `camera.mode` is `disabled`, because the sensor source never opens the camera. `camera.display_status` gains `suspended_sensor_present`: the camera is suspended, the source is `camera_and_sensor` and the sensor state is `present`. This status is checked before the other suspended reasons, including camera errors.

### Compatibility

- ABI version stays `1`. `TV_CORE_ABI_VERSION` is unchanged, `tv_ha_create` accepts version 1, and no existing function or struct changes. The `tv_mqtt_*` functions of ADR 0060 were never published and are removed.
- Settings schema stays `1`. `sensors` is optional and absent while default. A `sensors` object that holds the removed MQTT fields falls back to the default, and the other settings survive. As with the earlier additive keys, an older build that rejects unknown fields treats a `settings.json` that contains `sensors` as corrupt: it renames the file to `settings.json.corrupt` and starts from defaults.
- The new snapshot keys and sensor command types are additive JSON. A reader that ignores unknown snapshot keys is unaffected.

# Contracts: Infrared presence detection

All changes are additive. `TV_CORE_ABI_VERSION` stays `1`, and settings `schema_version` stays `1`. See [architecture.md](architecture.md) for the reasoning.

## Data Models

### Setting `infrared_presence`

Purpose: lets the user turn infrared presence detection off (FR-007).

| Attribute | Type | Default | Validation |
| --- | --- | --- | --- |
| `infrared_presence` | Boolean | `true` (serde default for files that lack it) | Must be a JSON Boolean. `update_settings` rejects other types with `setting must be boolean`. |

Saving a different value bumps the camera generation (existing rule for camera-relevant settings) and clears the infrared retry time.

### Snapshot `camera` block: new fields

| Field | Type | Values | Meaning |
| --- | --- | --- | --- |
| `sensor` | string | `color`, `infrared` | Sensor the shell opens for the next sample. `infrared` only when the setting is on, the capability is `available` and no retry is pending. Always `color` on a shell that never reports infrared (macOS). |
| `presence_sensor` | string or null | `color`, `infrared`, `null` | Sensor of the accepted observation behind `presence`. `null` when `presence` is null or `insufficient_light`. |
| `infrared_available` | Boolean | | The shell reported a paired infrared source for the selected camera. |
| `infrared_status` | string | `off`, `none`, `ready`, `active`, `unusable`, `permission`, `busy`, `unsupported`, `error` | `off`: setting off. `none`: no partner known. `ready`: partner known and no infrared failure waiting for its retry (or the retry time has passed). `active`: the last infrared attempt produced a result. The other values are the last infrared failure; color is in use until the retry. |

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

## API Contracts

### Core command `presence_observation` (changed)

Allowed keys: `type`, `status`, `captured_at_ms`, `camera_generation`, `camera_status`, plus the new optional `sensor`.

| Key | Rule |
| --- | --- |
| `sensor` | Optional. `color` (default) or `infrared`. Any other value: `invalid presence sensor`. |
| `status` with `sensor: "infrared"` | Only `present` or `absent`. `insufficient_light`, `usable_light` and `unavailable` with `infrared` are rejected (`invalid infrared presence status`): infrared failures use `infrared_status`. |

The existing intake rules (generation, mode, timestamp ordering, 60 s age) apply unchanged to both sensors. Effects of `present` and `absent` do not depend on the sensor. The only differences are that infrared observations do not modify `low_light` or `usable_light_samples`, and that they set `presence_sensor`.

### Core command `infrared_status` (new)

```json
{ "type": "infrared_status", "status": "available", "captured_at_ms": 1765300000000, "camera_generation": 7 }
```

| Key | Type | Rule |
| --- | --- | --- |
| `type` | string | `infrared_status` |
| `status` | string | `available`, `none`, `unusable`, `permission`, `busy`, `unsupported`, `error`. Other values: `invalid infrared status`. |
| `captured_at_ms` | u64 | Epoch milliseconds of the attempt. The same future-time and 60 s age rules as `presence_observation`. Ordering is checked separately from presence (`last_infrared_ms`). |
| `camera_generation` | u64 | A stale generation is silently ignored (Ok, no change), as for presence. |

Unknown keys are rejected (strict envelope). The command never changes `last_presence`, misses, dims, keep awake, lock, `camera_status` or `camera_failures`.

Errors follow the existing pattern: `tv_submit` returns the existing invalid-input code, and the snapshot is unchanged.

### Lifecycle `reconcile` event (changed)

The new optional key `sensor` (`color` default, `infrared`); any other value is rejected with `field sensor must be color or infrared`. A change of `sensor` with the same `camera_id` counts as a different camera: the step returns `stop = true` when the session is eligible, and deadlines are cancelled.

### Inference C ABI (new export)

```c
/* Single-channel 8-bit, top-down, stride >= width. Returns PRESENT, ABSENT or UNUSABLE,
   or a negative error. out_result->status mirrors the return value. */
int32_t tv_inference_detect_gray8(TvInferenceHandle *handle, const uint8_t *bytes, size_t len,
                                  uint32_t width, uint32_t height, size_t stride,
                                  TvInferenceResult *out_result);

#define/enum TV_INFERENCE_UNUSABLE 4   /* added to the anonymous status enum */
```

| Return | When |
| --- | --- |
| `TV_INFERENCE_INVALID_ARGUMENT` (-1) | Null pointer, zero or over-8192 dimension, `stride < width`, `len < stride * height`, frame larger than 256 MiB. |
| `TV_INFERENCE_UNUSABLE` (4) | The sampled mean is below `IR_MIN_MEAN`, or the saturated fraction (samples at or above 250) is over `IR_MAX_SATURATED_FRACTION`. The model is not run; confidence is 0. |
| `TV_INFERENCE_PRESENT` (1) / `ABSENT` (0) | As for BGRA: max score at or above the model's threshold (0.50 for RetinaFace). |
| -2 / -3 / -4 | Runtime, model and panic errors, as today. |

Preprocessing contract: the result equals `tv_inference_detect_bgra` on the same frame with the gray value replicated into B, G and R, unless the Phase 0 spike adopts percentile stretching (then documented here and in `api.md`). `tv_inference_detect_bgra` and `tv_inference_assess_light_bgra` do not change.

## Integration Contracts

### Windows backend (`ICameraBackend`)

- `open(cameraId, targetFps, CameraSensor sensor, callbacks)`. With `Infrared`, the backend opens the partner found by `findInfraredPartner` for `cameraId`. With no partner, it reports failure `unsupported` synchronously and through `onFailure`.
- `CameraFrame { sensor, layout (Bgra8 | Gray8), pixels, width, height, stride, steadySeconds }`. Gray8 frames are delivered only when illuminated, or when the source carries no illumination metadata.
- `CameraFailure` gains `sensor`. For infrared, the driver maps it with the infrared classifier:

| Condition | `infrared_status` |
| --- | --- |
| HRESULT `0x80070005` | `permission` |
| `InitializeAsync`/`StartAsync` failure, `MediaCapture.Failed`, `0xC00D3704` | `busy` |
| No partner, source not shareable, no usable IR format, `0xC00DAFC8` | `unsupported` |
| No illuminated frame before the 5 s acquisition deadline; `UNUSABLE` result | `unusable` |
| Anything else (conversion failure, negative inference code) | `error` |

- **Gray8 conversion** (`GrayConversion.h`, pure, tightly packed sources): L8 is copied as it is. L16 (little-endian) is shifted right by `max(0, bitLength(largest sample of the frame) - 8)`, so a left-aligned 16-bit sensor keeps its high byte and a right-aligned 10 or 12 bit sensor is scaled to 8 bits (unverified on hardware). NV12 keeps the Y plane. YUY2 keeps the luma byte, the even byte of each pair.
- **Warm-up**: an infrared frame less than `kInfraredWarmupSeconds` (0.8 s) after the session opened is released by the backend before any copy, and the driver ignores it as well. It is not analysed, and nothing is submitted for it.
- **Unusable grace** (driver): an `Unusable` analysis less than `kInfraredUnusableGraceSeconds` (3.0 s) after the open is ignored: nothing is submitted, and the session waits for a usable frame. If none arrives by the 5 s acquisition deadline, the result is `infrared_status unusable`. An `Unusable` analysis at 3.0 s or later reports `unusable` at once and closes the session.
- **Sensor change** (driver): a snapshot that changes `camera.sensor` while a session is opening or running stops it and starts a new sample at once. The change counts once, so a session that stays on color for lack of a partner is not restarted by later snapshots.
- **Close during open**: a close requested while `open()` is in flight tears the session down.

### Pairing rules (`findInfraredPartner`)

Input: the group records (sources with kind, device id, container id, panel, builtIn, shareable) and the selected color device id. Output: `explainInfraredPartner` returns `{partner, reason}`, where `partner` is an optional `{groupIndex, sourceDeviceId}` and `reason` is a stable English phrase. `findInfraredPartner` returns only `partner`. `shareable` is not checked here.

1. Every color source whose device id equals the selected id counts, in any group. A repeated color id is not an ambiguity. With no such source there is no partner (`no color source`).
2. Same group: take the infrared sources of every group that holds such a color source, one per device id, so a device listed in two groups, or twice in one group, is one candidate. Exactly one device gives the partner, in the lowest-index group that holds both the color source and that infrared source (`same group`). Several devices give no partner (`ambiguous: several infrared devices`).
3. Container, only when rule 2 found no infrared source in a color group: the infrared sources of infrared-only groups (every source infrared) whose container id matches the container id of a color source, one per device id. The PC container `{00000000-0000-0000-ffff-ffffffffffff}` qualifies only when both sources are built-in with the same non-empty panel. Exactly one device gives the partner, in its lowest-index group (`same container`). Zero gives `no infrared source` and several give `ambiguous: several infrared devices`. A color source with an empty container id never matches; when no color source has one, the reason is `no container id`.

Device ids and container ids compare case-insensitively; container ids also ignore braces.

Worked example, the Lenovo Performance Camera as the hardware reports it (ids shortened). Every source shares one container id, has no panel and is not built in:

| Group | Name | Sources |
| --- | --- | --- |
| 0 | IR Camera | infrared `IR` |
| 1 | RGB Camera | color `COLOR` |
| 2 | LenovoCam-Group | color `COLOR`, infrared `IR` |

Rule 1 finds `COLOR` in groups 1 and 2. Rule 2 finds one infrared device, `IR`, in group 2, which holds a color source, so the partner is `{groupIndex: 2, sourceDeviceId: IR}` (`same group`). Group 0 is not consulted. Without group 2, rule 2 finds nothing and rule 3 pairs `COLOR` in group 1 with `IR` in group 0 through the shared container: `{groupIndex: 0, sourceDeviceId: IR}` (`same container`).

### Windows strings (`Resources.resw`, en-US / pt-BR)

| Key | en-US | pt-BR |
| --- | --- | --- |
| `infrared.toggle` | Use the infrared sensor | Usar o sensor infravermelho |
| `infrared.help` | When the camera has an infrared sensor, presence works in the dark. Its light may glow. | Quando a câmera tem um sensor infravermelho, a presença funciona no escuro. A luz dele pode brilhar. |
| `infraredStatus.ready` | Infrared sensor ready | Sensor infravermelho pronto |
| `infraredStatus.active` | Infrared sensor in use | Sensor infravermelho em uso |
| `infraredStatus.unusable` | Infrared images unusable, using color | Imagens infravermelhas inutilizáveis, usando cores |
| `infraredStatus.permission` | Infrared sensor blocked by privacy settings, using color | Sensor infravermelho bloqueado pelas configurações de privacidade, usando cores |
| `infraredStatus.busy` | Infrared sensor in use or reserved by Windows Hello, using color | Sensor infravermelho em uso ou reservado pelo Windows Hello, usando cores |
| `infraredStatus.unsupported` | Infrared sensor not supported, using color | Sensor infravermelho não suportado, usando cores |
| `infraredStatus.error` | Infrared sensor error, using color | Erro no sensor infravermelho, usando cores |
| `cameraSensor.infrared` | infrared | infravermelho |

The final copy follows `docs/styleguide.md` copy rules (sentence case, en/pt parity) and may be adjusted during the implementation, keeping the keys.

## State Transitions

Infrared state per selected camera (core, `infrared.rs`). `t` is the timestamp of the input.

```
[none]      --infrared_status available-->            [ready]      (sensor = infrared if setting on)
[any]       --infrared_status none-->                 [none]       (sensor = color)
[ready]     --presence_observation sensor=infrared--> [active]     (failures = 0)
[active]    --presence_observation sensor=infrared--> [active]
[ready|active] --infrared_status unusable-->          [unusable]   (failures += 1; retry_at = t + 60 s / 5 min / 10 min; fallback_pending)
[ready|active] --infrared_status permission|busy|unsupported|error--> [<reason>]  (retry_at = t + 10 min; fallback_pending)
[<failure>] --any accepted observation with ts >= retry_at--> [ready]  (sensor = infrared)
[<failure>] --presence_observation sensor=color-->    [<failure>]  (fallback_pending = false)
[any]       --settings save that changes settings-->  [ready] if available, else [none]  (retry_at and failures cleared, fallback_pending = false)
[any]       --camera resume-->                        [ready] if available, else [none]  (retry_at and failures cleared, fallback_pending = false)
[any]       --selected camera change-->               [none]  (capability reset)
setting off --> snapshot infrared_status = off, sensor = color (state kept for when it is turned back on)
```

A failure report is ignored while the capability is `none`. Other camera generation changes (power, display state, brightness gate, lock) leave the retry wait unchanged.

Camera mode with infrared (core):

```
low_light && sensor == color  -> light_only (unchanged)
low_light && sensor == infrared -> face
```

# Contracts: Detection confidence setting and Settings parity

All changes are additive. `TV_CORE_ABI_VERSION` stays `1`, the settings schema stays `1`, and the inference ABI has no version constant.

## Data Models

### Setting `face_confidence_percent`

**Purpose**: the lowest detector confidence that counts as a face, for color and infrared frames.

| Rule | Value |
|---|---|
| Type | JSON number |
| Range | 30 to 90, inclusive |
| Default | 50 |
| Step | 5 in the UI. The core accepts any number in the range |
| Missing from the file | 50 |
| Finite but out of range in the file | Clamped to the range; other settings are kept |
| `update_settings` out of range or not finite | `TV_INVALID_ARGUMENT`; nothing is stored |
| `update_settings` with a value that is not a number | `TV_INVALID_ARGUMENT`; nothing is stored |

### Snapshot field `camera.face_confidence`

Number from 0 to 1, or `null`. It is the `confidence` of the last accepted `present` or `absent` observation. It is `null` when `camera.presence` is `null` or `insufficient_light`, and when that observation had no `confidence`. It is never written to the settings, the diagnostics or a log.

```json
"camera": { "mode": "face", "presence": "absent", "presence_sensor": "color", "face_confidence": 0.56 }
```

## API Contracts

### Command `presence_observation`: optional key `confidence`

```json
{ "type": "presence_observation", "status": "absent", "captured_at_ms": 1798041600000,
  "camera_generation": 7, "confidence": 0.56 }
```

**Validation Rules**
- Allowed only with `present` and `absent`. With any other status the command is rejected.
- A finite number from 0 to 1. Any other value is rejected, and the snapshot does not change.
- Optional. A shell that omits it works as before, and `camera.face_confidence` is `null`.
- It does not take part in any decision. The core uses only `status`.

### `tv_inference_detect_bgra_scored` and `tv_inference_detect_gray8_scored`

```c
int32_t tv_inference_detect_bgra_scored(TvInferenceHandle *handle, const uint8_t *bytes, size_t len,
                                        uint32_t width, uint32_t height, size_t stride,
                                        float min_confidence, TvInferenceResult *out_result);
int32_t tv_inference_detect_gray8_scored(TvInferenceHandle *handle, const uint8_t *bytes, size_t len,
                                         uint32_t width, uint32_t height, size_t stride,
                                         float min_confidence, TvInferenceResult *out_result);
```

- Same frame rules, light and usability checks, statuses and errors as the functions without `_scored`.
- `min_confidence` must be finite and from 0.05 to 1. Any other value returns `-1`, and the model does not run.
- `confidence` is the highest face score in the frame, whether or not it reaches the minimum. Scores under 0.05 are reported as 0. It is 0 for statuses 2 and 4 and for errors.
- `status` is present when `confidence >= min_confidence`, and absent otherwise.
- With `min_confidence = 0.5`, the status equals that of the existing function for the same frame.
- The existing functions do not change.

## Integration Contracts

### Shell to detector

- `min_confidence = face_confidence_percent / 100`, as a 32-bit float, read from the latest snapshot for each frame.
- Before the first snapshot the shell uses 0.5.
- The device self-test, the smoke test and the infrared probe keep the existing functions.

### Reading shown in Settings

- Text value: the whole percentage, rounded down (`floor(confidence * 100 + 0.001)`).
- `null` shows the "no reading yet" text.

## State Transitions

[Slider at X] --[user picks Y]--> [stored, published, used from the next frame]

[Any value] --[Use default]--> [50]

[Reading shown] --[camera suspended, disabled, in low light or failed]--> [no reading yet]

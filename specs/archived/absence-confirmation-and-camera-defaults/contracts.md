# Contracts: Stronger absence confirmation and new camera defaults

The C ABI stays at version 1 and the settings schema at 1. No snapshot field is added or removed.

## Data Models

### Setting `always_on_camera`

Boolean. Default and missing value: `false` (was `true`). A saved value is always kept.

### Setting `infrared_presence`

Unchanged: Boolean, default and missing value `true`.

### Core state `misses_since_face`

Runtime only. Never saved and not in the snapshot.

| Value | Meaning |
|---|---|
| `None` | No presence to lose |
| `Some(0)` | The last valid result was a face |
| `Some(1..=3)` | Confirmation running, with that many no-face checks so far |

Constants: `ABSENCE_CONFIRM_CHECKS = 3`, `ABSENCE_CONFIRM_INTERVAL_MS = 1000`.

## State Transitions

```
None      --present--> Some(0)
None      --absent-->  None, absence confirmed (immediate)
Some(n)   --present--> Some(0)
Some(n<3) --absent-->  Some(n+1)
Some(3)   --absent-->  None, absence confirmed
any       --insufficient_light | unavailable | camera changed | camera disabled or suspended--> None
any       --new camera generation alone | infrared_status | usable_light--> unchanged
```

"Absence confirmed" sets `presence` to `"absent"`, revokes keep awake, dims every protected awake screen when brightness protection is active, and passes the sample to the lock stage. Later no-face checks while absent take the same path, as today.

An observation ignored as stale changes nothing.

## Snapshot during the confirmation

With `misses_since_face` between 1 and 3, in `face` mode:

| Field | Value |
|---|---|
| `camera.capture_mode` | `"continuous_return"` |
| `camera.next_sample_in_ms` | `1000` |
| `camera.presence` | `"present"` (null after a new generation, until the next accepted face or confirmed absence) |
| `camera.presence_sensor` | sensor of the last face |
| `camera.face_confidence` | score of the last check |
| `keep_awake.requested` | unchanged by the no-face check |
| `lock.stage` | unchanged by the no-face check |

`capture_mode` is `"continuous_monitoring"` only when `always_on_camera` is true and neither a confirmation nor an absence dim is active. "Keep awake" no longer changes `capture_mode`.

## Integration Contracts

### Lifecycle event `hold_session`

```json
{"type":"hold_session","now":1234.5}
```

- `now`: seconds on the shell's steady clock, with the same validation as the other timed events.
- `value` in the reply: `null`. The `state` object is unchanged; it gets no new key.
- Sent after an `absent` face result was submitted, when the session would otherwise close. It is not sent for a dropped report, for light checks or for any other result.
- Outside an eligible mode it does nothing.

While held:

| Event | Result |
|---|---|
| `frame` before `now + 5 s` | `"discard_warmup"` |
| `frame` at or after `now + 5 s` | `"assessment_expired"`; the hold ends |
| `reconcile` | The hold ends. Stop is `false` when the new state retains the session, `true` otherwise, even if nothing else changed |
| `cancel_deadlines`, `begin_acquisition` | The hold ends |

### Lifecycle event `reconcile`: retention rule

An open session is retained when the new mode is eligible, the camera and sensor are the same, and one of these is true:

- the new `capture_mode` is `continuous_return` (the previous capture mode no longer matters);
- `always_on` was and is true and the new `capture_mode` is continuous;
- nothing changed and no hold is active.

### Diagnostic lines

```
absence_check_started
absence_check_cancelled misses=2
```

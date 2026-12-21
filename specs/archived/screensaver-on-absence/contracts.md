# Contracts: Screensaver as an alternative absence action

All contracts are additive JSON on the existing `tv_submit` / `tv_snapshot` C ABI. `ABI_VERSION` stays `1`, and `include/telaviva_core.h` is unchanged.

## Data Models

### Settings (absence fields)

**Purpose**: persisted user choice for the absence response, in `settings.json` (`schema_version` stays `1`).

| Key | Type | Default | Validation (`update_settings`) | Load from file |
|---|---|---|---|---|
| `lock_on_absence` | bool | `false` | must be boolean | unchanged |
| `absence_action` | string | `"lock"` | one of `"lock"`, `"screensaver"`; otherwise `Err("unsupported absence action")`, and nothing is stored | missing → `"lock"`; an unknown value → `"lock"` (load must not fail on it) |
| `lock_delay_s` | number (whole seconds in the UI) | `5` | finite and `1 ≤ v ≤ 300`; otherwise `Err("lock delay out of range")` | non-finite → `5`; out of range → clamped to `[1, 300]` |

Example (`update_settings`):

```json
{"type":"update_settings","settings":{"lock_on_absence":true,"absence_action":"screensaver","lock_delay_s":120}}
```

Compatibility:
- A 0.1.7 file (no `absence_action`) loads as `"lock"`.
- Older builds reject the new key and reset `settings.json`; this is the documented downgrade hazard.

### Snapshot `lock` block

```json
"lock": {"enabled": true, "stage": "requested", "requested": true, "token": 3, "action": "screensaver"}
```

| Field | Meaning |
|---|---|
| `enabled` | `settings.lock_on_absence` (unchanged) |
| `stage` | `idle` \| `armed` \| `requested` \| `locked` \| `failed`. `locked` now means "the absence action is in effect" (session locked, or the app-requested screensaver running). |
| `requested` | true only in `requested` (unchanged) |
| `token` | present for `requested`, `locked` and `failed` (unchanged) |
| `action` | **new**. While a token exists: the action fixed at request time. Otherwise: `settings.absence_action`. Always `"lock"` or `"screensaver"`. |

The shells MUST pick the executor from `action` of the snapshot that carries the token, never from their own settings draft.

### Camera status while held

`camera.display_status` = `"suspended"` while `holds_camera` is true. This is unchanged; it now also applies to `Locked{screensaver}`.

## API Contracts

### `lock_result` (shell → core)

The shape is unchanged: `{"type":"lock_result","token":N,"ok":bool,"error"?:string}`, and the allow-list stays `type`, `token`, `ok`, `error`.

| Case | Shell sends |
|---|---|
| Lock confirmed | `ok:true` (unchanged) |
| Screensaver confirmed running | first `{"type":"screensaver","state":"active"}`, then `ok:true` |
| Start call failed / bundle or executable missing | `ok:false,"error":"unavailable"` |
| Not running/locked within 3 s | `ok:false,"error":"not_confirmed"` |
| Superseded by a newer token | `ok:false,"error":"not_confirmed"` (unchanged) |

Validation and core response:
- A malformed command → `Err`, and nothing changes.
- A token mismatch or the wrong stage → `Ok`, ignored.

### `screensaver` input (shell → core)

The shape is unchanged: `{"type":"screensaver","state":"unknown|inactive|active|unavailable"}`.
- The core now also runs `sync_lock()` after storing it.
- Each shell must send `inactive` when the screensaver it started ends.
  - Windows: the monitor polls the composite probe and also wakes on the owned process exit.
  - macOS: the `didstop` notification, the 1 s backstop poll while held, and the unlock path.

## Integration Contracts

### macOS `ScreensaverStarting`

```swift
enum ScreensaverOutcome: Equatable { case running, unavailable, notConfirmed }
protocol ScreensaverStarting {
    /// Starts the OS screensaver; completes exactly once, on the main queue.
    func startNow(completion: @escaping (ScreensaverOutcome) -> Void)
}
```

The implementation's injectables are:
- the bundle URL, an existence check, and a launcher closure (wrapping `NSWorkspace.openApplication`);
- `isRunning: () -> Bool?`, `confirmWithin` (3 s), `pollInterval` (0.1 s), and `now`;
- a `didstart` signal hook.

### Windows `IScreensaverStarter` and probe

```cpp
struct ScreensaverConfig { bool active; std::wstring path; };      // read-only from HKCU\Control Panel\Desktop
struct IScreensaverConfigReader { virtual ScreensaverConfig read() = 0; };
enum class SaverStart { Requested, Unavailable };
struct IScreensaverStarter { virtual SaverStart start() = 0; };    // posts SC_SCREENSAVE or launches scrnsave.scr /s
// ScreensaverStarter(IScreensaverConfigReader&, IScreensaverOs&) : IScreensaverStarter
// IScreensaverOs: thin seam over postScreensaveCommand, fileExists, systemDirectory, launchBlank and ownedProcessAlive
// Win32ScreensaverOs(hwnd, onOwnedProcessExit): the real seam; a nullptr hwnd falls back to GetDesktopWindow(); owns the blank-saver process handle and the thread-pool wait on its exit
// CompositeScreensaverProbe(IScreensaverProbe& spi, IScreensaverOs&) : IScreensaverProbe
//   isRunning() = SPI_GETSCREENSAVERRUNNING || owned scrnsave.scr process alive; nullopt only if SPI fails and no owned process
```

`LockCoordinator` gains:
- the constructor `LockCoordinator(ISessionLocker&, IScreensaverStarter&, IScreensaverProbe&, IScheduler&, LockResultSink, std::function<void()> onSaverConfirmed, confirmWindow=3000ms, pollInterval=250ms)`;
- a `std::function<void()> onSaverConfirmed`, which publishes `active` to the core before the result is delivered;
- a 250 ms confirmation poll inside the existing 3000 ms window.

### Diagnostics (core)

Format: `event [monitor=…] fields`.

| Event | Fields | When |
|---|---|---|
| `lock_armed` | `action=lock\|screensaver` | Idle → Armed |
| `lock_requested` | `action=…` | Armed → Requested |
| `lock_ok` | `action=…` | accepted `ok:true` |
| `lock_failed` | `action=…` first, then the optional `error=<code>` | accepted `ok:false` |
| `lock_released` | `action=…` | **new**: Locked → Idle |

## State Transitions

`LockFacts = {enabled, dimmed, session_active, camera_face, saver_active, dim_settled, action}`. Let `cond = enabled && dimmed && session_active && camera_face`, as today. `dim_settled` is false while a presence-dimmed monitor has a queued `set_brightness` or a brightness `status` of `pending` or `verifying_ownership`; `read_required`, errors and the built-in display count as settled.

- **Idle**
  - → **Armed{since}** on an absent sample with `cond`. Logs `lock_armed`.
- **Armed**
  - → **Idle** when `cond` fails (unchanged).
  - → **Requested{token, action}** on an absent sample when the delay has elapsed AND (`action == lock` OR `dim_settled` OR the dim grace has passed). Logs `lock_requested`.
  - The delay has elapsed but the dim is not settled → stays **Armed** and is re-checked on the next absent sample, until the grace has passed. The grace is `DIM_SETTLE_GRACE_MS` (10 s) beyond the lock delay.
  - The screensaver action is not requested while a screensaver is already active (started by the user or the OS): the stage stays **Armed**.
- **Requested{token, action}**
  - → **Locked{token, action}** on `lock_result ok:true` with that token. Logs `lock_ok`.
  - → **Failed{token, action}** on `ok:false` with that token. Logs `lock_failed`.
  - → **Idle** through the existing `pending_seen` and `!dimmed` rules (unchanged).
- **Locked{token, lock}**: unchanged. It holds the camera while `!session_active`. Exits as today, logging `lock_released`.
- **Locked{token, screensaver}**
  - Holds the camera while `saver_active || !session_active`.
  - → **Idle** when `!saver_active && session_active`, or `!dimmed`, or `!enabled`, or presence protection is inactive. Logs `lock_released`. Then `sync_lock` bumps the camera generation and resumes the camera.
- **Failed{token, action}**: unchanged; no retry in this episode.

Invariants:
- The hold itself never clears `presence_dimmed`. Protection off, battery suspension, all displays asleep, insufficient light and an unavailable camera still clear it and end the hold. A keep-awake session going inactive does not clear it while a screensaver hold is active.
- A screensaver started by the user or the OS never enters **Locked**, so it never holds the camera.
- Changing `absence_action` while a token exists does not change that token's action.

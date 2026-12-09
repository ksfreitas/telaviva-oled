# Bug: macOS monitor id changes after lock, wake or screen reconfiguration, so the calibration is lost

## Scope

macOS only. The Windows monitor id is already EDID-based and has no connector path ([ADR 0018](../adr/0018-windows-monitor-identity-from-edid.md)), so Windows is not affected and has nothing to port. This is a macOS-only root cause, so AGENTS.md's "both platforms in the same change" rule has no Windows counterpart here.

## Bug Description

On 2026-12-07 the owner lost the ambient calibration of the external monitor and had to calibrate it again.

The unified log (subsystem `com.telaviva.oled`, process 31242, then 36720 after the restart at 20:30) shows what happened:

```
12:46:50  session locked, screen_parameters_changed (x2)
12:46:54  discovery_added monitor=id-e72ecf1b brightness=read_failed   (transient id, service=missing)
12:46:56  discovery_removed id-a19c71b8, id-e72ecf1b
12:47:22  discovery_added monitor=id-410dada3 brightness=50/100        (a third id for the same screen)
          ... id-410dada3 stays until 20:23 with no follow_target line: no curve is stored for it
20:23:00  discovery_added monitor=id-3a83daca (transient), then id-42c9162a   (dispext1, another new id)
20:30:10  app_start version=0.1.5, owner recalibrates; settings.json written 20:35 with a curve under id-42c9162a
```

The same transient-id pattern repeats around every lock or wake that day (13:42, 15:49, 16:23, 18:39, 19:08). Until 12:46 the id was `id-a19c71b8` and its curve was applied (49 `follow_target` lines).

Expected: the same physical monitor keeps the same id across lock, wake, sleep and reconnect on the same machine, so its curve, protection switch, per-display threshold, screensaver target and monitored-display choice keep applying. Actual: the id changes, every setting keyed by the old id is orphaned, and the monitor starts from defaults.

## Problem Statement

`MacDDCController.discoverDisplays` builds the monitor id from `vendor-product-serial-edidUUID-displayUUID-location` (`native/macos/TelaViva/MacDDCController.swift:227`). Two of those parts are not stable on one machine, and everything per monitor is stored under the whole id and never matched to another id ([ADR 0008](../adr/0008-core-owned-ambient-follow-and-per-monitor-protection.md)).

## Solution Statement

Build the id from the parts that identify the monitor and nothing that describes how or when it is connected: `vendor-product-serial-displayUUID`. Drop the IORegistry `location` and the `EDID UUID` registry property from the id. `location` still goes to `connection_path` (as ADR 0018 does for Windows), and it is still used to find the IOAV service. The `EDID UUID` property is no longer read for the id.

Move the id construction into one small pure function so a unit test can pin it, and use that function at both places that build it today (`MacDDCController.swift:95` and `:227`).

Existing settings keyed by the old format are not migrated: the owner confirmed on 2026-12-07 that the lost calibration does not need to be restored and has already recalibrated. The ids change once, so the curve calibrated today (under `id-42c9162a`) is orphaned once by this fix. See Notes.

## Steps to Reproduce

1. Calibrate an external monitor on a Mac (curve saved in `~/Library/Application Support/TelaVivaOLED/settings.json` under the monitor id).
2. Lock the session, let the display sleep, or change the screen configuration (dock, cable, wake), until the log shows `screen_parameters_changed`.
3. Collect the log: `/usr/bin/log show --last 1d --predicate 'subsystem == "com.telaviva.oled"' --info --style compact` (use `/usr/bin/log`, `log` is a zsh builtin) and look for `discovery_added monitor=id-...` with an id that differs from the one before.
4. The new id has no entry in `settings.json`, so ambient follow stops (no `follow_target` for it) and the curve, protection switch and thresholds are the defaults.

To compute which id a settings key maps to, hash it with the shared FNV-1a (`DiagnosticLog.shortId`).

## Root Cause Analysis

Evidence from the owner's `settings.json` and log, checked on 2026-12-07:

- The id contains the IORegistry `location`, with a `dispextN@...` connector segment. Two keys in `settings.json` are identical except for `dispext0@B0000000` versus `dispext1@90000000` (same vendor, product, serial, EDID UUID and display UUID `CD10D3FF-...`). So the connector index changes for the same monitor, and the display UUID does not depend on it. [ARCHITECTURE.md](../ARCHITECTURE.md) and [ADR 0035](../adr/0035-laptop-display-protection-and-auto-brightness.md) listed "whether the location also changes after sleep" as unverified. This log answers it: it does change.
- The id contains `edidUUID ?? "unknown"`, read from the IORegistry entry at `location`. When the registry entry is not ready during a screen reconfiguration, `adapterFound` is false and the id gets `unknown`. Hashing `4268-53685-808858963-unknown-CD10D3FF-B34D-46CF-9B7A-D71F849B89D6-<dispext0 location>` gives exactly the transient `id-e72ecf1b` from the 12:46:54 log line, so this is confirmed, not guessed. Each transient id causes a `monitor_discovered`/`monitor_disconnected` pair, resets the monitor's generation, drops its queued actions and, if the read fails, marks brightness unsupported (the symptom of [ADR 0044](../adr/0044-retry-failed-initial-brightness-read.md)).
- The id that stayed from 12:47 to 20:23 (`id-410dada3`) could not be reproduced from the known parts (tested other connector indexes and addresses, the other display UUID and the `unknown` EDID). It differs from the calibrated id in a part this analysis could not see; the hardware verification step below records the full tuple so it can be settled. The fix removes the two parts proven to vary, and the verification step checks that the remaining parts hold.
- `settings.json` keeps every curve forever and applies it only to an identical id (ADR 0008, `ARCHITECTURE.md`), so any id change loses the calibration with no error.

Not a cause: settings loading or saving. The file was valid, the schema is unchanged, and the older curves were still present.

## Relevant Files

- `native/macos/TelaViva/MacDDCController.swift`: builds the id in two places (`:95` for the probe/diagnostic output and `:227` as the dictionary key that becomes `id` in `monitor_discovered`). Also reads `EDID UUID` and keeps `location` for `connection_path` and for the IOAV lookup.
- `native/macos/TelaViva/DiagnosticLog.swift`: `shortId`, used to correlate log lines and to map settings keys to log ids.
- `crates/telaviva-core/src/core.rs` (`discover`, `~:353`) and `crates/telaviva-core/src/settings.rs`: treat the id as an opaque string. No change; confirm no code parses it (ADR 0018 forbids it).
- `adr/0018-windows-monitor-identity-from-edid.md`, `adr/0035-laptop-display-protection-and-auto-brightness.md`, `ARCHITECTURE.md` (sections around lines 172 and 411–415): state the old macOS rule and the "not verified" note; need the update.
- `docs/user-guide.md` (~line 184, "Calibration is saved per monitor ID"): check the wording stays true.
- `tools/tests/` and `.github/workflows/macos.yml`: where a new Swift test script and its CI step go.
- `native/macos/TelaViva.xcodeproj`: the new source file must be added to the app target.

### New Files

- `native/macos/TelaViva/MonitorIdentity.swift`: the pure id function.
- `native/macos/Tests/MonitorIdentityTests.swift` and `tools/tests/test-monitor-identity.sh`: unit test and its runner, same pattern as `test-diagnostic-log.sh`.
- `adr/0045-macos-monitor-id-without-connector-path.md`: the decision record (next free number; 0044 is the latest).

## Step by Step Tasks

### 1. Add the pure id function

In `native/macos/TelaViva/MonitorIdentity.swift` add `enum MonitorIdentity { static func id(vendor: UInt32, product: UInt32, serial: UInt32, displayUUID: String) -> String }` returning `"\(vendor)-\(product)-\(serial)-\(displayUUID)"`. Comments in English. Add the file to the app target in `TelaViva.xcodeproj`.

### 2. Use it where the id is built

In `MacDDCController.swift` replace the two interpolated strings (`:95` and `:227`) with `MonitorIdentity.id(...)`. Keep `location` in `DisplayTransport`, in `connection_path` and in the IOAV search. Stop reading `EDID UUID` for the id: keep the `edidUUID` field only if something else still uses it (the diagnostic rows); otherwise remove it from `DisplayTransport` and its constructor calls (`:238`, `:277`). Do not touch discovery, recovery or DDC code.

Collisions (two displays with the same id) keep today's behavior: `collisions` drops them. Do not change that here.

### 3. Regression test

`MonitorIdentityTests.swift` (assertions through the same `expect`/`fatalError` pattern as `DiagnosticLogTests.swift`), with the values from the owner's log:

- The same vendor, product, serial and display UUID give the same id, whatever location and EDID UUID the caller has (the function takes neither, so test through a small helper that mimics the two old inputs, or assert the exact string).
- The exact string for `4268, 53685, 808858963, "CD10D3FF-B34D-46CF-9B7A-D71F849B89D6"` is `4268-53685-808858963-CD10D3FF-B34D-46CF-9B7A-D71F849B89D6`.
- A different display UUID, product or serial gives a different id.
- The result never contains `dispext`, `IOService`, `IOMobileFramebufferShim` or `unknown`.

Create `tools/tests/test-monitor-identity.sh` compiling `MonitorIdentity.swift` and the test (copy `test-diagnostic-log.sh`), and add its step to `.github/workflows/macos.yml` next to the diagnostic-log step.

### 4. Record the decision and update the docs

- Write ADR 0045: context (the log evidence above), decision (the id parts and why `location` and `EDID UUID` leave), alternatives (keep `location` and match on a fuzzy prefix: rejected, ADR 0018 forbids parsing ids; migrate old keys: rejected for now, see Notes), consequences (orphans existing macOS ids once; a monitor now keeps its settings across ports and docks; two identical monitors with the same display UUID are still dropped as a collision).
- `ARCHITECTURE.md` and ADR 0035: replace the "id is per port / whether it changes after sleep is not verified" sentences with the new rule, and drop "monitor ID stability across ports and docks" from the unverified list only after the hardware check below passes (otherwise reword it as implemented, hardware check pending).
- `docs/user-guide.md`: keep the calibration paragraph true (a calibration now follows the monitor across ports).
- `CHANGELOG.md`, `Unreleased` section: "macOS: a monitor keeps its calibration and settings after lock, wake and reconnect; calibrations saved before this change are not carried over and need one new calibration." No Windows line.
- `AGENTS.md` unchanged (the release-version rule is not touched).

### 5. Hardware verification (owner, on the Mac)

After installing the build, repeat the sequence that failed: calibrate, lock, wake, replug. For each `discovery_added` in the log the id must be the same `id-xxxxxxxx` and there must be no `read_failed` transient. If the id still changes, run the probe/diagnostic output (`probeReport`, the `displays` rows in `MacDDCController.swift`) and record `vendor`, `product`, `serial`, `uuid`, `location` for each id seen, so the remaining varying part (the unexplained `id-410dada3`) can be identified before releasing. Record the result in a validation note under `specs/` and update the ARCHITECTURE "unverified" list accordingly.

Marked passed by the owner on 2026-12-09; not run by the assistant.

### 6. Run the validation commands

Run every command below and fix any regression.

## Validation Commands

```sh
# Before the fix: reproduce the mapping (should print id-a19c71b8 / id-42c9162a style ids that differ only by location)
python3 -I - <<'EOF'
import json, os
s = json.load(open(os.path.expanduser("~/Library/Application Support/TelaVivaOLED/settings.json")))
def h(x):
    v = 2166136261
    for b in x.encode(): v = ((v ^ b) * 16777619) & 0xffffffff
    return "id-%08x" % v
for k in s["ambient_curves"]: print(h(k), k.split("-IOService")[0])
EOF

# After the fix
tools/tests/test-monitor-identity.sh
tools/tests/test-diagnostic-log.sh
tools/tests/test-core-bridge.sh
tools/tests/test-controls-bridge.sh
tools/tests/test-brightness-recovery.sh
tools/tests/test-ambient-calibration.sh
cargo test -p telaviva-core
cargo clippy --workspace --all-targets -- -D warnings
cargo fmt --all -- --check
scripts/build-macos.sh
```

Then run the hardware step (task 5) and confirm in `/usr/bin/log show --last 1h --predicate 'subsystem == "com.telaviva.oled"' --info --style compact` that no `discovery_added` with a new id or `read_failed` appears across a lock and wake.

## Notes

- **One more orphaning.** Changing the id format orphans every macOS curve once, including the one the owner calibrated today under `id-42c9162a`. The owner chose not to restore anything; if they prefer to avoid one more calibration, a follow-up could let the shell send the old id in `monitor_discovered` so the core migrates the entries it has under that old id. That changes the C ABI contract, so it was left out of this surgical fix.
- **Unproven part.** The `location` and `unknown` EDID causes are proven by the log. Whether the remaining parts (`product`, `serial`, display UUID) are stable across every ID change in the log is checked only by the hardware step. Note the two products in the owner's settings (`53684` and `53685`, EDID UUIDs ending `B4D1` and `B5D1`): if they are the same monitor, `product` is also unstable and must leave the id too; if they are two different models, it must stay. Decide this from the probe output in task 5, not by guessing.
- A monitor's id is also logged only as a hash (`id-xxxxxxxx`), so the plan and the ADR must not contain raw ids or serials from the owner's files beyond what is already in this document; remove the raw serial and UUID examples from the ADR text and use placeholders there.
- No new dependency.

## Implementation status (2026-12-07)

- Tasks 1-4 done: `MonitorIdentity.swift`, both id sites in `MacDDCController.swift`, the Xcode project entry, `MonitorIdentityTests.swift`, `tools/tests/test-monitor-identity.sh` with its CI step, ADR 0045, and the ARCHITECTURE, ADR 0035, user guide and CHANGELOG updates.
- Deviation from task 2: the `edidUUID` field of `DisplayTransport` stays, because `transport?.edidUUID` still feeds `audioDeviceUID` (hardware-key audio routing). Only the id no longer uses it.
- Deviation from task 3: the unit test uses synthetic values instead of the owner's real vendor, product and serial.
- Checked: `test-monitor-identity.sh`, `test-diagnostic-log.sh`, `test-brightness-recovery.sh` and `test-ambient-calibration.sh` pass.
- Not run on this machine: `cargo` is not installed here, so `test-core-bridge.sh`, `test-controls-bridge.sh`, `cargo test`, `clippy` and `scripts/build-macos.sh` could not run (no Rust file changed), and a full `swiftc -typecheck` of the app fails on the SwiftUI macro plugin. The Xcode build and the hardware step (task 5) are pending.

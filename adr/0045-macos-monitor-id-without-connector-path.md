# ADR-0045: macOS monitor identity without the connector location or the EDID UUID

**Status:** Accepted
**Date:** 2026-12-07
**Feature:** macos-monitor-id-without-connector-path
**Spec:** [Archived spec](../specs/archived/macos-monitor-id-changes-after-wake-and-loses-calibration/spec.md)

## Context

On 2026-12-07 the calibration of an external monitor was lost after lock and wake, because the monitor id changed. The unified log showed a new id around every lock, wake and screen reconfiguration that day. Two parts of the id caused it, and the log and the saved settings confirm both:

- The id contained the IORegistry `location` of the display, which has a `dispextN@...` connector segment. The connector index changes for the same monitor: two keys in the saved settings differ only in that segment, while the display UUID is the same.
- The id contained the `EDID UUID` property, read from the registry entry at that location. While the entry is not ready during a screen reconfiguration, the property reads as `unknown`. That gives a transient id, such as `id-e72ecf1b`, which is discovered and removed again with each lock or wake. A failed brightness read in that window also marks brightness as unsupported, the failure that [ADR 0044](0044-retry-failed-initial-brightness-read.md) retries.

[ADR 0008](0008-core-owned-ambient-follow-and-per-monitor-protection.md) keys all per-monitor data by the full monitor id and never matches one id to another. So each id change orphaned the settings stored under the previous id, and the monitor started with defaults and no curve.

## Decision

- The macOS monitor id is `<vendor>-<product>-<serial>-<displayUUID>`: the decimal vendor, product and serial numbers, then the display UUID. One pure function, `MonitorIdentity.id(...)` in `native/macos/TelaViva/MonitorIdentity.swift`, builds it at every place that needs the id.
- The IORegistry `location` stays in `connection_path` and is still used to find the IOAV service. It never enters the id.
- The `EDID UUID` property is no longer part of the id. It still feeds the audio device match used by keyboard routing.
- Code must not parse the id. Code that needs the connector location reads `connection_path`, as [ADR 0018](0018-windows-monitor-identity-from-edid.md) requires on Windows.
- Two displays that produce the same id are still dropped as a collision, as before.

## Alternatives Considered

- **Keep `location` and match on a prefix.** Rejected. It parses the id, which [ADR 0018](0018-windows-monitor-identity-from-edid.md) forbids, and guessing between similar ids can write to the wrong panel.
- **Migrate old keys through a legacy id sent by the shell.** Rejected for now. The shell would send the old id in `monitor_discovered`, so the core could move its entries across. That changes the C ABI contract. It can be a follow-up if the owner wants to avoid one more calibration.

## Consequences

- Settings keyed by the old macOS id format are orphaned once and are not migrated. Each monitor needs one new calibration, and its per-monitor settings (protection switch, thresholds, protection brightness, monitored-display choice, screensaver target) start from defaults. The owner confirmed on 2026-12-07 that the lost calibration does not need to be restored.
- A monitor keeps its id across ports, docks, lock, sleep and wake on the same Mac, so its curve, its per-monitor settings and the reconnect restore of a protection dim apply again.
- Two displays that produce the same id are still dropped as a collision.
- `product` stability is not yet confirmed. The owner's settings show two product numbers, 53684 and 53685, and it is not known whether they are one monitor or two. If they are one monitor, `product` also varies and must leave the id too. The probe output of the hardware check decides this. The owner marked the hardware check passed on 2026-12-09 without recording the probe output, so this question stays unanswered in the record.
- Hardware check: marked passed by the owner on 2026-12-09 (calibrate, lock, wake and replug); the assistant did not run it, and no probe output was recorded.

## Non-Obvious Constraints

- The `EDID UUID` property can read `unknown` while the registry entry is not ready. It must stay out of the id.
- Changing the id format again orphans every saved macOS setting once. A future change needs its own decision record and its own decision on migration.

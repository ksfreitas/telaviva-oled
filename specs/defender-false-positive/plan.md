# Tasks: Stop the Defender false positive on the Windows app

**Branch**: mqtt-sensor-sources **Date**: 2026-12-31 **Status**: In Progress ⏰

## Finding

Microsoft Defender quarantined the locally built 0.2.0 `TelaViva.exe` as `Trojan:Win32/Bearfoos.A!ml` (security intelligence 1.469.46.0, engine 1.1.26110.12) about seven minutes after it started. It removed the executable, the Start menu shortcut and the launch-at-login value.

It is very likely a false positive:

- The published 0.1.9 zip, the two app DLLs and `tests.exe` scan clean; only the 0.2.0 `TelaViva.exe` is flagged.
- The binary was built on this computer from the committed source plus the version bump. The build steps only copy our own DLL.
- The imports added since 0.1.9 belong to the MQTT feature: Credential Manager, thread pool, clock and `tv_mqtt_*`. None creates processes or injects code.
- The embedded URLs are the same in both versions (XML namespaces and GitHub).
- The `!ml` suffix is commonly read as a machine-learning verdict (Microsoft does not document it), and the executable is unsigned and carried no version information.

This is not proof. Only Microsoft's analysis can confirm it.

## Rules

- No obfuscation, packers or changes made only to hide behavior.
- No Defender exclusions, no disabling protection, no restore from quarantine by a script or by the installer.
- A build that Defender flags is not installed and not released.

## Phase 1: Identity and check before installing ⏳

- [x] T001 Add a VERSIONINFO resource (publisher, product, version) in native/windows/TelaViva/TelaViva.rc, covered by the version consistency test.
- [ ] T002 Rebuild and scan the executable and the zip without remediation:
  `MpCmdRun.exe -Scan -ScanType 3 -File <path> -DisableRemediation` (exit 0 is clean, 2 is detected). Install only when both are clean; otherwise install the published 0.1.9.
- [ ] T003 Add the same scan as a release check in scripts/build-windows.ps1: report the result and fail on a detection, skip with a notice where Defender is not available.

## Phase 2: Microsoft review (owner) ⏳

- [ ] T004 Submit the flagged file at https://www.microsoft.com/en-us/wdsi/filesubmission as "Software developer" (50 MB limit; give product, detection name and definition version). Turnaround is a few days. Expect to resubmit if a later build is flagged.

## Phase 3: Code signing (owner decides) ⏳

Microsoft calls signing with a reputable certificate one of the most effective ways to reduce false detections. It is not a guarantee, and SmartScreen reputation is a separate system that builds over time.

| Option | Cost | Notes |
|---|---|---|
| SignPath Foundation (recommended first try) | free | open-source license (this project is MIT), published releases, MFA, approval per release; certificate is the Foundation's, not the author's |
| Certum Open Source Code Signing | about €69 first year with card and reader | individual developer, certificate in the author's name; shipping to Brazil not verified |
| SSL.com IV or OV | about US$129 a year plus a hardware key or cloud signing | |
| Azure Artifact Signing | about US$120 a year | not available to individuals or companies in Brazil |
| EV certificate | US$149 to 349 a year | not worth it: it no longer skips SmartScreen warnings |

Public certificates now last at most 460 days and need the key in hardware or a cloud HSM.

- [ ] T005 Choose an option and apply.
- [ ] T006 Sign `TelaViva.exe`, the DLLs and the PowerShell scripts in the release build, with a timestamp.
- [ ] T007 Update the README and packaging/windows/README.md about signing, and adr/0026 (it says the executable has no VERSIONINFO).

## Progress Tracking

⏳ Not Started · ⏰ In Progress · ✅ Completed

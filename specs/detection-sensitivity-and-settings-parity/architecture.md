# Architecture: Detection confidence setting and Settings parity between macOS and Windows

**Feature**: Detection confidence setting and Settings parity **Date**: 2026-12-23 **Branch**: `feat/detection-sensitivity-and-settings-parity` **Specs**: [spec.md](spec.md) · [contracts.md](contracts.md)

## Summary

The minimum face confidence becomes a core setting. Each shell passes it to the detector on every frame through two new, additive inference functions, which also return the best score even when it is under the minimum. The score travels with the presence observation, and the core puts it in the snapshot for Settings to show.

The second part gives both shells the same six Settings pages, window size, controls, popup content and icon menu. A test that runs in both CI workflows compares the pages and the texts, so a new difference fails the build unless it is listed as allowed.

## Technical Context

**Language/Stack**: Rust (core and inference), SwiftUI/AppKit, C++/WinRT with WinUI 3. **Key Dependencies**: no new ones. **Storage**: `settings.json`, schema 1, one new optional key. **Testing**: `cargo test`, `native/windows/Tests` (`tests.exe`), `tools/tests/*.sh`. **Platform**: macOS on Apple Silicon, Windows 11 x64.

## Technical Decisions

### Decision 1: The core owns the setting, and the detector receives it on each call

**What**: New key `face_confidence_percent` (number, 30 to 90, default 50). New exports `tv_inference_detect_bgra_scored` and `tv_inference_detect_gray8_scored`, equal to today's functions plus a `min_confidence` argument. The existing functions stay as they are, at 0.50.

**Why**: A per-call argument has no state to synchronize between threads and applies from the next frame (FR-004). The device self-test keeps calling the old functions, so the user's value cannot make a device fail validation (FR-010). At 50 %, `50 / 100` is exactly `0.5`, so the default gives the same result as today (SC-002).

**Alternatives Considered**:
- *A setter on the detector handle*: hidden state, which the self-test and the infrared probe would share.
- *The shell or the core compares the score*: the detector status and the final result could disagree, and the comparison would exist in three languages.
- *Lower the fixed value in the library and filter outside*: changes the existing functions.

**Trade-offs**: Two more exports. ADR 0042's archived design rejected a threshold argument because it changes the ABI and both shells. That cost is now accepted, because one fixed value does not suit every room.

### Decision 2: The score is the best one the model gives, before the minimum is applied

**What**: The new functions decode with a floor of 0.05 (the value the benchmark already uses), take the highest score, and set the status by comparing it with `min_confidence`. Overlap suppression stays in the shared path; it never removes the highest score, so the result does not depend on it.

**Why**: Today the decoder drops scores under 0.50, so "absent" always reports 0, and FR-008 needs the real number. A test proves that the status equals that of the existing functions at 0.50 for every repository test image.

**Trade-offs**: A score under 5 % is reported as 0. The page shows it as "0 %".

### Decision 3: The score reaches the UI through the core snapshot

**What**: `presence_observation` gains an optional `confidence` (0 to 1), and the snapshot gains `camera.face_confidence` (number or `null`). The core keeps only the last value, in memory. It does not write it to the settings, the diagnostics ring or the log (FR-008).

**Why**: Both shells already send this command and already read the camera snapshot. The core also knows when a reading stops being valid: the field is `null` whenever `presence` is not `present` or `absent`. Each accepted command already creates a new revision, so this adds no publications.

**Alternatives Considered**: *A direct path from the camera class to the page.* It would need a new cross-thread channel in each shell and its own staleness rules.

### Decision 4: Slider and reading in the Camera section of Advanced

**What**, below "Keep camera on", in this order:

| Row | en-US | pt-BR |
|---|---|---|
| Slider, 30 to 90, step 5, value in % | Minimum face confidence | Confiança mínima do rosto |
| Help | How sure the detector must be before it counts a face. Raise it if the app sees someone when nobody is there. Lower it if the app misses you. Low values can take objects for a face and keep the screen lit. | O quanto o detector precisa ter certeza para contar um rosto. Aumente se o app vê alguém quando não há ninguém. Diminua se o app não reconhece você. Valores baixos podem tomar objetos por um rosto e manter a tela acesa. |
| Button, enabled when the value is not 50 | Use default (50%) | Usar padrão (50%) |
| Reading | Last check: {0}% | Última verificação: {0}% |
| Reading, when there is none | Last check: no reading yet | Última verificação: ainda sem leitura |
| Reading help | To test the room, step out of the camera's view where you can still read this. If a number stays here, choose a value above it. | Para testar o ambiente, saia da imagem da câmera, mas onde ainda consiga ler este número. Se um valor continuar aparecendo, escolha um acima dele. |

**Why**: "Confidence" is the detector's own term and cannot be confused with the brightness limit (FR-011). The displayed reading is rounded down, so 64.8 % shows as 64 % and never appears to reach a minimum of 65 %.

**Trade-offs**: The reading changes only at each check, every 10 seconds by default. The camera runs only while presence protection or keep awake needs it, so with both off there is no reading.

### Decision 5: One Settings structure, taken from macOS

| Page | Sections, in order |
|---|---|
| General | General (language, start at login) |
| Protection | OLED protection · Presence checks · Keep awake · Absence · Monitors in protection |
| Keyboard | Keyboard controls · On-screen indicator · Permissions (macOS) |
| Automatic brightness | Follow switch · External monitors |
| Advanced | Camera (picker and status, infrared on Windows, keep camera on, confidence, last check) · Inference device |
| About | Identity · tray note (Windows) · Updates · Project · Licenses |

**What changes on Windows**: a new `ProtectionPage` receives five sections of `GeneralPage`. The camera rows and the camera warning bar move to `AdvancedPage`. "Act after confirmed absence" is disabled while presence protection is off, because the core ignores it then. The presence brightness row says which display the value belongs to.

**What changes on macOS**: the "About" section becomes Project, then Licenses. The version line includes the license name. The three sliders of Presence checks become number fields. Camera gains a button that opens the camera privacy settings when permission is missing.

**Why**: The order of the five protection sections is already the same on both, so moving them is mechanical. Setting keys do not change, so nothing is migrated (FR-019).

### Decision 6: Shared page helpers on Windows

**What**: `loc`, `utf8`, `makeSwitch` and `edit()`, today copied in each page, move to `Host/SettingsPageSupport.{h,cpp}`.

**Why**: The split would otherwise create a third and a fourth copy.

### Decision 7: Number fields with decimals on macOS

**What**: `StepperValue` and `StepperRow` gain a decimal form (step and number of decimals), used by the return interval (0.25 to 5 s, step 0.25). It accepts both a comma and a point. The integer form does not change.

### Decision 8: Window size

**What**: Default 1100 x 800 and minimum 760 x 560 on both. On macOS a pure function, `SettingsWindowLayout.openingSize(visible:)`, limits the opening size and the minimum to the usable area of the screen. Windows already limits it and only changes its minimum. The sidebar widths stay: 240 pt on macOS, 320 DIP on Windows.

### Decision 9: Popup and icon menu

- **macOS, right-click (or Control-click) on the icon**: a menu with Settings, About TelaViva OLED and Quit. Left-click still opens the popup.
- **macOS, monitor card**: a line under the name with the Windows rules, in the same order: identical monitors, asleep, controls not supported, not responding. The rule is a pure function in a new file, `MonitorCardStatus.swift`.
- **macOS, camera problem**: a notice in the popup for permission, busy, unavailable and error, with a link to the camera privacy settings for permission.
- **Windows**: the built-in display card comes first.
- **Footer**: same actions in the same order. The look stays native, and only macOS shows shortcuts.

### Decision 10: One text for each shared row, checked by a test

**What**: `crates/telaviva-core/tests/ui_parity.rs` reads `Localization.swift`, both `Resources.resw` files, `SettingsNavigation.swift` and `SettingsWindow.xaml`. It fails when:
- a key present on both sides has different text and is not in the allowed list;
- an allowed entry is no longer different;
- the order of the pages differs.

Keys that name the same row differently (for example `absence.section` and `absence.title`) are compared through a small table in the test.

**Why**: `version_consistency.rs` already checks native files this way, and `cargo test` runs in both workflows and on the Windows PC. Drift is what caused this task (US-005).

Texts to unify, with the version that stays:

| Key | Text that stays |
|---|---|
| `about.copyright`, version line | Windows |
| `about.update.checkNow` | Windows ("Check for updates") |
| `alwaysOnCameraWarning`, `cameraHelp` | Windows |
| `displayHelp` | Windows |
| `protection.monitors.help` | Windows |
| `presenceMinBrightnessHelp` | macOS |
| `keepAwake.status.disabled` | Windows |
| `monitored.*` / `monitoredDisplay*` | Windows title ("Tela monitorada"), macOS help |
| `popup.followsBuiltIn` / `flyout.followsLaptop` | Windows form, with each platform's display name |

Texts that name macOS, Windows, MacBook, Laptop, the inference hardware or the system's own wording are the allowed list.

## Architecture Overview

**Before**: the detector compares with a fixed 0.50 and returns only a status that the shells use. Protection lives on different pages, and nothing compares the two UIs.

**After**: `settings.json` → core → snapshot → shell camera code → detector (`min_confidence`) → status and score → `presence_observation` → core policy, unchanged → snapshot → Advanced page.

### Component Structure

**New Files/Modules:**
- `native/windows/TelaViva/ProtectionPage.xaml`, `.xaml.h`, `.xaml.cpp`: the Protection page.
- `native/windows/TelaViva/Host/SettingsPageSupport.h`, `.cpp`: helpers shared by the pages.
- `native/windows/Platform/FaceConfidence.h`: percent to fraction, and rounding of the reading.
- `native/windows/Tests/face_confidence.cpp`: tests for the header above.
- `native/macos/TelaViva/FaceConfidence.swift`: the same functions, plus range constants.
- `native/macos/TelaViva/MonitorCardStatus.swift`: the reason under a monitor's name.
- `native/macos/TelaViva/StatusItemMenu.swift`: the right-click menu.
- `native/macos/Tests/FaceConfidenceTests.swift`, `MonitorCardStatusTests.swift`, with `tools/tests/test-face-confidence.sh` and `test-monitor-card-status.sh`.
- `crates/telaviva-core/tests/face_confidence.rs`, `crates/telaviva-core/tests/ui_parity.rs`.
- `adr/0055-user-adjustable-face-confidence.md`, `adr/0056-common-settings-structure.md`.

**Modified Files:**
- `crates/telaviva-inference/src/lib.rs`, `include/telaviva_inference.h`, `src/header_contract_tests.rs`: the two functions.
- `crates/telaviva-core/src/settings.rs`, `src/core.rs`: the setting, the observation field and the snapshot field.
- Windows detection: `Platform/FrameAnalyzer.h`, `InferenceHost.{h,cpp}`, `CameraLifecycleDriver.cpp`, `JsonCodec.{h,cpp}`, `SettingsModel.{h,cpp}`, and the fakes in `Tests/`.
- Windows UI: `GeneralPage`, `AdvancedPage`, `SettingsWindow`, `Project.idl`, `TelaViva.vcxproj`, `Host/SettingRow.{h,cpp}` (slider control), `Host/AppController.cpp` (card order), both `Resources.resw`.
- macOS detection: `PresenceCamera.swift`, `CoreBridge.swift`.
- macOS UI: `SettingsView.swift`, `StepperRow.swift`, `StepperValue.swift`, `SettingsWindowLayout.swift`, `MenuBarController.swift`, `MonitorPopup.swift`, `AboutView.swift`, `Localization.swift`.
- macOS build: `packaging/macos/build-app.sh` (`SOURCES`), `TelaViva.xcodeproj/project.pbxproj`, `.github/workflows/macos.yml`.
- Docs: `api.md`, `ARCHITECTURE.md`, `docs/styleguide.md`, `docs/user-guide.md`, `CHANGELOG.md`, and amendments to ADRs 0042 and 0053.

### Component Relationships

The core never sees frames and the detector never sees settings. The shell connects them: it copies `face_confidence_percent` from the snapshot to its camera thread, as it already does with `always_on_camera`. A change does not restart the camera.

### Data Flow

1. The user moves the slider to 70. The page sends `update_settings`; the core validates, stores and publishes.
2. The shell's camera code copies 70 from the new snapshot.
3. The next frame is analyzed with `min_confidence = 0.70`. The object scores 0.56, so the status is absent and the score is 0.56.
4. The shell sends `absent` with `confidence: 0.56`. The core counts the miss as today; the second miss dims the display.
5. The snapshot has `face_confidence: 0.56`, and Advanced shows "Last check: 56%".

## Implementation Approach

### User Story Mapping

**US-001: Raise the minimum confidence** (P1). Files: inference, core, both detection paths, both Advanced pages. Testing: scored functions against the test images; core range and persistence; driver and codec tests on Windows; bridge test on macOS; owner's hardware check.

**US-002: Unchanged default** (P1). Files: inference, `settings.rs`. Testing: same status as the old functions at 0.50 for every test image; a 0.1.8 settings file loads with 50.

**US-003: Show the last reading** (P1). Files: core snapshot, both codecs, both Advanced pages. Testing: reading present for present and absent, `null` otherwise; rounding tests.

**US-004: Same places on both platforms** (P2). Files: Windows pages, macOS pages, window, popup, menu. Testing: `ui_parity.rs`, window layout and card status tests, manual checklist.

**US-005: Allowed differences are recorded** (P2). Files: `ui_parity.rs`, `docs/styleguide.md`, ADR 0056. Testing: the test itself.

## Integration Points

- Inference C ABI: additive. No existing function or constant changes.
- Core C ABI version 1 and settings schema 1: additive.
- Keep awake and the absence action use the core's presence, so they follow the new minimum with no change of their own (FR-005).

## Technical Constraints

- The core rejects unknown keys, so the core must accept `confidence` and `face_confidence_percent` before any shell sends them. Core and shell ship together.
- An older build that reads the new settings file resets it to defaults. This is the documented rule in `api.md`.
- Swift's type checker times out on long modifier chains (commit 1d8887a). New observers go in a separate computed property.
- `strings_keys.cpp` needs `TELAVIVA_TEST_FIXTURES` to check the locale files.
- The macOS UI is compiled only by `packaging/macos/build-app.sh`, on a Mac or in CI.

## Risks & Mitigations

| Risk | Impact | Mitigation |
|---|---|---|
| The false face scores differently at the resolution the app uses | The user picks a value that does not hold | The page shows the reading of the app's own frames |
| Moving `GeneralPage` code breaks change suppression or the timers | Settings written when a page opens | Move whole sections with their members; check in the log and `settings.json` that opening each page writes nothing |
| macOS UI errors appear only in CI | Slow correction cycles | Pure logic in separate files with tests; small commits; the workflow run on the branch |
| A low value keeps the screen lit | Protection does not work | Help text and a button that restores the default |
| 1100 x 800 does not fit a small Mac screen | Window under the Dock | `openingSize(visible:)`, with tests for 1280 x 800 and 1440 x 900 |
| The parity test blocks legitimate differences | Friction | One line in the allowed list, with the reason |

## Open Questions

None.

## Next Steps

1. Review this architecture.
2. Run `/codeadvisor-dev:implement` with [plan.md](plan.md).

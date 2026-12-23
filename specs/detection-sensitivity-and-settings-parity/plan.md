# Tasks: Detection confidence setting and Settings parity between macOS and Windows

**Branch**: `feat/detection-sensitivity-and-settings-parity` **Specs**: [spec.md](spec.md) **Architecture**: [architecture.md](architecture.md) · [contracts.md](contracts.md) **Status**: In Progress ⏰

Tests are mandatory on both platforms (AGENTS.md). Test tasks come before the code they verify and must be seen failing first.

- **Rust and Windows checks** run on the development PC.
- **macOS checks** run in the `macos.yml` workflow or on the owner's Mac. Until then, a macOS task is "written, not verified".
- Steps marked **[owner]** need the owner's hardware or decision.
- Time estimates are for the coding agent. They leave out CI time and the **[owner]** steps.

Groups: **DET** = US-001, US-002, US-003 (detection). **WIN** and **MAC** = US-004 on each platform. **PAR** = US-005 (parity test and records).

## Phase 1: Setup ✅ (~5 min)

- [x] T001 Record the baseline on the PC: `cargo test --workspace --locked`, `scripts/build-windows.ps1 -NoZip`, and the `tests.exe` result. Note failures that exist before any change in the Notes of this phase.
- [x] T002 [P] Save a copy of `%LOCALAPPDATA%\TelaVivaOLED\settings.json` outside the repository, for the update check in T046.

**Notes**: baseline at f40cf5a was clean: all Rust tests passed, and `tests.exe` ran 1084 tests with 0 failures.

## Phase 2: Foundational: detector and core ✅ (~15 min)

⚠️ CRITICAL: blocks everything in DET. The core must accept the new keys before a shell sends them.

- [x] T003 [DET] Add failing tests to `crates/telaviva-inference/src/lib.rs` for the two `_scored` functions: null pointers, bad sizes, and `min_confidence` of NaN, 0, 0.04 and 1.01 return `-1`; a dark frame returns 2 with confidence 0; an unusable gray frame returns 4 with confidence 0.
- [x] T004 [DET] Add failing model tests to `crates/telaviva-inference/tests/ort_yunet_smoke_windows.rs`, and the same to `ort_yunet_smoke.rs` for macOS:
  - at 0.5 the status equals `tv_inference_detect_bgra` for every image in `tests/fixtures/occlusion`;
  - at 0.70 all 10 uncovered faces are present (SC-003);
  - `mask-13.jpg` is present at 0.60 and absent at 0.65, with the same confidence in both calls;
  - a gray8 frame of `cc0-face.ppm` is present at 0.5.
- [x] T005 [DET] In `crates/telaviva-inference/src/lib.rs`, move the shared body of the two detect functions into one private function that takes the decode floor and the minimum. Add the two exports as in `contracts.md`. The existing exports must keep their results.
- [x] T006 [DET] Add both prototypes and comments to `include/telaviva_inference.h` and both entries to `crates/telaviva-inference/src/header_contract_tests.rs`. Check whether `tools/windows/check-dll-exports.ps1` keeps its own list, and update it if so.
- [x] T007 [DET] Create `crates/telaviva-core/tests/face_confidence.rs` with failing tests for the setting: default 50; 30, 50 and 90 accepted and kept after a restart; 29, 91, a string and `null` rejected with nothing stored; a 0.1.8 file without the key loads as 50 with its other values intact; a file with 10 loads as 30, and with 99 as 90.
- [x] T008 [DET] In the same file, add failing tests for the observation: `confidence` accepted with `present` and `absent`; rejected with other statuses, below 0, above 1 and as a string; `camera.face_confidence` follows the last observation; `null` when it is omitted, in low light, after a camera failure and while suspended; the value appears in neither `settings.json` nor `tv_diagnostics_drain`.
- [x] T009 [DET] In `crates/telaviva-core/src/settings.rs`, add `face_confidence_percent` with its default, range check and load clamp, next to `lock_delay_s`.
- [x] T010 [DET] In `crates/telaviva-core/src/core.rs`, accept the key in `update_settings`, accept and validate `confidence` in `presence_observation`, keep the last value, and add `face_confidence` to the camera snapshot next to `presence_sensor`.
- [x] T011 [DET] Run `cargo fmt --check`, `cargo clippy --workspace --all-targets --locked` and `cargo test --workspace --locked`.

**Checkpoint**: ✋ Detector and core ready; the default behaves as before

**Notes**: overlap suppression is kept in the scored path (it never removes the highest score). `image` is also a dev-dependency of `telaviva-inference`, so the model tests run in CI without the `bench` feature. `check-dll-exports.ps1` reads the headers and needed no change. The macOS model test skips without a runtime and has its own step in `macos.yml`.

## Phase 3: Detection confidence in both apps (P1) ⏳ 🎯 MVP (~25 min)

**Goal**: the user sets the minimum in Advanced and sees the last reading.
**Independent Test**: on the owner's PC, with the slider above the empty-room reading, the display dims after the owner leaves and stays dim.

### Windows

- [x] T012 [P] [DET] Create `native/windows/Tests/face_confidence.cpp` with failing tests: 50 gives exactly 0.5f; 30 and 90; 0.648 shows 64; 0.65f shows 65; no value gives no text.
- [x] T013 [P] [DET] Add failing tests to `Tests/settings_payload.cpp` (draft, clamp, payload) and `Tests/json_codec.cpp` (setting, `camera.face_confidence` as number and `null`, and `confidence` in the observation only for present and absent).
- [x] T014 [DET] Add failing tests to `Tests/camera_lifecycle_driver.cpp` and `Tests/inference_host.cpp`: the minimum of the latest snapshot reaches the analyzer for color and infrared; a change applies to the next frame and does not reopen the camera; 0.5 before the first snapshot; the score reaches the observation; the self-test still uses the old functions. Update the fakes there and in `Tests/provider_selection.cpp`.
- [x] T015 [DET] Create `Platform/FaceConfidence.h` and update `Platform/JsonCodec.{h,cpp}` and `Platform/SettingsModel.{h,cpp}`.
- [x] T016 [DET] Update `Platform/FrameAnalyzer.h` (minimum in `detect`, optional score in `FrameAnalysis`), `Platform/InferenceHost.{h,cpp}` (two scored calls in `IDetectorApi`) and `Platform/CameraLifecycleDriver.cpp` (copy the setting in `onSnapshot`, pass it, report the score).
- [x] T017 [DET] Add a slider control with a value label to `TelaViva/Host/SettingRow.{h,cpp}`: 30 to 90, step 5, keyboard support, accessible name and value. It reports a change only when the step changes.
- [x] T018 [DET] Add the rows of Decision 4 to the Camera section of `TelaViva/AdvancedPage.xaml.{h,cpp}`, with the strings in both `Resources.resw`. The existing 1-second timer updates the reading. A snapshot that arrives while the user drags must not move the slider.

### macOS

- [ ] T019 [P] [DET] Create `native/macos/Tests/FaceConfidenceTests.swift` and `tools/tests/test-face-confidence.sh` with the cases of T012, and add the script to `.github/workflows/macos.yml`. Then create `native/macos/TelaViva/FaceConfidence.swift`.
- [ ] T020 [P] [DET] Add failing tests to `native/macos/Tests/CoreBridgeTests.swift`: the setting makes a round trip and defaults to 50; `faceConfidence` decodes as number, `null` and missing. Then update `CoreBridge.swift`.
- [ ] T021 [DET] Update `PresenceCamera.swift`: copy the setting in `apply` on the camera queue, call `tv_inference_detect_bgra_scored`, and send `confidence` with present and absent. `validate` keeps the old function.
- [ ] T022 [DET] Add the rows of Decision 4 to `advancedTab` in `SettingsView.swift`, with the texts in `Localization.swift`. Put the new observer in its own computed property, so the type checker does not time out.
- [ ] T023 [DET] Add `FaceConfidence.swift` to `SOURCES` in `packaging/macos/build-app.sh`, to `project.pbxproj`, and to the test scripts that compile `CoreBridge.swift`, if it uses the new file.

### Check

- [x] T024 [DET] Build and run all Windows tests. Start the new build on the PC, with the owner's agreement to replace the running app. Confirm that moving the slider changes `settings.json` once per step, that the camera does not reopen, and that the reading updates.
- [ ] T025 [DET] **[owner]** Check SC-001: note the empty-room reading, set the slider above it, and leave 5 times. The display must start to dim within 25 seconds and stay dim until the return.

**Checkpoint**: ✋ The slider works and can ship without the phases below

**Notes** (2026-12-23): on the PC, the slider wrote `settings.json` once per step, "Use default" returned to 50, and the reading updated on the next check with nobody in front of the camera. That the camera stays open on a change is covered by `lifecycle_driver_changed_minimum_applies_to_the_next_frame_without_reopening_the_camera`; it was not observed on the device. T019 to T023 stay open until `macos.yml` compiles them.

## Phase 4: Parity test (P2) ⏳ (~8 min)

**Goal**: differences between the platforms are visible and controlled. **Independent Test**: `cargo test -p telaviva-core --test ui_parity`.

- [x] T026 [PAR] Create `crates/telaviva-core/tests/ui_parity.rs` as in Decision 10: read the texts of both platforms, the page order in `SettingsNavigation.swift` and `SettingsWindow.xaml`, the allowed list with a reason per entry, and the table of keys with different names. Unit-test its small parsers. It must fail now, listing the real differences.
- [x] T027 [PAR] Unify the texts in the table of Decision 10 in `Localization.swift` and both `Resources.resw`. The page order still fails until Phase 5.

## Phase 5: Windows structure (P2) ⏳ (~20 min)

**Goal**: six pages in the common order. **Independent Test**: the page order test passes and opening each page changes no setting.

- [x] T028 [WIN] Create `TelaViva/Host/SettingsPageSupport.{h,cpp}` with `loc`, `utf8`, `makeSwitch` and `edit`, and use it in the existing pages. No visible change.
- [x] T029 [WIN] Create `ProtectionPage.xaml`, `.xaml.h` and `.xaml.cpp`, and register it in `Project.idl` and `TelaViva.vcxproj`.
- [x] T030 [WIN] Move the five sections (OLED protection, Presence checks, Keep awake, Absence, Monitors in protection) from `GeneralPage` to `ProtectionPage`, with their members, helpers, signatures and timers.
- [x] T031 [WIN] Move the camera picker, status, infrared row, warning bar and privacy link from `GeneralPage` to the top of the Camera section in `AdvancedPage`. `GeneralPage` keeps the language and start at login; remove what it no longer uses.
- [x] T032 [WIN] Add Protection as the second item in `SettingsWindow.xaml`, `.xaml.h` and `.xaml.cpp` (enum, navigation, host, strings), with the `shield` icon and `settings.tab.protection` in both languages.
- [x] T033 [WIN] On `ProtectionPage`, disable the absence switch while presence protection is off, and show which display the brightness value belongs to.
- [x] T034 [WIN] Set the minimum window size to 760 x 560 in `SettingsWindow.xaml.cpp`.
- [x] T035 [WIN] List the built-in display first in `buildFlyoutState` in `Host/AppController.cpp`.
- [x] T036 [WIN] Build, run all tests and open each page. Compare `settings.json` before and after opening the pages, and check a language change with Protection open.

**Checkpoint**: ✋ Windows has the common structure

**Notes** (2026-12-23): the caption key is `presenceMinBrightnessForDisplay`, because a dot in a `.resw` name creates a scope and clashed with `presenceMinBrightness`; the parity test maps it to the macOS key. All six pages opened on the PC without changing `settings.json`, and the Protection page followed a language change. `ui_parity` passes 7 of 7.

## Phase 6: macOS structure (P2) ⏳ (~20 min)

**Goal**: same window, controls, popup and menu content. **Independent Test**: the macOS workflow passes on the branch.

- [ ] T037 [P] [MAC] Window: change `native/macos/Tests/SettingsWindowLayoutTests.swift` first (1100 x 800, and `openingSize` for 1280 x 800, 1440 x 900 and a large screen). Then update `SettingsWindowLayout.swift` and `openSettings` in `MenuBarController.swift`.
- [ ] T038 [P] [MAC] Number fields: add failing decimal cases to `native/macos/Tests/ThemeTests.swift` (comma, point, clamp, step 0.25), then extend `StepperValue.swift` and `StepperRow.swift`.
- [ ] T039 [MAC] Replace the three sliders of Presence checks in `SettingsView.swift` with number fields. Keep the ranges and the per-display value.
- [ ] T040 [P] [MAC] Card status: create `native/macos/Tests/MonitorCardStatusTests.swift` and `tools/tests/test-monitor-card-status.sh` (order: identical monitors, asleep, not supported, not responding, none; "follows" wins), add the script to `macos.yml`, then create `MonitorCardStatus.swift`.
- [ ] T041 [MAC] In `MonitorPopup.swift`, show the card status and the camera problem notice with the privacy link. Add the same link to the Camera section in `SettingsView.swift`. Add the texts to `Localization.swift`.
- [ ] T042 [MAC] Create `StatusItemMenu.swift` and use it in `MenuBarController.swift`: right-click and Control-click open Settings, About and Quit; left-click keeps the popup; About opens the About page.
- [ ] T043 [MAC] Reorder `AboutView.swift` to Updates, Project, Licenses, with the common version and copyright lines. Add the new files to `build-app.sh` and `project.pbxproj`.
- [ ] T044 [MAC] Push the branch, with the owner's agreement, and run `macos.yml`. Fix what fails.

**Checkpoint**: ✋ `ui_parity` passes with only allowed differences

## Final Phase: Polish ⏳ (~12 min)

- [x] T045 [P] Create `adr/0055-user-adjustable-face-confidence.md` and `adr/0056-common-settings-structure.md`. Add dated amendments to `adr/0042-occlusion-robust-face-detection.md` and `adr/0053-infrared-presence-detection-on-windows.md`.
- [x] T046 Check SC-007 on the PC: start the new build with the settings file saved in T002 and confirm that every saved value is kept.
- [x] T047 [P] Update `api.md` (setting, observation, snapshot, two functions) and `ARCHITECTURE.md` (detector, Settings structure).
- [x] T048 [P] Update `docs/styleguide.md`: page structure, window size, slider row, number fields, popup, icon menu, and the list of allowed differences.
- [x] T049 [P] Update `docs/user-guide.md` (how to choose the minimum confidence; new places of the settings) and `CHANGELOG.md` under Unreleased.
- [x] T050 Fix the stale comment about the production threshold in `crates/telaviva-inference/examples/occlusion_bench.rs`.
- [ ] T051 Run everything again: `cargo fmt --check`, clippy, `cargo test`, the Windows build and tests, and both workflows.
- [ ] T052 **[owner]** Go through both apps side by side (SC-005 and SC-006): pages, sections, rows, order, window size on a small and a large screen, popup, right-click menu, both languages, Narrator and VoiceOver on the slider.

**Notes** (2026-12-23): T046 compared the settings file after the new build ran with the copy from T002; the only difference was the new `face_confidence_percent` key.

## Dependencies & Execution Order

```text
Phase 1 -> Phase 2 -> Phase 3 (MVP) -> Phase 4 -> Phase 5 -> Polish
                                              \-> Phase 6 -/
```

- Phase 3 needs Phase 2. Within it, the Windows and macOS parts are independent.
- Phase 4 comes before the structure work, so the test guides it. It does not need Phase 3, but both edit the text files.
- T031 touches the section that T018 creates, so Phase 5 comes after Phase 3.
- Phases 5 and 6 are independent of each other.
- T028 to T033 are sequential. T034 and T035 can run at any point in Phase 5.
- In Phase 6, T037, T038 and T040 can run in parallel. T039 needs T038, and T041 needs T040.

## Implementation Strategy

- **MVP first**: Phases 1 to 3 solve the false face on the owner's PC and can be released alone.
- **Then parity**: one commit per checkpoint, so a page move can be reverted without losing the slider.
- **macOS risk**: push after Phase 3 and again after Phase 6, instead of leaving every macOS error for the end.

## Progress Tracking

⏳ Not Started · ⏰ In Progress · ✅ Completed. Update as you go, including the Notes of each phase.

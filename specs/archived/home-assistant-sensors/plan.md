# Tasks: Home Assistant sensors

**Branch**: home-assistant-sensors **Specs**: [spec.md](spec.md) **Architecture**: [architecture.md](architecture.md) **Contracts**: [contracts.md](contracts.md) **Status**: Completed ✅

## Phase 1: Core ✅

⚠️ Blocks the shells.

- [x] T001 [US1] `crates/telaviva-core/src/ha/url.rs`: address normalization and the WebSocket address.
- [x] T002 [US1] `crates/telaviva-core/src/ha/{mod,session}.rs`: driver and session over text messages; remove `src/mqtt/`.
- [x] T003 [US2] `crates/telaviva-core/src/ha/browse.rs`: one-shot entity list.
- [x] T004 [US1] `ffi.rs`, `include/telaviva_core.h`: `tv_ha_*`.
- [x] T005 [US3] `sensors/{mod,settings}.rs`: settings shape, error codes.
- [x] T006 `tests/ha_contract.rs`; adapt `sensor_*_contract.rs`, `header_contract.rs`; delete `mqtt_contract.rs`.
- [x] T007 [P] `tools/tests/ha-test-server.mjs`: fake Home Assistant without packages.

**Checkpoint**: fmt, clippy and workspace tests pass (UI parity may wait for Phase 2).

## Phase 2: Shells ✅

- [x] T008 [P] [US1] Windows `Platform/`, `Host/`: transport, driver, token store, settings mirror.
- [x] T009 [US2] Windows pages, add-sensor dialog and strings.
- [x] T010 Windows tests (driver, transport, end to end, settings, token store, strings).
- [x] T011 [P] [US1] macOS transport, driver, token store, settings mirror.
- [x] T012 [US2] macOS views and strings.
- [x] T013 macOS tests and `tools/tests/*.sh`.

**Checkpoint**: Windows build and tests pass; macOS CI passes.

Passed on 2027-01-01: Windows build with 1269 tests, macOS CI run 53166205023. Screens and the real server are checked by the owner (`validation/hardware-checklist.md`).

## Phase 3: Polish ✅

- [x] T014 `adr/0061`, mark ADR 0060 superseded; `ARCHITECTURE.md`, `api.md`, `AGENTS.md`, `README.md`, `docs/`.
- [x] T015 Version 0.3.0 and `CHANGELOG.md`.
- [x] T016 CI workflows, uninstaller credential cleanup.
- [x] T017 `validation/hardware-checklist.md` for the owner.
- [x] T018 Final search for `mqtt` outside history records; full verification.

## Dependencies & Execution Order

Phase 1 → Phase 2 (Windows and macOS in parallel) → Phase 3. T007 runs in parallel with Phase 1.

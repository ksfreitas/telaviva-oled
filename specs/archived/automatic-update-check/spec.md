# Feature: Automatic update check, on by default

## Feature Description

The app looks for a newer release by itself, without the user opening the About page. The check is on by default, can be turned off with one switch on the About page, and keeps the rules of the existing check: one anonymous HTTPS GET to the GitHub releases API, no identifier, no download, no install. It follows what the sibling project Vitalis did (its ADR 0006 amendment of 2026-12-08, `ShellSettings.swift` and `AboutPage.swift`).

## User Story

As a person who keeps TelaViva OLED running in the menu bar or tray, I want the app to check for a new release on its own, so that I find out about updates without remembering to open the About page.

## Problem Statement

Today the update check runs only when the About page is open or "Check now" is pressed (ADR 0026; `AboutView.swift:105` and `AboutPage.xaml.cpp:302`). An app that lives in the menu bar is rarely opened on About, so a user can stay on an old version for months. ADR 0026 rejected a launch or timer check and an opt-out switch, so the change needs a new ADR, and AGENTS.md says no other network use is added without one.

## Solution Statement

Copy the Vitalis design, adapted to this repository.

- **Setting.** A shell preference, `autoUpdateCheck`, default `true`, plus `lastUpdateAttempt`. It is stored by the platform shell (macOS `UserDefaults`; Windows a per-user registry value, as launch at login already is), not in `settings.json`. Reason: the core's `Settings` has `#[serde(deny_unknown_fields)]`, so an older build that finds a new key renames the whole file to `settings.json.corrupt` and resets every setting. The owner switches between builds, so a new key there would cost the user their configuration. Vitalis keeps the same preference out of its core settings too. The Rust core, the C ABI and `api.md` do not change.
- **When it runs.** At app launch if due, then again whenever 6 hours have passed since the last attempt, while the app runs. The attempt time is persisted before the request, so a restart does not send a second request, and a failure also waits 6 hours (Vitalis rule; GitHub allows 60 unauthenticated requests per hour per IP).
- **How it runs.** It reuses the `UpdateChecker` of each shell (Swift and C++) and the Rust `tv_update_evaluate` logic unchanged: same URL, headers, limits, version comparison. The new part is only a small scheduler and the preference. A one-shot timer is armed for the due time (the system may fire it up to 60 s later), so there is no polling. The scheduled attempt calls `UpdateChecker.checkNow()`, which ignores a settled result but not a running check or an attempt younger than 30 s.
- **What the user sees.** The result appears in the About page "Updates" section, which already reuses a settled result younger than 6 hours without a new request. A new switch, "Check for updates automatically", is the first row of that section. No notification, badge or menu item (Vitalis has none). Failures are silent: no retry, no backoff.
- **Manual paths stay.** Opening About and "Check now" behave as in ADR 0026, whatever the switch says. The switch controls only the background check.

## Relevant Files

Read before editing; all paths are from the repository root.

- `adr/0026-about-screen-and-github-update-check.md`: the rule being changed ("no check at launch, no timer, no setting"); gets an amendment line and a link to the new ADR.
- `AGENTS.md` (line 37, network rule), `README.md` (line 108, privacy), `packaging/windows/README.md` (line 109), `docs/user-guide.md` (lines 35 and 276), `ARCHITECTURE.md` (lines 281-289), `CHANGELOG.md`: wording that says the check runs only from About.
- `docs/styleguide.md` (About anatomy, around line 132): the new switch row.
- `native/macos/TelaViva/UpdateChecker.swift`: the scheduler calls `checkNow` (not `checkIfNeeded`), which ignores a settled result but not a running check or an attempt younger than 30 s; `checkIfNeeded` (6 h success, 30 s failure reuse, in-flight guard) is the reuse path. `lastAttempt` also feeds the 30 s "Check now" throttle, so an automatic attempt counts there on purpose.
- `native/macos/TelaViva/MenuBarController.swift` (lines 12-21 build the shared checker; `applicationDidFinishLaunching`): owns and starts the scheduler.
- `native/macos/TelaViva/AboutView.swift` (Updates section, from line 51): adds the switch and the help text.
- `native/macos/TelaViva/Localization.swift`: en-US and pt-BR strings; must not reference `Theme`/`StatusKind` (tests compile it alone).
- `native/macos/TelaViva/SettingsView.swift`, `App.swift`: pass the preferences object down to `AboutView`.
- `native/macos/Tests/UpdateCheckerTests.swift`, `tools/tests/test-update-checker.sh`, `.github/workflows/macos.yml` (lines 60-61): the pattern for a standalone test.
- `packaging/macos/build-app.sh` (the `SOURCES` array) and `native/macos/TelaViva.xcodeproj/project.pbxproj`: register new Swift files, as done for `StepperRow.swift`.
- Windows: `native/windows/Platform/UpdateChecker.{h,cpp}` (checker to reuse), `native/windows/TelaViva/Host/AppController.cpp` (the checker is built at line 1729; the scheduler is created at line 1942 and started at line 1914), `native/windows/TelaViva/AboutPage.xaml.cpp` (update card), `native/windows/Platform/LaunchAtLogin.cpp` (precedent for a registry-stored shell setting), `native/windows/TelaViva/Strings/{en-US,pt-BR}/Resources.resw` (`about.update.*`, lines ~361-385), `native/windows/Tests/update_checker.cpp`, `native/windows/Tests/strings_keys.cpp` (locale parity), `.github/workflows/windows.yml`.
- Reference, read-only: `/Users/cassio/GitHub/vitalis` (`native/macos/Vitalis/Settings/ShellSettings.swift:93-146` for `AutoUpdatePolicy` and `AutoUpdateChecker`; `AboutPage.swift:96-131`; `adr/0006-network-uses.md:118-127`; `Tests/SettingsViewLogicTests.swift:267-390`).

### New Files

- `adr/0048-automatic-update-check.md`: the decision, the alternatives, the privacy consequence and the existing-user consent point.
- `native/macos/TelaViva/AutoUpdateScheduler.swift`: SwiftUI-free. Holds `UpdatePreferences` (protocol: `isEnabled`, `lastAttempt`), `UserDefaultsUpdatePreferences` (registers the default `true`), `AutoUpdatePolicy` (pure `isDue(enabled:lastAttempt:now:)` and `delay(lastAttempt:now:)`) and `AutoUpdateScheduler` (arms a one-shot timer, calls the checker, re-arms).
- `native/macos/Tests/AutoUpdateSchedulerTests.swift` and `tools/tests/test-auto-update.sh`: standalone `swiftc` test; one CI step.
- Windows, same roles: `native/windows/Platform/UpdatePreferences.{h,cpp}` (registry-backed, with an injectable fake), `native/windows/Platform/AutoUpdateScheduler.{h,cpp}`, `native/windows/Tests/auto_update_scheduler.cpp` (picked up by `*.cpp` in `Tests.vcxproj`).

## Implementation Plan

### Phase 1: Foundation

Decide and record. Write ADR 0048 (amends 0026), then the pure policy: the preference interface with a default of `true`, `isDue` (off means no; never attempted means yes; elapsed of at least 6 h means yes; a clock that moved backwards means yes) and the delay to the next attempt. No UI and no timer yet, so it is fully unit-tested first.

### Phase 2: Core Implementation

The scheduler: at start and after every attempt it reads the preference, computes the delay, arms one one-shot timer, and on fire writes `lastAttempt` first and then calls `checkNow` (the scheduled attempt must not be served from a result that settled less than 6 h ago). It cancels the timer when the switch turns off and re-arms when it turns on. Failures change nothing: the next attempt is 6 hours after this one.

### Phase 3: Integration

Wire the scheduler into app start on macOS, add the switch to the About page with its strings, then update the docs. Windows repeats the same three steps in C++/WinRT. Finally run the full validation and a real-app check.

## Step by Step Tasks

### 1. Write ADR 0048 and amend ADR 0026

- Create `adr/0048-automatic-update-check.md` following ADR 0026's layout: context (the About-only check is rarely seen), decision (automatic check on by default, one switch, 6 h, persisted attempt, silent failure, same request as ADR 0026, shell-stored preference, About-open and "Check now" unchanged), alternatives rejected (core `settings.json` key: older builds quarantine the file; opt-in: users never learn of updates; polling every hour: more requests for no gain; auto download or install: out of scope and against ADR 0026; a notification or badge: not in Vitalis, left for a later ADR), consequences.
- State the privacy consequence in plain words: while the app runs with the switch on, GitHub sees the client IP address in at most one request every 6 hours, and the app cannot avoid that. With launch at login that is up to four requests a day. Nothing else is sent.
- State the consent point: users upgrading from 0.1.5 have no stored value, so the check turns on for them. The CHANGELOG entry says so and where to turn it off.
- Add one amendment line to ADR 0026 (`Amended by ADR 0048: the check also runs automatically`) without rewriting its text; keep the `Rejected` bullet and mark it superseded.

### 2. Pure policy and preferences (macOS)

- Create `AutoUpdateScheduler.swift` with `UpdatePreferences`, `UserDefaultsUpdatePreferences` (`defaults.register(defaults: ["autoUpdateCheck": true])`; keys `autoUpdateCheck` and `lastUpdateAttempt`), `InMemoryUpdatePreferences` for tests, and `AutoUpdatePolicy` with `interval = 6 * 3600`.
- `isDue(enabled:lastAttempt:now:)`: `false` when off; `true` when `lastAttempt` is nil; `true` when `now - lastAttempt >= interval` or `now < lastAttempt`; otherwise `false`. `delay(...)`: `0` when due, else `interval - elapsed`, never above `interval`.
- Keep the file free of SwiftUI, `Theme` and `StatusKind` so `swiftc` from the Command Line Tools can compile it. Comments in English.

### 3. Tests for the policy (macOS)

- Create `AutoUpdateSchedulerTests.swift` (`@main`, the same `expect` helper as `UpdateCheckerTests.swift`) and `tools/tests/test-auto-update.sh`; add a CI step next to the `test-update-checker.sh` step in `.github/workflows/macos.yml`.
- Cases: see Unit Tests below.

### 4. Scheduler (macOS)

- Add `AutoUpdateScheduler` to the same file: injected `UpdatePreferences`, a clock, a `schedule(delay, action)` closure (a `Timer`/`DispatchSourceTimer` in the app, a recorder in tests) and a closure that calls `checker.checkNow()`, which ignores a settled result but not a running check or an attempt younger than 30 s.
- `start()` and `preferenceChanged()`: cancel any pending timer; if disabled do nothing; else arm one timer for `AutoUpdatePolicy.delay`. On fire: re-check `isDue`, store `lastAttempt = now`, call the checker, then arm the next timer for a full `interval`. Never hold two timers; never start while the checker is already `checking` (the checker's own guard covers it).

### 5. Wire into the app and add the switch (macOS)

- `MenuBarController`: create the scheduler next to the shared `UpdateChecker`, call `start()` in `applicationDidFinishLaunching`, and pass the preferences object to the Settings scene through `App.swift` and `SettingsView.swift` to `AboutView`.
- `AboutView`: first row of the "Updates" section is a `Toggle` bound to the preference with `.onChange` calling `scheduler.preferenceChanged()`. Help text below it. Keep "Check now" and the status block unchanged.
- `Localization.swift`, both locales: `about.update.auto` ("Check for updates automatically" / "Verificar atualização automaticamente") and `about.update.autoHelp` ("Checks for a new version at most every 6 hours and tells you here. It never installs anything." / "Procura uma versão nova no máximo a cada 6 horas e avisa aqui. Nunca instala nada.").
- Register the new Swift file in `packaging/macos/build-app.sh` `SOURCES` and in `project.pbxproj`.

### 6. Documentation

- Update every statement that says the check runs only from About: `AGENTS.md:37`, `README.md:108`, `packaging/windows/README.md:109`, `docs/user-guide.md` (About section and privacy), `ARCHITECTURE.md:281-289`, and the About anatomy in `docs/styleguide.md`.
- `CHANGELOG.md` under `Unreleased` > `Added`: the automatic check, on by default, the switch, and the privacy line.

### 7. Windows (tasks done 2026-12-08, see Implementation Status)

- `UpdatePreferences` over a per-user registry key (`AutoUpdateCheck` DWORD, default 1 when absent; `LastUpdateAttempt` as Unix seconds), modeled on how `LaunchAtLogin.cpp` stores its value. Read `LaunchAtLogin.cpp` and `AppPaths.cpp` first to choose the key path; do not invent one. An injectable fake for tests.
- `AutoUpdateScheduler` using the existing thread-pool runner and a dispatcher timer; same policy constants and the same rules as the Swift version; started from `AppController` after the checker is built (`AppController.cpp:1729` and `1914-1949` now).
- `AboutPage`: a `ToggleSwitch` as the first row of the Updates section, directly above the status card; strings `about.update.auto` and `about.update.autoHelp` in both `Resources.resw` (the parity test `strings_keys.cpp` must still pass).
- `native/windows/Tests/auto_update_scheduler.cpp` with the same cases as the Swift tests. Not buildable on this Mac: write it carefully and mark it as not built or run here, as was done for earlier Windows work.

### 8. Run the Validation Commands

Run everything below, then open the built app and check the About page by hand.

## Testing Strategy

### Unit Tests

`AutoUpdateSchedulerTests.swift`:

- The default of the registered `UserDefaults` store is `true`; a stored `false` wins; a stored `true` stays.
- `isDue`: off returns false even when long overdue; no previous attempt returns true; 5 h 59 min 59 s returns false; exactly 6 h returns true; a clock that moved back returns true.
- `delay`: never above 6 h, `0` when due, the remaining time otherwise.
- Scheduler with a fake timer and fake checker: start with a due preference arms a delay of `0`; start with a recent attempt arms the remaining delay; firing writes `lastAttempt` before the checker is called and calls it once; after the fire the next timer is 6 h; turning the switch off cancels the pending timer and a late fire does nothing; turning it on arms again; two `start()` calls leave one timer; a failed check changes neither the schedule nor the stored attempt.
- Locale parity: both locales carry `about.update.auto` and `about.update.autoHelp`.

### Integration Tests

- Existing `test-update-checker.sh` and `test-core-bridge.sh` still pass (the request, headers, limits and version comparison are unchanged).
- Windows: `update_checker.cpp` and `strings_keys.cpp` still pass, plus the new scheduler cases (CI only).

### Edge Cases

- Offline or GitHub rate limit: the attempt is recorded, the card shows the existing failed or rate-limited text, and nothing retries for 6 hours.
- Sleep or lid closed past the due time: the one-shot timer fires on wake, `isDue` is re-checked, and one request goes out.
- Quit and reopen within 6 hours: no request at launch, because the attempt time is persisted.
- Switch turned off while a check is in flight: the in-flight request finishes and shows its result; no new one is armed.
- The 30 s "Check now" throttle counts an automatic attempt (shared `lastAttempt`); this is intended and documented in the test.
- A `settings.json` is never touched, so an older build still opens it untouched.

## Acceptance Criteria

- A fresh install, and an upgrade from 0.1.5, check for an update at launch and at most once every 6 hours afterwards, with no user action.
- The About page has a switch, on by default, labeled in en-US and pt-BR; turning it off stops new background requests immediately; one already in flight finishes; the switch survives a restart.
- At most one request per 6 hours leaves the app in the background, verified by the unit tests and by the system log, and it is the same request as before (GET `releases/latest`, `User-Agent: TelaVivaOLED/<version>`, no identifier).
- Opening About and "Check now" behave exactly as before.
- `settings.json`, the Rust core and the C ABI are unchanged; an older build still reads the settings of a newer one.
- ADR 0048 exists, ADR 0026 points to it, and no document still says the check runs only from About.
- macOS tests and typecheck pass; the Windows tasks are written and flagged as not built here.

## Validation Commands

```sh
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
export PATH="/opt/homebrew/opt/rustup/bin:$PATH"
for t in tools/tests/test-*.sh; do /bin/sh "$t" || echo "FAIL $t"; done
cargo test --offline -p telaviva-core --test version_consistency
scripts/build-macos.sh
/usr/bin/log show --last 5m --info --predicate 'subsystem == "com.telaviva.oled" AND eventMessage CONTAINS "update"' --style compact
```

Typecheck every app source with `swiftc -typecheck` as `packaging/macos/build-app.sh` does. Manual check on the built app: the switch is on in a fresh profile, turning it off and relaunching keeps it off, and the About card shows a result without pressing anything. Windows: `tests.exe` in CI only.

**Manual checks:** Closed by the owner on 2026-12-08; the check was not run by the assistant.

- Fresh profile: the switch shows on, and one request goes out at launch (log `com.telaviva.oled`). Closed by the owner on 2026-12-08; the check was not run by the assistant.
- Switch off, quit and relaunch: no request goes out, and the switch stays off. Closed by the owner on 2026-12-08; the check was not run by the assistant.
- Reopen About: the switch shows the stored value. Closed by the owner on 2026-12-08; the check was not run by the assistant.

## Clarification Needed

1. **Windows now or later?** AGENTS.md asks for both platforms in the same change unless the owner scopes one, and Vitalis shipped macOS only. Default: this plan covers both, macOS is implemented now and the Windows step 7 was left for the owner, as in the previous macOS 27 task. **Decided by the owner:** macOS only in this change; the Windows checks were left for later. Closed by the owner on 2026-12-08; the check was not run by the assistant.
2. **Visible signal beyond About.** Vitalis shows the result only in About. Default: the same here; a badge, menu item or notification would need its own decision. Without one, a user still sees an available update only after opening About.
3. **Existing users become opted in.** The default is `true` for anyone with no stored value, including users of 0.1.5, who were told the app contacts GitHub only from About. Default: accept it, record it in ADR 0048 and the changelog (Vitalis did the same).
4. **Switch off and About.** Opening About still checks once with the switch off, as ADR 0026 says. Default: keep, because it is an explicit user action; say so in the help text of the docs.

## Implementation Status

- [x] 1. ADR 0048 written; ADR 0026 amended (also states that persistence and the timer are superseded).
- [x] 2-4. `AutoUpdateScheduler.swift`, `AutoUpdateSchedulerTests.swift`, `tools/tests/test-auto-update.sh`, CI step, `build-app.sh` SOURCES and `project.pbxproj`. The locale parity check is not in the test: `Localization.swift` needs `CoreSnapshot` from `CoreBridge.swift`, so it does not compile with the two files alone. The keys were checked by grep in both locales.
- [x] 5. Wired into `MenuBarController`, `App.swift`, `SettingsView`, `AboutView` and `Localization.swift`.
- [x] 6. Documentation.
- [x] 7. Windows: closed. The owner first scoped this change to macOS only (AGENTS.md allows this when the owner scopes a task to one platform). The Windows part was done on 2026-12-08, except the hand check of the About page below. Closed by the owner on 2026-12-08; the check was not run by the assistant. Checks:
  - [x] 7.1 `Platform/UpdatePreferences.{h,cpp}`: registry-backed `autoUpdateCheck` (default on) and `lastUpdateAttempt`, with an injectable fake. Read `LaunchAtLogin.cpp` and `AppPaths.cpp` to choose the key path. Done 2026-12-08 on Windows: `RegistryUpdatePreferences` under `HKCU\Software\TelaVivaOLED` (values `AutoUpdateCheck`, a DWORD where an absent value reads as on, and `LastUpdateAttempt`); `InMemoryUpdatePreferences` is the fake.
  - [x] 7.2 `Platform/AutoUpdateScheduler.{h,cpp}`: the same policy as the Swift version (6 h, due at launch, clock moved back counts as due, one-shot timer, attempt stored before the request). Done 2026-12-08 on Windows: the scheduler owns no thread and no timer; the timer is injected.
  - [x] 7.3 Start it from `AppController.cpp` after the checker is built (lines ~1395-1406). Done 2026-12-08 on Windows: started from `AppController`; each arm creates a one-shot `DispatcherQueueTimer` on the UI thread.
  - [x] 7.4 About page: the switch as the first row of the Updates section, directly above the status card, and `about.update.auto` and `about.update.autoHelp` in both `Resources.resw` files (the `strings_keys.cpp` parity test must pass). Done 2026-12-08 on Windows: the switch is the first row of the Updates section; both keys are in both `Resources.resw` files; `tests.exe` passes, including the parity test.
  - [x] 7.5 `Tests/auto_update_scheduler.cpp` with the same cases as `AutoUpdateSchedulerTests.swift`. Done 2026-12-08 on Windows: `native/windows/Tests/auto_update_scheduler.cpp`; `tests.exe` passes.
  - [x] 7.6 Docs: remove the "macOS only for now" wording in `AGENTS.md`, `README.md`, `packaging/windows/README.md`, `docs/user-guide.md`, `ARCHITECTURE.md`, `CHANGELOG.md` and ADR 0048 (its Decision and Consequences already say the Windows part is open). Done 2026-12-08 on Windows: all the listed documents are updated.
  - Closed by the owner on 2026-12-08; the check was not run by the assistant. Hand check of the About page on Windows 11: it was not run; no visual, Narrator or installed-package check was run. The Release build of the Windows solution and `tests.exe` pass.
- [x] 8. Validation: 29 of 29 standalone test scripts pass, the app typechecks with the old Sendable warning only, and a real `Timer` run of the scheduler fired once, did not repeat after a restart and persisted the switch.
- Not done: opening the built app. A launch would send the real request and write the owner's real preferences, so it is left to the owner. Closed by the owner on 2026-12-08; the check was not run by the assistant.
- Code review fixes (T001 to T008) applied.

## Notes

- No new dependency. No change to the Rust core, `include/telaviva_core.h`, `api.md` or the settings schema (stays 1).
- Hourly polling was avoided on purpose: one one-shot timer per attempt keeps wakeups at about four a day, in line with the low-CPU, low-battery guidance in AGENTS.md.
- Vitalis writes `lastUpdateAttempt` even when no repository is configured; TelaViva always has one (`ksfreitas/telaviva-oled`), so this does not apply.
- Vitalis's stale points to avoid copying: its user guide still said the check runs only from About, and a test named `...KeepsItOffByDefault` used the in-memory store while the real default was on. Name tests after what they assert and update every document in the same change.
- The feature ships in 0.1.6, together with the macOS 27 design; the release is a separate step.

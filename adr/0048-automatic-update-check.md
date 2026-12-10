# ADR-0048: Automatic update check, on by default

**Status:** Accepted; implemented on macOS and Windows. Windows hand check: Closed by the owner on 2026-12-08; the check was not run by the assistant.
**Date:** 2026-12-08
**Feature:** automatic-update-check
**Spec:** [Spec](../specs/archived/automatic-update-check/spec.md)

## Context

[ADR 0026](0026-about-screen-and-github-update-check.md) runs the update check only when the About page is open or when the user presses "Check now". It rejected a check at launch, a timer and an opt-out switch. That fit an app whose About page is the normal place to look for updates. TelaViva OLED lives in the macOS menu bar and the Windows tray, and it is rarely opened on About. A user can stay on an old version for months without learning that a newer release exists.

The owner wants the app to look for a new release by itself, with one switch to turn that off. This changes when the app makes its one network request, and the network rule in AGENTS.md allows only what ADR 0026 records. So the change needs its own decision.

## Decision

- The app checks for a newer release by itself. The check is on by default.
- The request is the one of ADR 0026, unchanged: one anonymous HTTPS `GET` to `https://api.github.com/repos/ksfreitas/telaviva-oled/releases/latest`. It carries no identifier, no `Authorization` header, no cookies and no query string, and only the app version in `User-Agent`. The app never downloads or installs anything.
- The check runs at app launch if it is due. After that it runs again once 6 hours have passed since the last attempt, while the app runs. A one-shot timer is armed for the due time and the system may fire it up to 60 seconds later, which lets the system group wakeups, so the app does not poll. If the clock has moved backwards, the check counts as due.
- The attempt time is stored before the request is sent, so a restart does not send a second request. A failed attempt also waits 6 hours. Six hours also keeps the app far below GitHub's limit of 60 unauthenticated requests per hour per IP address.
- The attempt time is the first persisted value that the "nothing persisted" rule of ADR 0026 does not cover. The in-memory result cache is still not persisted.
- Failures are silent. There is no retry and no backoff.
- Two preferences are stored by the platform shell, not in `settings.json`: `autoUpdateCheck` (default `true`) and `lastUpdateAttempt`. macOS stores them in `UserDefaults`. Windows stores them as per-user registry values, as launch at login already does. The reason is that the core `Settings` struct has `#[serde(deny_unknown_fields)]`. An older build that finds an unknown key renames the whole file to `settings.json.corrupt` and resets every setting. The owner switches between builds, so a new key in `settings.json` would cost the user their configuration. The settings schema stays at version 1.
- The Rust core, the C ABI (`include/telaviva_core.h`) and `api.md` do not change. Each shell reuses its existing update checker and `tv_update_evaluate`, so the request, the headers, the limits and the version comparison stay the same.
- The switch is one row, "Check for updates automatically", and it is the first row of the Updates section of the About page, directly above the status card.
- Turning the switch off stops new background requests and cancels the pending timer, so none is sent until the switch is turned on again. A request already in flight finishes and shows its result. Turning it on arms the timer again.
- Opening About and "Check now" behave as in ADR 0026, whatever the switch says. Opening About still reuses a settled result younger than 6 hours, and "Check now" still waits 30 seconds between presses.
- The result is shown only in the About page. There is no notification, badge or menu item.
- macOS was implemented first, because the owner scoped this change to macOS only. Windows follows these same rules and was implemented on 2026-12-08 (checks 7.1 to 7.6 in the plan `specs/archived/automatic-update-check/spec.md`). Its hand check on Windows 11: Closed by the owner on 2026-12-08; the check was not run by the assistant.

## Alternatives Considered

- A key in the core `settings.json`. Rejected. An older build that reads the file quarantines it and resets every setting, as described above.
- Opt-in, off by default. Rejected. Users would never learn of updates, which is the problem this decision solves.
- Polling every hour. Rejected. It adds wakeups and requests for no gain over a one-shot timer for the due time.
- Automatic download or install. Rejected. It is outside this change, and ADR 0026 rejected it.
- A notification or a badge. Not done. The sibling project Vitalis has neither. A visible signal beyond the About page needs its own decision.

## Consequences

- Privacy, in plain words: while the app runs with the switch on, GitHub can see the client IP address in at most one request every 6 hours. That is at most four requests in any 24 hours, with or without launch at login, because the attempt time is kept across launches. Nothing else is sent. The app cannot avoid sending the IP address, because the connection needs it.
- Consent of existing users: a user who upgrades from 0.1.5 has no stored value, so the check turns on for them. Version 0.1.5 told users that the app contacts GitHub only from the About page. The CHANGELOG entry for this change says so and says where to turn the check off.
- The 30 second throttle of "Check now" counts an automatic attempt too, because an automatic attempt runs through the same shared update checker, which stamps its own in-memory attempt time. That time is separate from the stored `lastUpdateAttempt`.
- A due automatic attempt always sends a request unless one is running or one started less than 30 seconds ago; it does not reuse a result that settled less than 6 hours ago, so the interval between background requests stays 6 hours.
- An available update is seen only after the user opens About. The menu bar and the tray show nothing.
- Nothing new is written to `settings.json`, so an older build still reads the settings of a newer one and opens the file untouched.
- The network rule in AGENTS.md, and the other documents that say the check runs only from About, are updated in the same change.
- Windows (2026-12-08): implemented under the same rules. `RegistryUpdatePreferences` keeps `AutoUpdateCheck` (DWORD, default on) and `LastUpdateAttempt` (QWORD, Unix seconds) under `HKCU\Software\TelaVivaOLED`. `AutoUpdateScheduler` applies the same policy as macOS (6 hours, due at launch, a clock moved back counts as due, one-shot timer, attempt stored before the request), driven by a UI-thread timer in `AppController`. The switch is the first row of the Updates section, directly above the update card, and the "Last checked" line uses `UpdateChecker::lastSettledUnixSeconds`. The statement above that Windows checks only from About is superseded. The Windows hand check of the About page on Windows 11 (visual, Narrator and installed-package checks; the Release build of the Windows solution and `tests.exe` pass): Closed by the owner on 2026-12-08; the check was not run by the assistant.

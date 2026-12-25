# Feature Specification: Stronger absence confirmation and new camera defaults

**Feature Branch**: `feat/absence-confirmation-and-camera-defaults`
**Input**: Owner request in the `/codeadvisor-dev:discover` session of 2026-12-25. Four parts: infrared on by default on Windows, "Keep camera on" off by default, a camera that stays open while the app waits for the person to return, and a stronger check before the app decides that nobody is there.

**Status**: Discovery settled. The owner answered every question on 2026-12-25; see [Decisions](#decisions).

## Context and Understanding

The owner wants the camera closed most of the time, and open only when it matters: while the app confirms an absence and while it waits for the person to come back. The owner also wants fewer false absences, where the screen dims with someone in front of it.

What the code does today, on both platforms unless noted:

| Part | Today | Gap |
|---|---|---|
| Infrared (Windows) | On by default since 0.1.7 ([ADR 0053](../../adr/0053-infrared-presence-detection-on-windows.md)). A settings file without the value also gets "on". The switch shows only when the selected camera has an infrared sensor. | None. Needs only to stay covered by tests. |
| Keep camera on | On by default since 2026-10-22 ([ADR 0003](../../adr/0003-camera-lifecycle-and-display-suspension.md)). | The default must become off. |
| Waiting for the return | With "Keep camera on" off, the camera stays open, **unless "Keep awake while a face is detected" is on**. In that case it opens and closes for every check, about every 0.5 s. | The camera must stay open in both cases. |
| Deciding absence | Two checks without a face. The second comes one return interval after the first, 0.5 s by default ([ADR 0030](../../adr/0030-short-confirmation-wait-after-first-no-face-check.md)). With "Keep camera on" off, the camera closes and reopens between them. | The two checks are so close that one turned head can fail both. ADR 0030 records this risk. |

The return gap applies to the owner's own Windows PC: its saved settings have "Keep camera on" off and "Keep awake" on.

### Decision being reversed

"Keep camera on" became the default because the owner saw that opening the camera for each check could, depending on the camera, hurt detection and cause "low light" events. That was an observation, not a measurement. Turning it off by default brings that exposure back for new installs. Three things reduce it:

- The new confirmation covers a single bad check that finds no face.
- A dark first frame already keeps the camera open for 5 s so the exposure can settle.
- On Windows, infrared does not depend on room light, when the camera has it.

None of these is measured on hardware.

## Feature Description

- **Less camera use by default.** On a new install the camera opens for each scheduled check and closes afterwards. Its light is off most of the time.
- **Fewer false absences.** When a check finds nobody right after someone was there, the camera stays open and the app looks again once per second, up to three times. One face is enough to cancel. The app treats the person as absent only when all three also find nobody.
- **Steady wait for the return.** Once the absence is confirmed, the same camera session continues until a face appears, whatever the other settings are.

## Requirements *(mandatory)*

### Proposed solution

- **US-001**: As a new user, I want the camera closed between checks, so that it is not in use all the time.
- **US-002**: As a user in front of the screen, I want the app to look again before it decides I left, so that a turned head does not dim my display.
- **US-003**: As a user returning to the desk, I want the camera already open, so that the display comes back without waiting for the camera to start.
- **US-004**: As a Windows user with an infrared camera, I want infrared used without having to turn it on.
- **US-005**: As an existing user, I want my saved choices kept after the update.

### Functional Requirements

**Defaults**

- **FR-001**: "Keep camera on" MUST be off on a new install and when the settings file has no value for it, on macOS and Windows.
- **FR-002**: Infrared presence MUST stay on by default on Windows, on a new install and when the settings file has no value for it.
- **FR-003**: A value already saved MUST be kept. (D1)
- **FR-004**: The text under "Keep camera on" MUST describe the choice from the new default: what turning it on improves and what it costs. Today it warns about turning it off. The texts MUST exist in en-US and pt-BR and match on both platforms.

**Confirming an absence**

- **FR-005**: When a check finds no face and the last valid result was a face, the system MUST keep the camera open and make up to three more checks, one per second. The check that started the confirmation is not one of the three.
- **FR-006**: If any of the three checks finds a face, the system MUST stop the confirmation at once, treat the person as present, and return to the normal check interval. The camera then closes, unless "Keep camera on" is on.
- **FR-007**: The system MUST confirm the absence only when all three checks find no face. The dimming follows at once, and the wait before the lock or screensaver starts at that moment.
- **FR-008**: The confirmation MUST replace the current two-check rule for every protected screen, built-in and external, and for color and infrared checks.
- **FR-009**: When there is no earlier presence to lose, the first check without a face MUST count as an absence at once, with no confirmation. This is the case when no valid result exists yet, such as after launch or wake, or when a dark image or a camera failure cleared the last result. (D2)
- **FR-010**: Nothing that reacts to an absence may act while a confirmation is running. This includes releasing "Keep awake" and the presence status shown to the user. (D3)
- **FR-011**: A check with no valid result (too dark, camera busy, camera lost) MUST NOT count as an absence. The existing rules for those cases apply and end the confirmation. An unusable infrared frame keeps its current behavior: a color check decides in its place.
- **FR-012**: The number of checks and the one-second spacing are fixed. No new setting is added.

**Waiting for the return**

- **FR-013**: While a screen is dimmed for an absence, confirmed or immediate (FR-009), and until a face is found, the camera MUST stay open without closing between checks, whatever the values of "Keep camera on" and "Keep awake". (D5)
- **FR-014**: The camera MUST NOT close and reopen between the first check without a face, the confirmation (when there is one) and the wait for the return.
- **FR-015**: One check with a face MUST be enough to end the wait, as today. The interval between return checks keeps its current setting (0.5 s by default).
- **FR-016**: The existing reasons to close the camera keep priority: battery pause, all protected displays asleep, the app's own lock or screensaver in progress, camera errors and exit.

**Normal checks**

- **FR-017**: With "Keep camera on" off, the camera MUST close between normal checks, also when "Keep awake" is on. The confirmation and the wait for the return are the only times it stays open between checks. (D4, D5)

**Both platforms**

- **FR-018**: The behavior MUST be the same on macOS and Windows, except infrared, which exists only on Windows. Automated tests MUST cover it on each platform.
- **FR-019**: The user guide, architecture, API document, changelog and affected ADRs MUST describe the new behavior.

## Success Criteria *(mandatory)*

### Measurable Outcomes

- **SC-001**: On a new install, "Keep camera on" is off on both platforms, and infrared is on for a Windows PC whose camera has it.
- **SC-002**: Updating with a saved value for either setting changes neither.
- **SC-003**: A face in any of the three confirmation checks results in no dimming, no lock, no screensaver and no release of "Keep awake".
- **SC-004**: When a present person leaves, the display dims 3 to 5 s after the first check without a face. Today it takes about 0.5 s.
- **SC-008**: With no earlier presence, the display dims at the first check without a face.
- **SC-005**: From the first check without a face until the return, the camera opens once, for all four combinations of "Keep camera on" and "Keep awake".
- **SC-006**: With "Keep camera on" off and a person present, the camera is closed between checks.
- **SC-007**: On the owner's Windows PC, sitting in front of the screen for a normal work session causes no false dimming. The owner observes this by hand.

## Clarification Needed

None. Every question was answered; see below.

## Decisions

Made by the owner on 2026-12-25.

- **D1 - Installs that already saved "on".** Every saved value is kept, and the new default applies only where there is none. The app saves all settings together, so a saved "on" may only be the old default, and nothing in the file tells the two apart. Those users can turn it off by hand. Rejected: turning it off once for everyone on update.
- **D2 - No earlier presence.** The confirmation runs only when going from present to absent. In every other case the first check without a face is already an absence. Rejected: confirming in every case, which was the recommendation.
- **D3 - "Keep awake" during the confirmation.** It is released only when the absence is confirmed, about 3 s later than today. This replaces the choice recorded in ADR 0040 to release it at the first check without a face.
- **D4 - "Keep awake" and the camera between normal checks.** The camera closes when "Keep camera on" is off, as the code already does. ADR 0040, the user guide, the architecture and the API document say otherwise and must be corrected.
- **D5 - When the camera stays open.** With "Keep camera on" off, the camera stays open between checks only while the app confirms an absence or waits for the return. Reason given by the owner: at checks 0.5 s apart, closing and opening the camera takes longer than the check itself. The same reason applies to the one-second checks of the confirmation.
## Notes

- **Weaker check without earlier presence.** Today every absence takes two checks. With D2, one check is enough after launch, wake, a dark image or a camera failure, so a single bad check there can dim the display with someone in front of it. The camera then stays open, and the next check with a face, about 0.5 s later by default, restores the brightness.
- **Time to dim.** When a present person leaves, the total is one check interval plus about 3 to 5 s: three waits of one second, plus the time to get a frame for each check. The default interval is 10 s; the owner's PC uses 60 s.
- **Camera use while away.** During a long absence the camera and its light stay on until the display sleeps, or until the app's lock or screensaver starts. This is already so today, except in the "Keep awake" case that FR-013 changes.
- **App screensaver.** After the app starts its own screensaver, the camera is suspended until the screensaver ends (ADR 0054). FR-016 keeps this. The continuous wait therefore covers the time before the screensaver starts, not the time under it.
- **Repeated confirmations.** Someone often out of the camera's view while at the desk will trigger the confirmation at many checks. Each one costs up to three more checks and at most about 5 s of open camera.
- **Return interval setting.** It currently also sets the wait before the second no-face check. With this feature it affects only the wait for the return.
- **Decision records affected.** ADR 0002 and ADR 0030 (two-check rule), ADR 0003 (default), ADR 0040 (D3 and D4). ADR 0053 does not change.
- **Existing tests.** Several core tests fix the two-check rule and the "on" default. They describe behavior this feature changes on purpose.
- **Hardware.** Behavior of single-check sessions on different cameras, the camera light and energy use are not measured. No release claim should be made about them without a check.
- **Base branch.** This branch starts from `feat/detection-sensitivity-and-settings-parity` (0.1.9), which is not merged to `main`.

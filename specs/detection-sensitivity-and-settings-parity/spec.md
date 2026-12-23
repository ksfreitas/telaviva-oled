# Feature Specification: Detection confidence setting and Settings parity between macOS and Windows

**Feature Branch**: `feat/detection-sensitivity-and-settings-parity`
**Input**: Owner request in the `/codeadvisor-dev:discover` session of 2026-12-23. Two parts: a slider in Settings > Advanced that sets how sure the detector must be before it counts a face, starting at today's value; and one common structure for the macOS and Windows menus and Settings, including the window size.

## Context and Understanding

### Detection

The detector counts a face when its confidence is 50 % or more. The value is fixed in code and is the same on both platforms (ADR 0042) and for infrared frames (ADR 0053).

On 2026-12-23 the owner's Windows PC kept reporting presence with nobody in front of it. The investigation found:

- Pointing the camera away made the display dim, so the camera and the sampling were working.
- With the owner out of view, 6 of 6 webcam frames contained one false face, always in the same area, with a confidence of 53 % to 62 %. Hiding that area removed the detection in all 6 frames.
- The log could not show any of this. It records no confidence at any level, and the app has no preview.

The right value depends on the room and the camera, so one fixed number cannot suit everyone. ADR 0042 chose 50 % because it is the highest value that still finds all the covered faces in the test set. Raising it for everyone would make detection worse for people who wear a mask.

Effect of the value on the repository's test images, measured with the installed 0.1.8 Windows library on the CPU:

| Minimum confidence | Uncovered faces found | Covered faces found | False faces (images without a face) |
|---|---|---|---|
| 50 % (today) | 10/10 | 19/19 | 1/16 |
| 55 % and 60 % | 10/10 | 18/19 | 1/16 |
| 65 % to 80 % | 10/10 | 17/19 | 1/16 |

The remaining false face scores 99 % (ADR 0042), so no value in this range removes it. The set is small and the figures are indicative.

### Structure

The two shells were built at different times, and their Settings diverged. Differences found by reading the code:

| Area | macOS | Windows |
|---|---|---|
| Pages | 6: General, Protection, Keyboard, Automatic brightness, Advanced, About | 5: the same without Protection |
| Protection, presence checks, keep awake, absence, monitors in protection | Protection page | General page |
| Camera picker and camera status | Advanced | General |
| "Keep camera on" | Advanced, under Camera | Advanced, under Camera, away from the picker |
| Default window size | 900 x 720 pt | 1100 x 800 DIP |
| Minimum window size | 760 x 560 pt | 640 x 480 DIP |
| Sidebar | 240 pt, adjustable from 200 to 320 | 320 DIP |
| Check and return intervals, minimum brightness for presence | Sliders | Number boxes |
| "Act after confirmed absence" | Disabled while presence protection is off | Always enabled |
| "Monitored display" in pt-BR | Monitor monitorado | Tela monitorada |
| About sections | Updates, About (licenses, then site) | Tray note, Updates, Project, Licenses |
| Right-click on the menu bar or tray icon | Opens the same popup as left-click | Opens a menu: Settings, About, Quit |
| Built-in display card in the popup | First | Last |
| Reason under a monitor's name in the popup (asleep, not responding, identical monitors) | Not shown | Shown |
| Camera problem notice in the popup (permission, busy, unavailable) | Status line only | Notice, with a link to the privacy settings when permission is missing |
| Popup footer | Two rows: "TelaViva Settings…" and "Quit TelaViva", with shortcuts | "Settings" button and a power icon |

These differences come from the platform and stay:

- macOS only: Accessibility, Input Monitoring and activity-event permissions; brightness keys and the brightness indicator (ADR 0049 records the owner's decision not to have them on Windows).
- Windows only: the infrared sensor row and the "Keep TelaViva visible" note.
- "MacBook" on macOS, "Laptop" and "Notebook" on Windows.
- System wording ("Ajustes" on macOS, "Configurações" on Windows), system controls, and the keyboard shortcuts shown in the macOS popup.

## Feature Description

**Detection confidence.** Advanced gains a slider for the minimum confidence the detector needs to count a face. It starts at 50 %, so nothing changes until the user moves it. Raising it stops the app from taking an object for a person. The cost is that a covered or partly hidden face may be missed, and the display may then dim, or the absence action may run, while someone is there. Lowering it finds harder faces, at the cost of more false ones, which keep the display lit. The page says both.

The page also shows the confidence of the last check, so the user can leave the camera's view, read the number the room produces, and set the slider above it.

**Parity.** A user who knows the app on one platform finds the same pages, sections, rows and order on the other. Only the platform differences listed above remain, and each is written down in the style guide.

## Requirements *(mandatory)*

### Proposed solution

- **US-001**: As a user whose room contains something the detector takes for a face, I want to raise the minimum confidence, so that the display dims when I leave.
- **US-002**: As a user who wears a mask or often covers their face, I want the default to stay as it is, so that an update does not make the app lose me.
- **US-003**: As a user choosing a value, I want to see what the detector reads now, so that I do not have to guess.
- **US-004**: As a user of both platforms, I want the same pages and rows in the same order, so that I find a setting in the same place.
- **US-005**: As the owner, I want the allowed platform differences written down, so that the two apps do not drift apart again.

### Functional Requirements

Detection:

- **FR-001**: Settings > Advanced MUST have a slider for the minimum detection confidence, next to the camera settings, on macOS and Windows.
- **FR-002**: The default MUST be 50 %. New installs and settings files without the value MUST behave exactly as today.
- **FR-003**: The slider MUST cover 30 % to 90 % in steps of 5.
- **FR-004**: A change MUST apply from the next camera check, without restarting the app or reopening the camera, and MUST persist.
- **FR-005**: The value MUST apply to every use of presence: dimming, keep awake and the absence action.
- **FR-006**: On Windows the same value MUST apply to color and infrared frames.
- **FR-007**: The row MUST show the current value and explain the trade-off. It MUST offer a way back to the default.
- **FR-008**: Advanced MUST show the highest face confidence of the last check, including when it is below the chosen minimum. The number MUST NOT be stored or sent anywhere.
- **FR-009**: Values outside the range in a settings file MUST be brought into the range without discarding the user's other settings.
- **FR-010**: The startup check of the inference device MUST NOT depend on the user's value, so a high value cannot make a working device look broken.
- **FR-011**: The setting's name MUST NOT be confusable with the existing "Check presence only above brightness".

Structure:

- **FR-012**: Both platforms MUST have the same Settings pages, in the same order: General, Protection, Keyboard, Automatic brightness, Advanced, About. This is the layout macOS has today; Windows gains the Protection page.
- **FR-013**: Within each page, both platforms MUST have the same sections and rows in the same order, except for the platform differences listed above.
- **FR-014**: The camera picker, camera status, "Keep camera on", the infrared row (Windows) and the detection confidence MUST be together in the Camera section of Advanced.
- **FR-015**: Both Settings windows MUST open at 1100 x 800, limited to the usable area of the screen, with a minimum of 760 x 560 (points on macOS, DIP on Windows).
- **FR-016**: Equivalent rows MUST use the same type of control, range, step and enabling rule. The check interval, the return interval and the minimum brightness for presence MUST be number fields on both.
- **FR-017**: Equivalent rows MUST use the same en-US and pt-BR text, except for the platform terms listed above.
- **FR-018**: The popup and the icon's right-click menu MUST have the same content and order on both platforms. macOS MUST gain the right-click menu (Settings, About, Quit), the reason under a monitor's name and the camera problem notice. Windows MUST list the built-in display first.
- **FR-019**: Moving a row MUST NOT change its saved value.
- **FR-020**: The style guide MUST describe the common structure and list every allowed platform difference. The user guide MUST describe the new setting and the new places.

## Success Criteria *(mandatory)*

### Measurable Outcomes

- **SC-001**: In the owner's room, with the slider above the confidence shown for the empty room, the display starts to dim within 25 seconds of the owner leaving, in 5 of 5 attempts, and does not come back until they return.
- **SC-002**: At the default value, the results on the repository's test images are the same as before the change, on both platforms.
- **SC-003**: At 70 %, all 10 uncovered test faces are still found.
- **SC-004**: A change of the slider takes effect within one check interval.
- **SC-005**: A side-by-side checklist of pages, sections, rows and order shows no difference between the platforms other than those listed in the style guide.
- **SC-006**: The Settings windows open at the same logical size on both platforms, on a screen large enough for it, and never larger than the usable area of a smaller screen.
- **SC-007**: Updating from 0.1.8 keeps every saved setting.

## Clarification Needed

None open. The owner answered every question on 2026-12-23:

1. **Reference layout:** the six pages macOS has today, on both platforms.
2. **Window size:** 1100 x 800 by default, limited to the usable area of the screen, and 760 x 560 at minimum, on both.
3. **Slider range:** 30 % to 90 % in steps of 5, default 50 %. The owner chose this over the recommended 50 % to 90 %.
4. **Confidence of the last check:** shown next to the slider, not stored or sent.
5. **Check interval, return interval and minimum brightness:** number fields on both.
6. **Popup and right-click menu:** included in the parity work.
## Notes

- **Reverses a recorded decision.** ADR 0042 says the threshold is not a user setting. The archived design (`specs/archived/masked-face-detection-and-lock-on-absence/architecture.md`) gives the reason: users could pick a value nobody measured. The design needs a new ADR that amends 0042 and 0053. The steps of 5 match the benchmark grid, which keeps every choice measurable.
- **Values below 50 %.** On the test set they find no more covered faces than 50 % (19/19 already) and give more false faces: 3/16 at 35 % and 4/16 at 30 % (`specs/archived/masked-face-detection-and-lock-on-absence/validation/model-decision.md`). A false face keeps the display lit, so the help text must say that low values can stop the protection from working.
- **What the shells receive today.** The inference library compares the confidence itself, and returns 0 when the best score is under 50 %. The shells use only the status. FR-008 therefore needs information that is not available today. How to provide it belongs to `/codeadvisor-dev:design`, within the additive ABI rule in `api.md`.
- **Downgrade.** Older builds reject unknown settings keys and reset the file to defaults. This is the documented behavior (`api.md`), and it applies to a new key here too.
- **The default does not fix the owner's case.** The owner's PC keeps seeing the false face until the slider is raised. The captured frames suggest 65 % or 70 %. They were taken at 640 x 480, and the app may use another resolution, so the exact numbers can differ.
- **Limit of the approach.** An object the detector scores near 100 % cannot be excluded with this slider. Ignoring an area of the image would solve that and is out of scope.
- **Testing.** Settings: default, range, missing key, out-of-range value. Detector: values on both sides of the minimum, for color and infrared. UI: the parity checklist on both platforms. Hardware: SC-001 on the owner's PC. The macOS UI cannot be built or checked on the Windows PC, so it needs a Mac or CI, plus a manual check.
- **Privacy.** The frames used in the investigation are not in the repository and must not be added as test images.
- **Size.** The two parts are independent. The plan can deliver the slider first and the parity work after it.

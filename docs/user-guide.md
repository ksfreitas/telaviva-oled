# TelaViva OLED user guide

This guide describes how each feature of TelaViva OLED behaves on macOS and Windows. For an overview, installation and build instructions, see the [README](../README.md).

- [The popup or flyout](#the-popup-or-flyout)
- [Settings](#settings)
- [Presence protection](#presence-protection)
- [Lock the screen after confirmed absence](#lock-the-screen-after-confirmed-absence)
- [Keep awake while present](#keep-awake-while-present)
- [Screensaver protection](#screensaver-protection)
- [Laptop screen protection](#laptop-screen-protection)
- [Following the laptop brightness](#following-the-laptop-brightness)
- [Home Assistant sensors](#home-assistant-sensors)
- [Keyboard and hardware keys](#keyboard-and-hardware-keys)
- [Inference device](#inference-device)
- [Windows specifics](#windows-specifics)
- [Limits and compatibility](#limits-and-compatibility)
- [Diagnostic logs](#diagnostic-logs)
- [Privacy](#privacy)

## The popup or flyout

Click the menu bar icon (macOS) or the tray icon (Windows) to open it. A right-click on the icon (also Control-click on macOS) opens a menu with Settings, About TelaViva OLED and Quit.

The built-in screen of a laptop is listed first. Under a monitor's name, the popup says why its controls cannot be used: identical monitors that cannot be told apart, a display that is asleep, controls that are not supported, or a monitor that is not responding. A camera problem (missing permission, busy, unavailable or error) is shown near the top, with a button that opens the camera privacy settings when permission is missing.

The popup opens and closes with a short transition: the system popover animation on macOS, and a fade on Windows. With Reduce Motion on (macOS) or Animation effects off (Windows), it appears and disappears at once.

- Each detected external monitor has a card with an independent brightness slider and speaker volume slider. A control the monitor does not support is shown as unavailable. On macOS and Windows, a laptop's built-in screen has a card too, with a brightness slider and no volume slider. See [Laptop screen protection](#laptop-screen-protection).
- The popup fits one to three monitors and scrolls beyond three.
- On macOS, the brightness and volume sliders have a sun and a speaker icon. **Protect** has a shield icon and a mini switch, and **Protection brightness** is a thin slider with a caption above it. Hover over a slider for its explanation in the selected language, and screen readers expose the control names and explanatory help.
- On Windows, the sun, speaker and shield icons identify brightness, speaker volume and **Protection brightness**. Hover over an icon for an explanation in the selected language. Screen readers expose the control names and explanatory help on the sliders. On Windows, the per-monitor **Protection brightness** slider is only in the flyout; Settings does not list it.
- On macOS, each monitor card has a **Protect** switch, shown while presence or screensaver protection is on, that includes or excludes the monitor from OLED protection (on by default). The laptop's built-in screen card has one too. The same switches are listed on the Protection page of Settings.
- On Windows, each monitor has a switch that includes it in or excludes it from OLED protection (on by default). The same switches are listed in Settings. A laptop's built-in screen has one too.
- While presence or screensaver protection is on, each protected monitor also has a **Protection brightness** slider, from 1% to 50%. The same level applies to presence and to the screensaver, and it does not depend on the monitor's current brightness. Protection never raises a screen above its current brightness.
- On macOS, the popup header shows the camera status on a line, as `Camera: <status>` (for example `Camera: face detected`). Its dot is cyan only while a face is detected and orange in low light, and the status is always written out as text. In low light, a banner under the header says that the camera cannot see enough to confirm presence and that protection waits for the light to return. On Windows the flyout header shows the camera status, as `Camera: <status>`. Its dot is cyan while a face is detected and amber in low light; in low light, a banner says that the camera cannot see enough to confirm presence and that protection waits for the light to return. The menu bar icon (macOS) or the tray icon (Windows) shows:
  - a filled dot when a face is detected;
  - no dot when no face is detected, or when presence is off, suspended or unavailable;
  - a dot outline when light is insufficient;
  - with a **Sensor** or **Camera and sensor** presence source, the presence that the core reports (the sensor's, or either detector's in **Camera and sensor** mode), with the same dot rules except that the outline never shows.
- **About TelaViva OLED** is the **About** page of Settings, and also an item of the icon's right-click menu. It shows the installed version, the project's GitHub page and whether a newer release is available. **Check for updates** asks GitHub again. The app only informs you; it never downloads or installs an update. On macOS and Windows, the app also checks by itself, at launch if a check is due and then at most once every 6 hours while it runs. This is on by default, and the **Check for updates automatically** switch, the first row of the **Updates** section, turns it off; the choice is kept across restarts. Opening About and **Check for updates** still check, whatever the switch says. The result is shown only in About, with no notification or menu item. On macOS, the **Updates** section shows the status, a **Last checked** line once a check has finished, **Check for updates**, and **Open release page** when an update exists. The **Project** section has **Project site**, which opens the project page with **Open**. The **Licenses** section has **Licenses…**, which opens a sheet inside the app with the bundled license notices and a find bar, with no network request. On Windows, the About page opens with an identity card: the application icon, name, version and copyright line. A note, **Keep TelaViva visible**, explains that Windows 11 can hide new tray icons; its **Open taskbar settings** button opens the taskbar settings. The **Updates** section shows the status with a status dot, a **Last checked** line once a check has finished, and **Check for updates**. The **Project** section has the project site with an **Open** button. The **Licenses** section has a **Third-party components** row that opens a dialog inside the app with the license notices read from the `licenses` folder next to `TelaViva.exe`, with a find box and no network request.

## Settings

Settings has the same seven pages on macOS and Windows, in this order: General, Protection, Keyboard, Automatic brightness, Sensors, Advanced and About. The window opens at 1100 by 800 (points on macOS, pixels at 100 % scaling on Windows) and stops at a minimum of 760 by 560. On a smaller macOS screen it opens at the size of the usable area. On macOS the sidebar can be dragged between 200 and 320 points wide, 240 by default.

- **Language:** English (US) or Portuguese (Brazil).
- **Camera** (**Advanced** page): the app remembers the cameras you select, up to eight, most recent first, and uses the first one that is connected, so reconnecting a camera or plugging in a preferred one is picked up without changing settings. When none is connected, it falls back to the system default camera. On Windows, the infrared sensor of a camera never appears as its own entry in the camera list. It is used automatically with the camera it belongs to; see [Camera use](#camera-use) for the **Use the infrared sensor** switch.
- **Monitored display:** the display whose brightness decides whether the camera runs. See [Laptop screen protection](#laptop-screen-protection).
- **Sampling intervals:** the presence sampling interval defaults to 10 seconds (5 to 300 seconds). While dimmed, return checks default to 0.5 seconds (0.25 to 5 seconds). Values you have already saved are not changed.
- **Battery behavior:** presence checking pauses on battery by default.
- **Keep awake while present** (Protection page): off by default. Keeps monitoring active, including on battery and below brightness thresholds, independently of brightness protection. See [Keep awake while present](#keep-awake-while-present).
- **Check presence only above brightness:** the presence brightness threshold, a number field from 1 to 90%, 20% by default. Each display keeps its own value. When you upgrade, a stored 0% is raised to 1%, and your other settings are kept. See [Laptop screen protection](#laptop-screen-protection).
- **Absence** (macOS and Windows): off by default, and it needs presence protection on. Turn on **Act after confirmed absence** and choose the **Action**, either **Lock the screen** or **Show the screensaver**. After the display has been dimmed for absence, the app waits the **Wait before acting** time (1 to 300 seconds, 5 by default), checks again, and then, only if it still sees nobody and the camera image has enough light, locks the session or starts the screensaver, whichever you chose. With a sensor source, the sensor's confirmed absence replaces that camera check and the light rule (see [Presence from a sensor](#presence-from-a-sensor)). It never unlocks the session or wakes the computer. See [Lock the screen after confirmed absence](#lock-the-screen-after-confirmed-absence).
- **Launch at login:** off by default.
- **Hardware-key steps:** see [Keyboard and hardware keys](#keyboard-and-hardware-keys).
- **Sensors** (page): the Home Assistant server and the sensors that can set brightness or presence. Off by default. See [Home Assistant sensors](#home-assistant-sensors).
- **Inference device** (Advanced page): where face detection runs. See [Inference device](#inference-device).
- **Keep camera on** (Advanced page): off by default. With it on, the camera stays open between checks. Turn it on if your camera often reports insufficient light with one-frame checks; the camera light then stays on between checks, and camera use is higher. Whether it helps depends on the camera. See [Presence protection](#presence-protection).
- **Use the infrared sensor** (Advanced page on Windows): on by default, and shown only for cameras that have an infrared sensor. See [Camera use](#camera-use).
- **Minimum face confidence** (Advanced page): 30% to 90%, 50% by default. See [Minimum face confidence](#minimum-face-confidence).

## Keep awake while present

In **Settings > Protection**, enable **Keep awake while a face is detected** (**Manter ativo enquanto um rosto for detectado** in Portuguese). This is separate from presence-based brightness protection. It keeps presence monitoring active on battery, at low display brightness and without an external monitor. It does not keep the camera open between scheduled checks: with **Keep camera on** off, the camera closes between them, and stays open only during an absence confirmation and while a screen is dimmed for absence (see [Presence protection](#presence-protection)). It does not change those saved preferences. Camera use and battery consumption can increase.

While a face is detected, TelaViva makes temporary requests to keep the display and computer awake and reports activity (macOS) or sends a zero-displacement mouse move each second (Windows) to postpone automatic screensaver and locking. The requests are released only when the absence is confirmed: after a face, that is the first check without a face plus three more checks one second apart (see [Presence protection](#presence-protection)); when no face was seen before, the first check without a face confirms the absence at once. Darkness, permission denial, camera failure and expired presence evidence also release them. A silent capture stall is bounded by the configured sampling interval plus 15 seconds. Detection occurs at the configured sampling interval, so leaving is not detected instantly.

With a sensor source, these requests follow the presence verdict (see [Presence from a sensor](#presence-from-a-sensor)) instead of the camera. They are held while the verdict is present, or while an absence waits after a present, and the camera light does not apply. TelaViva renews them every 10 seconds on its own. Silence alone does not release them, so a sensor that last reported presence keeps the computer awake until the verdict changes, the sensor goes offline or reports an unreadable value, or the server connection drops.

Releasing the requests allows the operating system to follow its existing timeouts. Keep awake never locks the screen or puts the computer to sleep, does not change saved OS settings, and does not promise that a full new idle interval starts when you leave. The only feature that locks the screen is the optional [lock after confirmed absence](#lock-the-screen-after-confirmed-absence), and it does so only when you enable it. Disabling the option restores the ordinary monitoring rules and keeps your saved battery, brightness and camera preferences.

Manual lock, sleep, screensaver activation, display-off and lid actions take precedence. TelaViva never unlocks a session or wakes a sleeping computer when a face returns. Monitoring resumes when the session is usable again and requires a fresh positive detection. Actual system sleep and unavailable camera access prevent detection even with this option enabled.

macOS activity posting may require permission; use the permission action shown in Settings when needed. Denied permission is shown as unavailable rather than silently changing security settings. Mandatory security policy takes precedence. Native request success is not proof that every OS lock mechanism is suppressed.

On Windows, no permission prompt is shown. A status line reports whether the option is off, waiting for a fresh face detection, in use, paused while the session or screen is unavailable, unable to keep the computer awake, or blocked by Windows. While a fresh detection is valid, TelaViva sends no keys, clicks or cursor movement; it sends only a zero-displacement mouse move per second. Each pulse is skipped when the session is locked, the secure desktop (for example a UAC prompt) is active, the display is off, the system is suspending or a screen saver is active. Local camera monitoring continues while only the screen saver or display state blocks pulses, and pauses when the session is locked or inactive or the system is suspended. If Windows is set to block synthetic input from resetting idle timers, the status reports that block instead of pulsing. Windows policies, manual lock, sleep and screen saver still take precedence, and a successful input call does not prove that every lock mechanism honors it.

## Presence protection

Presence protection is off until you enable it, and enabling it requests camera access. It detects any face locally. It does not identify people, enroll faces, save webcam images or send frames to a service. On macOS and Windows, a face behind a mask, or with a hand or tissue over the mouth and nose, is also recognised. A hand-sized round or hairy object can rarely be mistaken for a face, which only leaves the screen lit. Both platforms use the RetinaFace MobileNet0.25 model (see [ADR 0042](../adr/0042-occlusion-robust-face-detection.md)).

On Windows, when the camera chosen for presence also has an infrared sensor, as many Windows Hello cameras do, and **Use the infrared sensor** is on, presence is read from the infrared sensor, day and night. The color sensor is the fallback: it is used when infrared is off, missing, or in one of the failure states listed under [Camera use](#camera-use). Infrared changes only how presence is read. A present or absent result from infrared has the same effects as one from color, including the lock after confirmed absence when that option is on. Cameras without an infrared sensor, and macOS, read presence from the color sensor only.

### How it works

**Protection brightness** is the dimmed target (1–50%), not the camera activation threshold. The separate **Check presence only above brightness** setting controls ordinary camera gating; **Keep awake while a face is detected** keeps local monitoring active independently of that brightness gate.

- A confirmed absence dims the monitor, and a returning face clears the presence reason and restores the brightness. After a face, the absence is confirmed only when the first check without a face and the three checks after it all find nobody. A face at any of them cancels the confirmation at once: nothing dims, locks or starts a screensaver, and Keep awake is not released.
- With no earlier face, the first check without a face counts at once and dims the monitor. This is the case right after the app starts, after the screen wakes, after low light, after a camera failure or after the camera changes. Saving settings and connecting a monitor keep the earlier face. A pause forgets it: presence checking pauses on battery, when all the displays the app protects are asleep, and when the computer is locked. While **Keep awake** is checking presence, battery and display sleep do not pause those checks, so the earlier face is kept.
- Checks run at the sampling interval. While a monitor is dimmed, return checks run faster.
- During a confirmation the checks run one second apart, not at the sampling interval, so the monitor dims about one sampling interval plus 3 to 5 seconds after you leave. The return interval no longer sets this wait. An insufficient-light or unavailable result ends the confirmation and clears the earlier face, so the next check without a face counts at once.
- From the first check without a face, the camera stays open between checks while the absence is being confirmed and then while a screen stays dimmed for absence, whatever **Keep camera on** and **Keep awake** say. Return checks run at the return interval. A face ends the confirmation or the wait, and the camera closes again unless **Keep camera on** is on. When the confirmed absence has nothing to dim (for example, only **Keep awake** is on, or the screen is below the brightness threshold), the camera goes back to opening for each check.
- If the camera stops delivering images, its status shows "no image" (on Windows, `Camera: no image` in the footer). The app retries the camera by itself after 30 seconds, then after 1 minute, then every 5 minutes for as long as it keeps failing, and presence protection resumes as soon as the camera answers, without restarting the app. A camera that is not connected ("unavailable") is retried the same way. "permission required" and "error" are not retried, because they need your action. "No image" does not mean that another app is using the camera: a stalled USB camera can cause it.

### Camera use

With **Keep camera on** turned off (the default), normal presence checks use one-frame sessions: the camera opens for each check and closes afterwards. When it is turned on (in Settings > Advanced), capture is retained between checks without increasing the inference frequency.

With **Keep awake while present** off, capture stops when:

- presence protection is disabled;
- battery suspension applies;
- no protected display that the app can read and dim remains;
- every eligible display is asleep and none is dimmed by presence;
- the gate display is at or below its brightness threshold and no display is dimmed by presence (20% by default; the control goes down to 1%);
- the camera reports "no image" or "unavailable", until its next automatic retry (see [How it works](#how-it-works));
- the app exits.

The gate display is the monitored display, or the next awake display when the monitored one sleeps. A display that presence has dimmed keeps the camera running, so that its return is detected.

With the laptop lid closed, the built-in camera is not used. See [Laptop screen protection](#laptop-screen-protection).

On Windows, a camera with an infrared sensor shows the **Use the infrared sensor** switch in **Settings > Advanced**, under the camera picker. The switch appears only for cameras that have an infrared sensor, and only after the camera has been checked once with presence protection on, because the app learns that the camera has an infrared sensor when it takes a sample. It is on by default. Turning it off makes presence read the color sensor only, as before. The infrared sensor is paired with the color camera of the same device, so it is not listed as a separate camera in the picker, the history or the default fallback.

Below the switch, a status line says in plain words what the infrared sensor is doing. Color is used for presence only in the failure states below, until the retry.

- **In use:** presence reads the infrared sensor.
- **Ready:** the infrared sensor is known and will be used for the next check. Color is not used in this state.
- **Unusable images:** the infrared frames are black, saturated or not delivered, for example while the illuminator is off. They count as unknown, never as absence.
- **Blocked by privacy settings:** Windows privacy settings do not allow TelaViva OLED to use the infrared sensor.
- **In use or reserved by Windows Hello:** another app is using the infrared sensor, or Windows Hello has reserved it, for example on a laptop with Enhanced Sign-in Security.
- **Not supported:** the infrared sensor does not offer a format the app can read.
- **Error:** the infrared sensor could not be opened for another reason.

After a problem, the app tries the infrared sensor again later, with waits that grow up to 10 minutes. A wait ends early when you save a setting that changes the infrared switch or the camera, when the camera changes, or when presence resumes; unrelated events (power, display, brightness) do not end it. When the infrared sensor produced the current present or absent result, the camera status carries the suffix **(infrared)**: the Windows footer then reads `Camera: functioning (infrared)`, for a face or for an empty scene.

The infrared sensor has its own illuminator, which can glow, so you may see light from the camera, especially in a dark room. TelaViva OLED does not switch the illuminator on or off itself. If you do not want the glow, turn the switch off.

With **Keep camera on** turned on, the infrared sensor stays open between checks, as the color camera does, so its illuminator may stay lit between checks. With **Keep camera on** turned off (the default), each check uses a one-frame session for the infrared sensor, as it does for color, and the sensor stays open only during an absence confirmation and while the app waits for the return.

### Minimum face confidence

The detector gives each image a score: how sure it is that there is a face. **Minimum face confidence**, in **Settings > Advanced > Camera**, is the score a face must reach to count. The default is 50%, and the range is 30% to 90% in steps of 5. **Use default (50%)** restores it.

Change it when detection is wrong in your room:

- **The app sees someone when nobody is there**, so the displays never dim: an object can be taken for a face. Raise the value.
- **The app misses you**, for example with a covered or badly lit face: lower the value. A low value can take objects for a face and keep the screen lit.

**Last check** shows the score of the last image, rounded down. To test the room, turn on presence protection, step out of the camera's view where you can still read the number, and wait for a new check (every 10 seconds by default). If a number stays there with nobody in view, choose a value above it. There is no reading while the camera is off. A change applies from the next check and does not restart the camera.

### Low light

Insufficient light suspends face detection instead of counting as absence. Recovery waits 10 seconds, keeps capture running for five seconds to allow exposure adjustment, then checks a fresh frame. Two usable-light checks are required before face detection resumes. With **Keep camera on** turned off, which is the default, each check uses a one-frame session, and one-frame sessions are more likely to see a dark frame while the camera adjusts its exposure, depending on the camera. When **Keep camera on** is off and a single check finds the image too dark, the camera stays open for five more seconds so the exposure can settle before it reports low light; this now also happens with **Keep awake** on. Only a camera that has just opened gets this wait. If your camera often reports insufficient light, turn **Keep camera on** on: the camera then stays open between checks, so its light stays on and camera use is higher.

On Windows, while the camera's infrared sensor is in use, darkness alone does not suspend presence, so the wait above does not apply to infrared frames. If an infrared frame is unusable, presence reads the color sensor for that check, and the rules above apply only when the color frame is also too dark. On color, on cameras without an infrared sensor, with **Use the infrared sensor** off, and on macOS, the rules above are unchanged.

### Combined reasons and sleep

- Protection reasons are combined. Restoration checks the current brightness before changing it, so external adjustments can be preserved.
- Display sleep follows the operating system's reported state. A monitor that is manually powered off may remain logically awake, depending on its connection.
- When monitors have mixed sleep states, monitoring continues for the awake eligible monitors and hardware writes to sleeping targets are withheld.
- After wake, protection writes use fresh brightness readback and ownership checks.
- If a monitor that protection has dimmed is disconnected and found again after sleep, under the same monitor ID at the dimmed level, protection restores the brightness it had before the dim. If it comes back at another level, that level is kept. If it comes back under another monitor ID, the earlier brightness is not restored. If you are still away, the monitor dims again after the usual absence confirmation (see [How it works](#how-it-works)). This memory lasts only while the app runs, so quitting before the monitor returns loses it.

## Lock the screen after confirmed absence

This option is available on macOS and on Windows. It is off by default and needs [presence protection](#presence-protection) on. Turn on **Act after confirmed absence** in Settings, and choose the **Action**: **Lock the screen** (the default) or **Show the screensaver**. Then set the **Wait before acting** time (1 to 300 seconds, 5 seconds by default). Both actions share that wait. The switch is in the **Absence** section of the **Protection** page, and it can be turned on only while presence protection is on.

- After the display has been dimmed for absence (once the absence is confirmed, see [How it works](#how-it-works)), the app waits the set time, checks the camera again, and acts only if it still sees nobody and the camera image has enough light. With a sensor source, the check is the sensor's confirmed absence instead, and the light rule does not apply.
- **Lock the screen:** on macOS, the app locks the session through a macOS system function. On Windows, it calls the `LockWorkStation` function. It never unlocks the session and never wakes the computer. On macOS it does not change any macOS setting.
- **Show the screensaver:** the screensaver is the one set in the operating system; the app only starts it and does not lock the session. On Windows, if no screensaver is set, the blank screensaver that ships with Windows is used.
- Whether the screensaver asks for a password follows the system setting: **On resume, display logon screen** on Windows, and **Require password after screen saver begins** on macOS. The app never unlocks the session.
- Before the screensaver starts, the app waits for the dim to be applied to your monitors, for up to 10 seconds beyond the wait, and then starts the screensaver even if a monitor ignores the command.
- While the screensaver runs, the brightness stays reduced and the camera is paused. When the screensaver ends, the camera resumes, and the brightness is restored when you are detected. A screensaver that you or the system started does not turn the camera off.
- With the camera as the only source, if the light is too low at any point, the app does not lock or start the screensaver. The display stays dimmed or returns to normal, as it does today. In a dark room, dimming the monitor can itself make the camera image too dark, so the action may never happen there. This is intended.
- While the session is locked, the camera is paused. It resumes about a second after you unlock, and the first face restores the brightness.
- On macOS, the lock relies on a macOS system function that Apple may change in a future release. If it stops working, the app does not lock and keeps the display dimmed, and the [diagnostic log](#diagnostic-logs) records it. On Windows, the lock is confirmed by the session-lock event within 3 seconds; a failed lock keeps the screen dimmed.
- A face the camera cannot see counts as absence, for example when you look away. If you sit partly out of frame, you may prefer to keep this option off.

## Screensaver protection

Screensaver protection is optional. Enable it, and each protected screen dims to its **Protection brightness** when the screensaver starts. Set the level for each monitor in the popup, from 1% to 50% (1% by default). The same level applies to presence. The strongest active reduction applies, and brightness is restored only after every applicable protection reason clears. Screensaver protection is independent of presence protection. The laptop screen is included when it is protected; see [Laptop screen protection](#laptop-screen-protection).

## Laptop screen protection

This section applies to macOS and Windows. On macOS, the built-in screen of a MacBook is called the **MacBook screen**. On Windows, it is called **Laptop** (**Notebook** in Portuguese). The built-in screen takes part in the brightness controls and in OLED protection in the same way as an external monitor. This section calls it the laptop screen.

### Controls

- The laptop screen is listed in the popup and in **Settings > Protection** as **MacBook screen** on macOS and **Laptop** on Windows. It has a protection switch, a brightness slider and a **Protection brightness** slider. It has no volume control. On Windows, Settings lists the Laptop only with its protection switch and the automatic brightness option; its sliders are in the flyout.
- The protection switch is on by default. Turn it off to exclude the screen from protection.
- The brightness slider is locked while protection holds the screen dimmed and while the screen is unavailable. The brightness keys keep their normal macOS or Windows behavior.
- The screen is listed only while it is available and adjustable. With the lid closed, it is hidden from the popup and from the Settings protection list, and it reappears when the lid opens. On Windows, a computer without a built-in panel that the app can adjust does not list it.

### Protection

- With the switch on, the screen dims when no face is detected, after the same absence confirmation as external monitors, and when the screensaver starts. It is restored when the face returns or the screensaver stops.
- The app restores the screen when it quits. If a restore fails, the app tries again on the next state change, when the screen becomes available again, and at the next launch.
- **Protection brightness** is a fixed level for each screen, from 1% to 50%. The default is 1%. The same level applies to presence and to the screensaver.
- Protection never raises a screen above its current brightness. A screen that is already darker than the level keeps its brightness. The slider is not limited by the current brightness.
- The **Protection brightness** slider is shown while presence or screensaver protection is on and the screen is protected.
- Calibration is refused while protection holds the screen. See [Following the laptop brightness](#following-the-laptop-brightness).

### Automatic brightness option

- **Turn off the system's automatic brightness while this screen is protected** is off by default. On macOS it changes the setting **Automatically adjust brightness**. On Windows it changes **Change brightness automatically when lighting changes** in the active power plan, for both AC and DC power. Either way, it is not the **Automatic brightness** page of this app. It is available only while the screen's protection switch is on.
- When the option is on, the app turns the system setting off before it dims the laptop screen. It does this only when protection dims the laptop screen, not when only external monitors are dimmed. With the option off, protection never reads or changes the setting.
- When protection ends, the app turns the setting back on, unless you turned it on during protection. That change is kept.
- If the app quits or crashes while the screen is dimmed, the next launch restores the screen brightness and, if the app had turned the setting off, the setting.
- If the system does not let the app read or change the setting, the screen is still dimmed, a diagnostic is logged and a notice is shown. The app does not restore a setting it did not change.
- On macOS, the option uses private interfaces. See [Limits and compatibility](#limits-and-compatibility).

### Monitored display and camera

- **Monitored display**, in **Settings > Protection**, chooses the display whose brightness decides whether the camera runs. The default is **Automatic**, which on macOS picks the main external display, then the other external displays, then this Mac. On Windows, it picks the main external display, otherwise the laptop screen. You can also choose a specific display.
- The app remembers your choices by priority, most recent first, up to eight, like the camera choice. If the chosen display is not connected, the next remembered display that is connected is used, and then Automatic.
- The camera follows the gate display, which is the monitored display or, when the monitored display sleeps, the next awake display. The camera runs while the gate display is above its threshold, or while any display is dimmed by presence. Absence still dims every protected screen, including the laptop screen.
- **Check presence only above brightness** is saved for each display, from 1% to 90%. The field edits the monitored display's value, or the global value when no display resolves. It is editable while presence protection is on. A display without its own value uses the global value, 20% by default. The camera stays off while the gate display is at or below its threshold and no display is dimmed by presence. At the 1% minimum, a display reading 0% or 1% still keeps the camera off.
- With the lid closed, the built-in camera is not used. It behaves as if it were disconnected, and your camera choice is kept. The built-in camera is used again when the lid opens.

## Following the laptop brightness

On a laptop whose built-in display has adjustable brightness, **Settings > Automatic brightness** can link calibrated external monitors to the built-in display, including its automatic brightness driven by the ambient light sensor. The built-in display is the MacBook on macOS and the Laptop on Windows (Notebook in Portuguese).

### Calibration

- Each monitor has calibration points that you add and remove. At least two are needed for the monitor to follow.
- A point can be any whole percentage of the monitor's brightness from 1 to 100%, up to 32 per monitor. Points are kept in ascending order automatically.
- Adding a point, or choosing **Calibrate** on a saved point, opens a dialog with a slider for the laptop screen and two buttons. **Done** saves the point at the slider value and closes the dialog; **Cancel** (or Escape) closes it without saving. **Done** is available once the monitor has reached the point's brightness.
- Choosing a point sets the monitor to that brightness and shows a slider for the laptop screen, so you can match the two screens by eye.
- Removing points until fewer than two remain stops following, and the monitor shows as not calibrated. Existing points are kept and listed.
- Calibrations made by earlier development builds must be redone.
- Calibration cannot be performed while the laptop screen is off or the lid is closed: the calibration controls stay hidden, and a calibration in progress stops and restores the earlier brightness. Calibration is also refused while protection holds the laptop screen dimmed. On macOS the app asks you to try again in a moment; on Windows it says that calibration can be done when protection ends.
- While calibrating, the app turns the system's automatic brightness off. It restores the earlier brightness and setting when you finish, cancel, close Settings or quit. Calibration and the [automatic brightness option](#automatic-brightness-option) share one owner of that setting, so it is restored only when the last of them ends. If the app was interrupted, it recovers the setting at the next launch. If the external monitor is not connected then, its brightness is restored when the monitor appears, for up to 90 seconds.

### Following

- Only monitors with supported DDC brightness and a complete calibration (at least two points) follow the laptop. Other monitors keep manual control.
- For a following monitor, the popup shows only the volume slider (and the protection brightness), and the brightness keys control the laptop screen.
- Following pauses while the lid is closed or the built-in screen is off. During the pause the popup shows the brightness slider again, and the monitors keep their last brightness. On macOS, the brightness keys (with keyboard routing enabled) control the external monitor again. Windows does not route brightness keys, so they keep their normal Windows behavior.
- Following also pauses while protection dims the laptop screen. The dimmed level is never used as a follow input, so the monitors keep their brightness. Following resumes with a fresh reading after the laptop screen is restored.
- When the lid opens or the screen turns on, following resumes by itself and sets each calibrated monitor to the current laptop level, replacing any manual change made during the pause.
- Calibration is saved per monitor ID, kept for disconnected monitors and reused when the same monitor ID returns. The protection switch, the presence threshold, the protection brightness and the monitored-display choice follow the monitor ID too. On macOS the ID does not depend on the port, so a calibration follows the monitor across ports, docks, lock and wake.
- On a computer without a built-in display with adjustable brightness, such as a desktop or a Mac mini, the switch stays disabled and explains why.

### Platform notes

- **macOS:** this feature reads and sets the built-in brightness through undocumented macOS interfaces ([ADR 0007](../adr/0007-private-display-apis-for-built-in-brightness.md)), so it is not suitable for Mac App Store distribution and may stop working after a macOS update.
- **Windows:** calibration turns Windows adaptive brightness off and restores it afterwards, including at the next launch after a crash.

## Home Assistant sensors

A Home Assistant sensor is an optional source for [automatic brightness](#following-the-laptop-brightness) and for [presence protection](#presence-protection). A numeric sensor, such as a light sensor, can set the brightness of external monitors. A yes-or-no sensor, such as an occupancy, motion or presence sensor, can report presence, alone or together with the camera. The feature is off by default. It needs Home Assistant 2022.4 or later, reads the states of the one Home Assistant server you configure, and never calls a service on it. It is the app's second network use (see [Privacy](#privacy) and [ADR 0061](../adr/0061-home-assistant-sensors.md)).

### Creating the access token

- In Home Assistant, make a user for TelaViva OLED that is not an administrator. A token has the same rights as its user, so a non-administrator user keeps what the token can do small.
- Sign in as that user, open your profile, go to **Security**, and create a long-lived access token. Home Assistant shows the token once, so copy it then.
- In **Settings > Sensors**, paste the token into **Access token**. The app saves it in the macOS Keychain or the Windows Credential Manager, never in `settings.json`. After a save the field reads **Saved. Type to replace it.**, and the token is not shown again.
- To revoke the app's access, delete the token on the same profile page in Home Assistant.

### Typing the address

- In **Settings > Sensors**, turn on **Connect to Home Assistant**, then type the **Address**. Type a host name or an IP address, such as `homeassistant.local`, with a port if it is not 8123; or type the whole address with `http://` or `https://`.
- Without a scheme the app uses `http` and port 8123. A path, a query, user information, or a `ws` or `wss` address is refused. An address such as `http://homeassistant.local:8123` is accepted.
- The app does not search the network for a server: you type the address.
- With `http`, the page warns that the token travels unencrypted. With `https`, the operating system checks the server's certificate, and the app has no option to skip that check.
- **Test connection** tries the address and the token and reports the result in plain words. A correct address and token should succeed within a few seconds on a local network.
- **Remove server** disconnects and deletes the saved token. Changing the address deletes the token saved for the old address.
- If Home Assistant refuses the token, the app does not try again by itself. Change the token or the address, or press **Test connection**, to try again.

### Adding a light sensor and an occupancy sensor

- On the **Sensors** page, choose **Add sensor…**. The window lists the sensors of the Home Assistant server under the names that Home Assistant shows. Each row has three parts: the friendly name, the current value with its unit, and the entity ID in smaller text.
- By default the list shows the light sensors (device class `illuminance`, or unit `lx`), the occupancy, motion and presence sensors, the people and the toggle helpers (input booleans). **Show all** reveals the other numeric sensors, and the other binary sensors and device trackers.
- **Search by name, value or ID** filters the list. It matches the name, the entity ID and the current value.
- Select a sensor. Its **Name** is filled with its friendly name, and its kind comes from the entity: a light sensor is a **Number**, and an occupancy sensor is **Yes or no**. Nothing has to be typed. Choose **Add**.
- For an entity that the list does not show, choose **Type an entity ID** and enter it, such as `sensor.office_illuminance`. An ID has the form `domain.object`, in lower-case letters, digits and underscores.
- The list holds at most 1000 entities. When some were left out, the window says that only part of the list is shown, and you can type the ID of the one that is missing.
- **Number** accepts any finite value, in any unit and range. A state that is not a number shows as **Unreadable value**, and it never counts as zero.
- **Yes or no** reads `on` as present and `off` as absent for binary sensors and input booleans; for people and device trackers, `home` is present and any other state is absent. Any other state is unreadable and counts as unknown, never as absent.
- Every sensor shows its live value on the **Sensors** page, and under it **Received N s ago** (or **Received N min ago**) for the last message that carried the sensor's state, or **Not received yet** before one arrives. A change in Home Assistant should reach the app within about 2 seconds on a local network. A value that is not yet known shows as waiting.
- Removing a sensor that is in use asks for confirmation and says which feature stops. The page holds up to 32 sensors.

### Brightness from a sensor

- In **Settings > Automatic brightness**, **Brightness source** is **Off**, **Laptop screen** (**MacBook screen** on macOS) or **Sensor**. Choosing **Sensor** suspends laptop following rather than ending it: while a monitor follows a working sensor, TelaViva's automatic brightness, which follows the laptop screen, is off for that monitor. The laptop calibration is kept, so switching back needs no new calibration. If the earlier choice was **Laptop screen**, the laptop screen applies again when the sensor goes away (see [When the sensor goes away](#when-the-sensor-goes-away)). TelaViva does not change the system's adaptive brightness of a built-in screen, nor the monitor's own menu settings.
- Each monitor has its own numeric sensor, and several monitors may share one. Points are kept per monitor and per sensor, so changing a monitor's sensor never reuses another sensor's points. Under the chosen light sensor, the page shows the sensor's current reading, or its status when the sensor has no number.
- A point pairs a sensor value with a brightness from 1 to 100 percent. A monitor needs at least 2 points, accepts at most 32, and no two points may share a sensor value. **Use the current light** shows the live value; move the **Monitor brightness** slider to the level you want, then select **Save**. **Add a value** lets you type the **Sensor value** and the **Monitor brightness**. **Cancel** restores the monitor's earlier brightness.
- Each point has **Edit…** and **Remove**. **Edit…** changes the point's sensor value and brightness. Adding the same sensor value again also replaces the point's brightness. Removing a sensor that a monitor uses, as its brightness source or through its saved points, or that presence uses, asks first and names what stops.
- Between two points the brightness is interpolated linearly. Outside them, the first or last point's brightness holds. There is no implicit point at zero: a value of 0 keeps the first brightness, so darkness does not take a monitor to 0 percent.
- Brightness may fall as the value rises, for sensors that report less light when it is brighter.
- Readings are smoothed. A change of less than 4 points is ignored, a lasting change is reached gradually, and a monitor receives at most one change per second.
- A manual brightness change holds the monitor until the light moves the mapped brightness 10 points from its level at the change. Then the monitor follows the sensor again.
- While protection dims a monitor, sensor changes do not raise it. When the dim ends, the monitor goes to the brightness for the current light.
- Only monitors that the app can tell apart and whose brightness it can set follow a sensor. The built-in screen stays under the operating system's control. The sensor source works on a computer without a built-in screen and with the lid closed.

### Presence from a sensor

- In **Settings > Protection**, **Presence source** is **Camera** (the default), **Sensor** or **Camera and sensor**. **Presence sensor** chooses a **Yes or no** sensor. **Absence wait** sets how long an absence must last: 0 to 600 seconds, 5 by default.
- With **Sensor**, the camera is never opened and its permission is not requested. The camera-only options (the brightness threshold, the monitored display, the battery switch and the check and return intervals) are disabled under the caption **Only used with the camera**.
- With **Sensor** or **Camera and sensor**, the dim and keep-awake switches take the sensor titles, **Dim when nobody is detected** and **Keep awake while presence is detected**. With **Camera**, they are **Dim when no face is detected** and **Keep awake while a face is detected**.
- Presence from the sensor takes effect at once. An absence counts once the sensor has reported it for the wait time; a wait of 0 counts at once. The effects are those of the camera: dimming and restoring, the absence action (lock or screensaver, after its own **Wait before acting**) and keep awake, each under its own switch.
- With **Camera and sensor**, presence from either one counts at once. An absence is confirmed only when the sensor has reported absence for its wait time and the camera sees nobody or cannot tell (it is dark, failed, busy or paused on battery). While the camera is still checking, the state stays as it was. While the sensor is unknown, the camera decides alone. While the sensor reports someone present, the camera is paused.
- **Unknown** never dims, locks or starts the screensaver. It covers a lost connection, a sensor that is unavailable or missing, an unreadable value and a sensor with no value yet. It has no tolerance: at once it releases a dim and a keep-awake request that the sensor caused. Silence alone is not a failure, because a sensor whose state does not change sends nothing new.
- An absence that may be old does not count by itself. At launch, an absence does not count until the sensor reports presence or changes to absence while the app is connected. An unlock or the end of a screensaver discards an earlier absence, in both sensor modes: the sensor's absence counts again only once the sensor has reported presence. With **Camera and sensor**, the camera's earlier result is forgotten too, so only its new checks count while the sensor is unknown.
- The camera's own settings, such as **Keep camera on** and **Minimum face confidence**, apply only to the camera. The battery pause, the brightness threshold, low light and the lid rule for the built-in camera do not stop the sensor, although its effects still need protection on and a display that is awake. In **Camera and sensor** mode, the battery pause still pauses the camera when it is turned on, unless **Keep awake** keeps monitoring active (see [Keep awake while present](#keep-awake-while-present)); the sensor then decides alone.

### When the sensor goes away

- **Brightness:** a sensor is unavailable when its entity is `unavailable` or missing, or when the connection to the server is lost. A monitor keeps its brightness for 30 seconds after its sensor stops giving usable values, so a reconnection or a short gap changes nothing. After 30 seconds, the monitor returns to how it worked before **Sensor** was chosen. If the source was **Laptop screen** and the monitor is calibrated for it, the monitor follows the laptop screen under the usual rules; otherwise it stays under manual control at its last brightness. The popup says **Sensor unavailable, following the laptop screen** (**Sensor unavailable, following the MacBook screen** on macOS) or **Sensor unavailable, manual control**. When the sensor is removed, or the monitor has no sensor or fewer than two points, the monitor does not wait 30 seconds: it follows the laptop screen at once under the same rules, and otherwise stays under manual control at its last brightness. This does not apply while the monitor's point dialog is open. The popup then shows **Follows the Laptop screen** (**Follows the MacBook screen** on macOS), or no sensor caption. When the sensor returns, the monitor follows it again. The same applies after the app starts, while the sensor has not reported a value yet.
- **Presence:** there is no 30-second tolerance. An unavailable or missing entity, a lost connection or an unreadable value makes presence unknown at once. With **Sensor** alone, nothing opens the camera; with **Camera and sensor**, the camera decides alone.
- The popup names the problem, for example **Sensor server disconnected**, **Presence sensor offline** or **Presence sensor value not recognized**.
- The **Sensors** page shows the connection as **Connecting…**, **Connected** or **Not connected**, and it shows the error in plain words. See [Troubleshooting](#troubleshooting).

### Troubleshooting

The Sensors page shows each error in plain words. What to do:

- **The server did not answer. Check the address and port.** Check that Home Assistant is running, that the address and port are right, and that this computer can reach it. The app retries by itself after 1, 2, 5, 10 and 20 seconds, then every 30 seconds.
- **This address was not found.** Check the host name, or type the IP address of the server.
- **Home Assistant refused the token.** The token is wrong, was deleted, or belongs to a user that was disabled. The app does not try again by itself, so that Home Assistant does not ban this computer. Change the token or the address, or press **Test connection**, to try again.
- **The encrypted connection failed. Check that the address accepts https.** Check that the port accepts https, or type the address with `http://` if Home Assistant serves it that way. The app retries after 5 minutes.
- **The server's certificate is not trusted, expired or made for another name.** Check the certificate on Home Assistant. If the certificate comes from your own certificate authority, add that authority to the system store: the Keychain (System keychain, Always Trust) on macOS, or Trusted Root Certification Authorities on Windows. The app retries after 5 minutes.
- **This user is not allowed to read the chosen entities.** Give the app's user read access to that entity, or choose another entity. The app retries after 5 minutes.
- **The server sent an invalid answer.** The port may belong to something other than Home Assistant, or the Home Assistant version may be older than 2022.4.
- **The connection was closed.** The server closed the connection or stopped answering. The app retries by itself.
- **Allow TelaViva OLED in System Settings, Privacy & Security, Local Network.** This is the macOS message when local network access is refused. See [Security](#security).
- **No sensor found.** Check the search text, press **Show all**, or type the entity ID.

### Security

- A token has the same rights as its user in Home Assistant. Use a user that is not an administrator. TelaViva OLED never calls a service, but anyone who has the token can use it, so delete the token in Home Assistant if it may have leaked.
- Over `http`, the token and the sensor values cross the network unencrypted. Use `https` to encrypt them.
- On macOS 15 or later, the system may ask for permission to reach devices on the local network. If you refuse, the Sensors page says to allow TelaViva OLED in System Settings, Privacy & Security, Local Network. After an update, macOS may also ask for access to the token in the Keychain.
- The token is kept in the macOS Keychain or the Windows Credential Manager, never in `settings.json`, and the app sends it only to the address you configured.

## Keyboard and hardware keys

### macOS keyboard routing

Keyboard routing is optional and starts disabled. Enable it in Settings and grant macOS Accessibility and Input Monitoring access when requested.

- Brightness up and down keys adjust the supported external monitor under the cursor. An unsupported control, or a cursor over the built-in display, keeps normal macOS behavior. Brightness keys that arrive as plain key codes 144 and 145 are recognized too. The event tap acts only on those two key codes and never reads typed characters.
- Volume up and down keys ignore the cursor. They adjust an external monitor's speakers only while that monitor is the Mac's current sound output, matched through its display EDID identifier. With headphones, built-in speakers or any other output, or when no single monitor matches, macOS keeps control of the volume.
- The mute key follows the volume rule. While an external monitor is the sound output, mute sets that monitor's volume to zero and the next press restores the previous level. This is emulated with volume zero, not the monitor's own mute function. Otherwise macOS keeps control.
- Holding a key retains the initially selected monitor until release.
- The step for each key pair is set in Settings, from 1 to 15 percentage points (5 by default), separately for brightness and volume. Shift+Option moves 1 point.
- For a monitor that follows the MacBook brightness, the brightness keys keep normal macOS behavior and control the MacBook screen.
- Only ordinary function keys retain their normal behavior unconditionally.

### Windows hardware keys

The Windows volume and mute keys are opt-in. They adjust an external monitor only while it is the default sound output. Brightness keys are not intercepted and keep their normal Windows behavior.

- Each press changes the volume by the step set on the Keyboard page of Settings as **Volume key step**, a number box from 1 to 15 (5 points by default). Holding Shift uses a fine step of 1 point.

### On-screen indicator

When a hardware key changes the brightness or volume of an external monitor, TelaViva OLED can show the new value on that monitor for a moment, like the system's own indicator. The indicator shows the monitor name and the new value. Two switches in **Settings > Keyboard**, under **On-screen indicator**, control it:

- **Show when brightness changes** (macOS only) is on by default. Most monitors do not show brightness on their own screen.
- **Show when volume changes** (macOS and Windows) is off by default. Leave it off if the monitor already shows the volume on its own screen.

While keyboard routing is off, the switches are disabled and keep their values: on macOS both switches, on Windows the volume switch.

- The indicator appears on the monitor that was adjusted with a brightness or volume key, and only then.
- It never appears for changes made in the popup, for the built-in screen or the laptop screen (which keeps the system indicator), for a monitor following the laptop brightness, for adaptive brightness or protection dimming, or while its switch is off.
- Mute shows a slashed speaker and an empty bar. The next press of the volume key shows the restored level.
- The indicator hides 1.5 seconds after the last change. It never takes focus.
- Screen readers announce the new value once the changes stop, without moving focus.
- Reduce Motion and Reduce Transparency are respected: the indicator does not fade under Reduce Motion, and it uses a solid background under Reduce Transparency. On Windows, the solid background is also used when transparency effects are off or high contrast is on.
- On macOS, the indicator sits at the top right of the monitor, below the menu bar. On a full-screen monitor, with no menu bar, it sits at the top center. On Windows, it is centered above the taskbar of that monitor.
- If the monitor cannot be matched to a screen, for example because it was unplugged while the indicator was visible, the main screen (macOS) or the primary monitor (Windows) is used.

On Windows the indicator shows volume only. The Windows app does not route the brightness keys, and it cannot tell a brightness change made by a key from one made by Windows adaptive brightness, by presence protection or by a restore. For the same reason, the Windows Keyboard page has no brightness switch. The Windows side of the indicator is built.

Settings files saved by this version contain the two new switches. An older version resets its settings when it reads such a file, and renames the file to `settings.json.corrupt`. Keep a copy of `settings.json` before you go back to an older version. See the [CHANGELOG](../CHANGELOG.md).

## Inference device

Face detection runs on one device at a time. The **Inference device** setting, on the Advanced page of Settings, chooses it. The available choices and Automatic behavior depend on the platform.

- **Windows:** Automatic (the default) uses an integrated GPU when one passes the per-session check, and uses the CPU otherwise. A discrete GPU is available as a manual choice and is never selected automatically. The intent is to leave the main CPU and graphics card available for other work. You can also select CPU or a specific GPU, listed by name and marked integrated or discrete.
- **macOS on Apple Silicon:** Automatic (the default) requests all CoreML compute units and falls back to CPU if validation or a later runtime call fails. Neural Engine preference and GPU preference ask CoreML to use the corresponding compute units; CoreML may still run unsupported operations on the CPU, and the app cannot report the physical unit used by each operation. CPU uses ONNX Runtime without CoreML.

Before relying on an accelerator, the app checks that it starts, returns the same presence classification as the CPU for the bundled self-test frame, and answers within 250 ms on macOS and Windows (the allowance covers the first CoreML run, which compiles lazily). This is a check of that frame, not a guarantee of equal results on every camera image. Speed compared with the CPU does not matter. If validation fails, or an accelerator fails later, detection continues on the CPU without losing the current frame.

- With **Automatic** on Windows, a failing card is skipped quietly until the graphics driver or the app version changes. On macOS, a failure keeps the current preference session on CPU; changing the preference or relaunching allows a new validation.
- With an accelerator you chose, the page shows a notice that the CPU took over. Selecting a different option and then returning to it tries it again.
- If the card you chose is no longer present (for example after a driver change or a removed card), the app behaves as Automatic for that run, keeps your choice stored, and shows a notice.

The page shows the device actually in use. The device is chosen when detection starts, so before the first detection the page says so. A change takes effect without restarting the app.

On Windows, DirectML is supplied by Windows and is not bundled with the app. If it is missing or too old for a card, that card fails the check and the CPU is used.

## Windows specifics

- **Tray icon:** Windows 11 may place a new tray icon in the overflow area. Select the overflow arrow in the taskbar and drag TelaViva OLED onto the taskbar, or open Settings > Personalization > Taskbar > Other system tray icons and turn it on.
- **Settings pages:** they are the same as on macOS. The per-monitor protection brightness sliders are not in Settings on Windows; use the flyout.
- **Efficiency mode:** the app requests Efficiency mode (EcoQoS) while it is idle in the background, and it leaves a user-forced Efficiency mode in place.
- **Launch at login:** off by default, through the per-user `Run` registry value.
- **Update check:** the **Check for updates automatically** switch and the time of the last attempt are kept per user in the registry key `HKCU\Software\TelaVivaOLED` (values `AutoUpdateCheck` and `LastUpdateAttempt`), not in `settings.json`.
- **Install, uninstall and data locations:** see the [Windows packaging guide](../packaging/windows/README.md). Settings, calibration and logs stay in `%LOCALAPPDATA%\TelaVivaOLED` unless you remove them on uninstall, and so do the saved Home Assistant access tokens in Windows Credential Manager. Running the uninstaller with `-RemoveUserData` also deletes the registry key `HKCU\Software\TelaVivaOLED`, which holds the update check settings, and those saved tokens.
- **SmartScreen:** release builds are not code-signed yet, so Windows may show "Windows protected your PC" the first time you run `TelaViva.exe`. Only continue for a zip you downloaded from the project and checked against its SHA-256.
- **Acceleration:** see [Inference device](#inference-device). The package ships one ONNX Runtime, the DirectML build, and uses the DirectML that comes with Windows. NPUs are not supported.
- **Laptop screen protection:** the laptop's built-in screen takes part in protection, in the monitored display choice and in the lid rule for the built-in camera, as on macOS. See [Laptop screen protection](#laptop-screen-protection). The automatic brightness option uses **Change brightness automatically when lighting changes** in the active power plan, for AC and DC, and restores it afterwards. The laptop panel is set through Windows Management Instrumentation (WMI), which accepts only the panel's supported levels: a requested level lands on the nearest one, and 0% lands on the lowest supported level, which can be above 0%.
- Act after confirmed absence is available on Windows too; see [Lock the screen after confirmed absence](#lock-the-screen-after-confirmed-absence).
- **Infrared sensor:** infrared presence detection is available on Windows only. macOS does not use the infrared sensor of such cameras, because macOS exposes only the color function of them to apps. Reaching the infrared function on a Mac would need administrator rights, a special Apple entitlement, or a driver or system extension, so TelaViva OLED keeps the color-only behavior on macOS. On a laptop where Windows Hello Enhanced Sign-in Security isolates the camera, the infrared sensor may not be available; then no infrared switch is shown and presence uses color. See [Presence protection](#presence-protection).

## Limits and compatibility

- macOS targets Apple Silicon and macOS 14 or later. Intel Macs are deferred.
- Windows support is Windows 11 x64 only. Windows 10 and ARM64 are not supported yet.
- DDC support depends on the monitor, the port, the cable, any adapter or dock, and the graphics hardware. It is connection-specific and not uniform, including on Apple Silicon.
- Per-display settings and the reconnect restore follow the monitor's ID. On macOS the ID does not include the port, so the same monitor on another port or dock keeps its settings and its protection restore.
- Setting brightness to zero does not guarantee that an OLED panel turns completely off, and it does not prevent all burn-in.
- On a laptop with no external monitor, the camera runs for the laptop screen, subject to battery suspension and the brightness threshold.
- Infrared presence detection is Windows only. On some laptops, Windows Hello Enhanced Sign-in Security may keep the infrared sensor unavailable, and presence then uses color. See [Windows specifics](#windows-specifics).

## Diagnostic logs

TelaViva OLED keeps a local log of its brightness decisions and of each DDC attempt. It is always on, it stays on the device, and nothing sends it anywhere. Each line names a monitor only by a short hashed id, such as `id-3f9c2a10`.

- **macOS:** the lines go to the unified log under the subsystem `com.telaviva.oled`, in the categories `brightness` and `ddc`. To read the last day in Terminal, run `log show --last 1d --predicate 'subsystem == "com.telaviva.oled"'`, or filter the same subsystem in Console.app. macOS decides how long the lines are kept, typically several days.
- **Windows:** the lines go to `%LOCALAPPDATA%\TelaVivaOLED\telaviva.log`. When the file reaches 1 MiB it is renamed to `telaviva.log.1`, and one previous generation is kept, so at most about 2 MiB remain. The default level is Notice. Set `TELAVIVA_LOG_LEVEL` to `info` or `debug` before you start the app to log more, or to `error` to log less. Uninstalling keeps these files unless you run the uninstaller with `-RemoveUserData`.

A wake leaves these events: the display sleep and wake lines, `display_power`, `display_state` with `state=awake`, one `attempt_failed` line for each failed DDC attempt and `attempt_recovered` once a later attempt succeeds, then `read_result`, `ownership_verified` and `restore_enqueued`. If the restore gives up, `restore_failure` counts up to `failures=3/3` and `ownership_dropped` follows. A monitor that left and came back shows `monitor_disconnected` and then `monitor_discovered`. If that monitor was dimmed by protection and returns at the dimmed level, the log shows `dim_resumed` after `monitor_discovered`, then `read_result`, `ownership_verified` and `restore_enqueued`. A return at another level shows no `dim_resumed`.

A camera that stops delivering images leaves `camera_failure status=busy failures=1 retry_in_ms=30000` (with `status=unavailable` when the camera is not connected). The retry then leaves `camera_retry failures=1`, and a probe that fails again leaves `camera_failure status=busy failures=2 retry_in_ms=60000`. The wait is 30000 ms after the first failure, 60000 ms after the second, and 300000 ms after every later one. These lines name no monitor, camera or device: they show only the status, the count and the wait.

## Privacy

Everything runs locally and the app has no telemetry. Camera frames are processed in memory and are not stored, transmitted or logged, and device identifiers are not logged. Diagnostic logs show a monitor only as a short hashed id, never by its serial number, name or connection path.

On Windows, a camera's infrared sensor is a second sensor of the same camera, and presence uses it only when the camera has one and **Use the infrared sensor** is on. Its frames are processed in memory only, like color frames: they are not stored, transmitted or logged. The app never reads or uses Windows Hello templates or any other biometric data. Detection still means any face: it does not identify anyone and does not enroll faces.

The update check is one of the app's two network uses: an anonymous HTTPS GET to the GitHub releases API, which looks for a newer version. It is made when the About page is open, when **Check now** is pressed and, on macOS and Windows, by the automatic check: at launch if a check is due, and then at most once every 6 hours while the app runs. The automatic check is on by default; turn it off with **Check for updates automatically** in **Settings > About**. As with any request, GitHub sees your IP address, and the automatic check makes at most one request every 6 hours. Apart from the standard HTTPS headers, it sends nothing but the app version in the `User-Agent` header, and it downloads nothing. On Windows, the switch and the time of the last attempt are kept per user in the registry key `HKCU\Software\TelaVivaOLED`, not in `settings.json`.

The Home Assistant connection is the app's second network use, and it is off by default. When you turn it on, the app connects only to the one Home Assistant server you configure, by `http` or `https`. It only reads entity states over the WebSocket API and never calls a service. Over `http`, the access token and the sensor values cross your network unencrypted. The token is kept in the macOS Keychain or the Windows Credential Manager, never in `settings.json`. See [ADR 0061](../adr/0061-home-assistant-sensors.md).

Third-party licenses are listed in [`licenses/DEPENDENCIES.md`](../licenses/DEPENDENCIES.md).

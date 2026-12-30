# Hardware checklist: MQTT sensors as brightness and presence sources

**Feature**: mqtt-sensor-sources
**Covers**: SC-001 to SC-012 of [spec.md](../spec.md), plus macOS-only checks, sleep and wake, and flicker. Protocol and data details are in [contracts.md](../contracts.md).
**Status**: Not run. The owner runs the steps and marks the checkboxes. This file records no results.

## Before you start

Read this section first.

**Hardware and accounts**

- The MQTT server's IP address or host name, port, user name and password. Use a test user if the server allows one.
- A numeric light sensor that publishes to the server, for example an illuminance sensor.
- A boolean presence sensor that publishes to the server, for example an occupancy, motion or radar sensor. Its values should be true/false, on/off or 1/0.
- For SC-011 and SC-012: a laptop, a computer without a built-in screen (desktop or Mac mini), two external monitors that the app controls, and two numeric sensors.
- Optional: `tools/tests/mqtt-test-server.mjs`, run with Node. Use it only for a test that needs a value your real sensors cannot give. Say so in the Results notes.

**Before the first test**

1. Quit the app.
2. If it exists, copy the settings file to a folder outside the app's folder. Keep the copy until the checklist is done.
   - macOS: `~/Library/Application Support/TelaVivaOLED/settings.json`
   - Windows: `%LOCALAPPDATA%\TelaVivaOLED\settings.json`
3. Note each monitor's brightness from its own on-screen menu.
4. Choose a throwaway test password for SC-009. Do not use your real password in any check.
5. Build and run the app from the `mqtt-sensor-sources` branch, as described in `packaging/macos/` or `packaging/windows/`.

**Names used in this checklist**

- Settings page: **Sensors** (pt-BR: **Sensores**).
- **Brightness source**, on the **Automatic brightness** page: Off, Laptop screen, Sensor.
- **Presence source**, on the **Protection** page: Camera, Sensor, Camera and sensor.
- Mapping points: **Use the current light…** and **Add values…**.

**How to run a section**

- Run the steps in order.
- Each section ends with two checkboxes. Tick only the platform you ran.
- If a step does not match the expected result, write what you saw in the Results table and go on.

---

## SC-001: From no configuration to a sensor-driven monitor in under 5 minutes

Criterion: with a reachable server, a user goes from no configuration to a monitor following a sensor, with two points, in under 5 minutes, without leaving Settings.

Steps:

1. Start a timer. Check that no MQTT server is saved. If one is, remove it on the **Sensors** page.
2. Open Settings, then the **Sensors** page.
3. Enter the server's address, port, user name and password. Leave the encryption option off. Check that a notice about the unencrypted connection appears.
4. Run the connection test. Check that it reports success.
5. Turn the connection on. Check that the connection state shows connected.
6. Add the numeric light sensor. Pick it from the list, or type its topic. If the message is JSON, pick the field. Give the sensor a name. Check that its live value shows.
7. Open **Automatic brightness**. Set **Brightness source** to **Sensor**.
8. For the monitor, choose the light sensor.
9. Add two points. For one point, use **Use the current light…**: move the monitor's brightness to a comfortable level and save. For the other, use **Add values…** and type a sensor value and a brightness.
10. Stop the timer.

Expected:

- The whole run takes under 5 minutes.
- You stay in Settings for the whole run.
- The monitor follows the sensor, with two points.

**Done**

- [ ] macOS
- [ ] Windows

---

## SC-002: A lasting light change reaches the mapped brightness within 10 seconds

Criterion: after a lasting change of light worth at least 4 points of mapped brightness, a following monitor reaches the mapped brightness (within 1 point) within 10 seconds of the message.

Steps:

1. Use a monitor that follows a numeric sensor, with at least two points.
2. Keep the light steady. Wait until the monitor settles.
3. On the **Automatic brightness** page, read the monitor's "now" percentage. Compare it with the monitor's on-screen menu. They should match within 1 point. If the monitor's menu uses another scale, compare with the brightness shown in the app and note the scale.
4. Change the light, and keep it changed. The change must move the mapped brightness by at least 4 points.
5. On the **Sensors** page, note the "last arrived" time when the sensor's value changes. This is the message time.
6. Within 10 seconds of that time, read the monitor's on-screen menu. Check it matches the new "now" percentage within 1 point.

Expected:

- The monitor reaches the new mapped brightness within 1 point, within 10 seconds of the message.
- Write the measured delay in the Results notes.

**Done**

- [ ] macOS
- [ ] Windows

---

## SC-003: No visible oscillation with a reading that moves about ±5%

Criterion: with a reading that moves by ±5% around a fixed value for 10 minutes, the brightness does not visibly oscillate.

Steps:

1. Set up a monitor that follows a numeric sensor, with at least two points.
2. Keep the light steady. Watch the live value on the **Sensors** page for one minute. Check whether it moves about ±5% around one value.
3. If the real sensor does not move like that, use `tools/tests/mqtt-test-server.mjs` to publish values that do. Say so in the Results notes.
4. Start a 10-minute timer. Watch the monitor for the full 10 minutes.

Expected:

- Over 10 minutes, the monitor does not visibly go up and down.
- Small changes in the reading do not move the monitor back and forth.

**Done**

- [ ] macOS
- [ ] Windows

---

## SC-004: A sensor value of 0 keeps the first point's brightness

Criterion: at a sensor value of 0, a monitor whose first point is 12% stays at 12%.

Steps:

1. Set the monitor's mapping with a point that pairs sensor value 5 with brightness 12%. Use **Add values…**. Add a second point, for example 800 with 85%.
2. Make the sensor read exactly 0. Cover the light sensor, or switch the light off. If a real sensor cannot reach 0, use `tools/tests/mqtt-test-server.mjs` to publish 0.
3. On the **Sensors** page, check that the live value shows 0.
4. Wait 60 seconds.
5. Read the monitor's brightness in its on-screen menu.

Expected:

- The monitor stays at 12%, within 1 point.
- The monitor does not go to 0%.

**Done**

- [ ] macOS
- [ ] Windows

---

## SC-005: Sensor as the only presence source

Criterion: with the sensor as the only presence source, screens dim within 2 seconds after the absence wait ends, and restore within 2 seconds of a "present" message. The camera never opens.

Steps:

1. Open **Protection**. Set **Presence source** to **Sensor**.
2. Pick the boolean sensor. Check which value means present, and set it.
3. Set the absence wait to 5 seconds, the default.
4. Turn on dimming for the monitor you test, as the **Protection** page offers it.
5. Before you make the sensor report absence, check the camera is not in use. On macOS, the green camera light in the menu bar must stay off. On Windows, the camera's light, if it has one, must stay off. Check that the app does not ask for camera access.
6. Leave the sensor's area so that it reports absent. On the **Sensors** page, note the "last arrived" time of that message.
7. Check the screen dims within 2 seconds after 5 seconds have passed from that time. That is about 5 to 7 seconds after the message.
8. Return to the sensor's area so that it reports present. Note the "last arrived" time of that message.
9. Check the screen restores within 2 seconds of that time.
10. Check that the camera light stayed off during the whole test.
11. Set **Presence source** back to the value you recorded before the test.

Expected:

- The screen dims within 2 seconds after the absence wait ends.
- The screen restores within 2 seconds of the present message.
- The camera light stays off, and the app does not ask for camera access.

**Done**

- [ ] macOS
- [ ] Windows

---

## SC-006: A server, network or sensor failure never dims, locks or starts the screensaver

Criterion: stopping the server, unplugging the network or taking the sensor offline never dims a screen, locks the session or starts the screensaver, in every presence source mode that uses the sensor.

Steps:

1. On the **Protection** page, turn on every absence action for the monitor and the session you test: dimming, lock and screensaver.
2. Set **Presence source** to **Sensor**. Stay in the sensor's area, so that it reports present.
3. Stop the MQTT server, or unplug the computer's network. Wait 2 minutes.
4. Check that no screen dims, the session stays unlocked, and no screensaver starts.
5. Check that the popup shows the server problem.
6. Restore the server or the network. Wait until the **Sensors** page shows connected.
7. Take the sensor offline: power it off, or use `tools/tests/mqtt-test-server.mjs` to publish offline on its availability topic. Wait 2 minutes.
8. Check that no screen dims, the session stays unlocked, and no screensaver starts.
9. Check that the popup shows the sensor problem. Then restore the sensor.
10. Set **Presence source** to **Camera and sensor**. Sit in front of the camera, and repeat steps 3 to 9. With both sources, the camera decides alone while the sensor is unknown, so you must stay in its view.

Expected:

- In both modes, no screen dims, locks or starts the screensaver while the server, network or sensor is down.
- The popup shows the problem.

**Done**

- [ ] macOS
- [ ] Windows

---

## SC-007: Sensor values return within 60 seconds of the server returning

Criterion: after the server returns, or the computer wakes, the app uses sensor values again within 60 seconds, without user action. The wake case is in the Sleep and wake section below.

Steps:

1. On the **Sensors** page, check that the connection is connected and the sensor shows live values. Check that the monitor follows its sensor.
2. Stop the MQTT server, or unplug the network. Check that the connection shows a problem.
3. Wait 1 minute. Restore the server or the network. Note the time.
4. Do not touch the app. Watch the **Sensors** page. Note when the connection shows connected and the value is live again.
5. Check that the monitor follows its sensor again, and its "now" value matches the monitor.

Expected:

- The connection returns, and the sensor shows live values, within 60 seconds of the server returning.
- The monitor follows the sensor again, without user action.

**Done**

- [ ] macOS
- [ ] Windows

---

## SC-008: With the feature off, no new connection

Criterion: with the feature off, the app opens no new connection, and the existing brightness and presence behavior is unchanged.

Steps:

1. On the **Sensors** page, leave the connection off. A server may stay saved. Set **Brightness source** to **Off** or **Laptop screen**, and **Presence source** to **Camera**.
2. In a terminal, check that no connection to the server's port exists. Replace `<port>` with your server's port.
   - macOS: `lsof -nP -iTCP:<port>`
   - Windows, in PowerShell: `Get-NetTCPConnection -RemotePort <port>`
   If a line appears, note which program it belongs to.
3. Use the app for 5 minutes as usual: the popup, the brightness keys or slider, and presence on the camera.
4. Check that brightness and presence behave as they did before this feature. Developers run the automated tests. This step is a quick check only.

Expected:

- No connection from the app to the server's port while the feature is off.
- Existing brightness and presence behavior is unchanged.

**Done**

- [ ] macOS
- [ ] Windows

---

## SC-009: The password appears in no settings file and no log

Criterion: the password appears in no settings file and no log, on either platform.

Steps:

1. On the **Sensors** page, enter the server with the test password. Turn the connection on. Wait for connected.
2. Check that the password field does not show the password after saving.
3. Search the app's files and logs for the test password. Replace `TEST_PASSWORD` with the test password. Each command must print nothing.
   - macOS, in Terminal:
     `grep -rF "TEST_PASSWORD" "$HOME/Library/Application Support/TelaVivaOLED/"`
     `/usr/bin/log show --last 1h --predicate 'subsystem == "com.telaviva.oled"' | grep -F "TEST_PASSWORD"`
   - Windows, in PowerShell:
     `Get-ChildItem "$env:LOCALAPPDATA\TelaVivaOLED" -File | Select-String -SimpleMatch -Pattern "TEST_PASSWORD"`
4. Check the saved password in the system store. On macOS, open Keychain Access and search for `com.telaviva.oled.mqtt`. On Windows, open Credential Manager and look for `TelaVivaOLED/mqtt/<host>:<port>`. Check that the entry exists.
5. Remove the server on the **Sensors** page. Check that the entry is gone from Keychain Access or Credential Manager.

Expected:

- The test password is in no file in the app folder, and in no log line.
- The password field does not show the password after saving.
- The store entry exists while the server is saved, and is gone after the server is removed.

**Done**

- [ ] macOS
- [ ] Windows

---

## SC-010: A version 0.1.9 settings file behaves the same after the update

Criterion: a settings file from version 0.1.9 with laptop following on and calibrated behaves the same after the update.

Steps:

1. With version 0.1.9 running, check that laptop following is on and at least one external monitor is calibrated. Write its saved points in the Results notes. Quit the app, and copy its settings file to a safe folder.
2. Start the new build over version 0.1.9. Do not change any setting.
3. Open **Automatic brightness**. Check that **Brightness source** shows **Laptop screen**.
4. Check that the calibrated monitor still has the same saved points.
5. Change the laptop screen brightness. Check that the calibrated monitor follows it, as it did in 0.1.9.
6. Open **Sensors**. Check that the connection is off, and that no server is saved.

Expected:

- **Brightness source** is **Laptop screen**.
- The calibration points are unchanged.
- Following works as it did before the update.
- The connection is off.

**Done**

- [ ] macOS
- [ ] Windows

---

## SC-011: Fallback to the laptop screen on a laptop, and hold on a desktop

Criterion: on a laptop that followed its screen before the sensor source was chosen, stopping the server makes the calibrated monitors follow the laptop screen again within 60 seconds. On a desktop, the monitors keep their brightness and the slider works. In both cases, sensor following resumes when the server returns.

Steps, on a laptop:

1. Set **Brightness source** to **Laptop screen**. Calibrate one external monitor against the laptop screen.
2. Set **Brightness source** to **Sensor**. For that monitor, choose a numeric sensor. Add two points for the sensor. The laptop calibration does not carry over. Check that the monitor follows the sensor.
3. Stop the MQTT server, or unplug the network. Note the time.
4. Within 60 seconds, change the laptop screen brightness. Check that the monitor follows the laptop screen again. Check that the popup and the **Automatic brightness** page show that the fallback is in use.
5. Restore the server or the network. Within 60 seconds, check that the monitor follows the sensor again, and that the fallback is no longer shown.
6. Optional: stop the server for less than 30 seconds, then restore it. Check that the monitor does not switch to the laptop screen.

Steps, on a computer without a built-in screen:

7. Set **Brightness source** to **Sensor**. For a monitor, choose a numeric sensor, with two points. Check that the monitor follows the sensor.
8. Stop the MQTT server, or unplug the network. Wait 60 seconds.
9. Check that the monitor keeps its last brightness. Move its slider in the app, and check that the monitor changes. Check that the popup and the **Automatic brightness** page show that the fallback is in use.
10. Restore the server or the network. Within 60 seconds, check that the monitor follows the sensor again.

If you do not have a computer without a built-in screen, write steps 7 to 10 as Not run in the Results notes.

Expected:

- On the laptop, the calibrated monitor follows the laptop screen again within 60 seconds of the server stopping.
- On a computer without a built-in screen, the monitor keeps its brightness, and its slider works.
- In both cases, sensor following resumes when the server returns.

**Done**

- [ ] macOS
- [ ] Windows

---

## SC-012: Two monitors on two sensors

Criterion: with two monitors on different sensors, a change in one sensor changes only its own monitor.

Steps:

1. Set **Brightness source** to **Sensor**. Give monitor 1 sensor A and monitor 2 sensor B. Each monitor needs at least two points.
2. Keep the light for sensor A steady, and the light for sensor B steady. Note both monitors' brightness in their on-screen menus.
3. Change only what sensor A measures, for example by shading it. Wait 30 seconds.
4. Check that monitor 1 changes. Check that monitor 2 does not change.
5. Restore sensor A. Wait 30 seconds. Change only what sensor B measures. Wait 30 seconds.
6. Check that monitor 2 changes. Check that monitor 1 does not change in step 5.

Expected:

- Only the monitor whose sensor changed moves.

**Done**

- [ ] macOS
- [ ] Windows

---

## macOS only: local network, Keychain and TLS

These checks run on macOS only. Each one has its own checkbox.

### M-1. Local network permission: accept

Steps:

1. In System Settings, open Privacy & Security, then Local Network. If TelaViva OLED is listed, turn its switch off.
2. Quit the app, and start it again.
3. Open **Sensors**. Run the connection test to your server.
4. When macOS asks whether TelaViva OLED can find devices on your local network, click **Allow**.
5. Check that the connection test reports success, and that the connection shows connected.

Expected:

- The permission prompt appears before the app reaches the server on the local network. If it does not appear and the connection works, write that in the Results notes.
- After you allow access, the connection test succeeds.

**Done**

- [ ] macOS

### M-2. Local network permission: refuse

Steps:

1. In System Settings, open Privacy & Security, then Local Network. Turn off the TelaViva OLED switch, if it is listed.
2. Quit the app, and start it again. Open **Sensors**. Run the connection test.
3. When the prompt appears, click **Don't Allow**.
4. Read the message on the **Sensors** page. Copy its wording into the Results notes.
5. Check that the connection is not connected, and that the sensors show no value.
6. Check that no screen dims, the session stays unlocked, and no screensaver starts.
7. In System Settings, turn the TelaViva OLED switch on. Wait up to 60 seconds. If the connection does not return, quit the app, start it again, and write that in the Results notes.

Expected:

- The connection test fails. The message names local network access.
- No screen dims, locks or starts the screensaver because of the refusal.
- The connection returns after access is allowed.

**Done**

- [ ] macOS

### M-3. Keychain prompt after a rebuild or update

Preconditions: the server password is saved (see SC-009, step 1).

Steps:

1. Rebuild the app from the branch, or install an updated build over the old one.
2. Start the app. Turn the connection on.
3. If macOS asks to use the password from the keychain, copy the prompt text into the Results notes. Click **Allow** (or **Always Allow**).
4. Check that the connection connects with the saved password. You should not need to type the password again.
5. Quit the app, and start it again. Write in the Results notes whether the prompt appears again.
6. Optional: on a later prompt, click **Deny**. Write in the Results notes what the app shows and does.

Expected:

- The Keychain prompt appears after the rebuild or update.
- After you allow it, the saved password is used, and the connection works.

**Done**

- [ ] macOS

### M-4. TLS with a certificate added to the system keychain

Preconditions: an MQTT server with TLS, whose certificate names the host you enter. You need the server's CA certificate file and an administrator password.

Steps:

1. On the **Sensors** page, turn encryption off. Check that the notice about an unencrypted connection appears. Turn encryption on again.
2. With encryption on, and the certificate not yet in the System keychain, run the connection test. Check that it reports that the certificate is not trusted.
3. Open Keychain Access. Import the server's CA certificate into the **System** keychain. Open its trust settings and set **Always Trust**.
4. Run the connection test again. Check that it reports success. Turn the connection on, and check that it shows connected.
5. Delete the certificate from the **System** keychain.
6. Run the connection test again. Check that it reports that the certificate is not trusted, and that the app does not connect.

Expected:

- With encryption off, the unencrypted notice appears.
- With the certificate not trusted, the test reports that the certificate is not trusted, and the app does not connect.
- With the certificate trusted in the System keychain, the test succeeds and the connection works.
- After the certificate is deleted, the not-trusted result returns.

**Done**

- [ ] macOS

---

## Windows only: TLS certificate trust

These checks run on Windows only. Each one has its own checkbox.

### W-1. TLS with an untrusted certificate, then trusted

Preconditions: an MQTT server with TLS, whose certificate names the host you enter and is signed by a CA that Windows does not trust. You need the server's CA certificate file and permission to import certificates into the Windows certificate store.

Steps:

1. On the **Sensors** page, enter the server's host, port and user name. Turn encryption on.
2. Run the connection test. Check that it shows the certificate error, and that it does not connect.
3. Turn the connection on. Check that the connection does not show connected.
4. Open the Windows certificate manager (`certmgr.msc`). Import the server's CA certificate into **Trusted Root Certification Authorities**.
5. Run the connection test again. Check that it reports success. Turn the connection on, and check that it shows connected.
6. Remove the test CA certificate from **Trusted Root Certification Authorities**.

Expected:

- With the certificate untrusted, the connection test shows the certificate error, and the app does not connect.
- After the certificate is trusted by the system, the test succeeds and the connection works.

**Done**

- [ ] Windows

---

## Sleep and wake (FR-005, SC-006, SC-007)

Preconditions: the connection is on, a monitor follows a numeric sensor, and the presence source uses the boolean sensor (**Sensor** or **Camera and sensor**). Note the monitor's "now" value.

Steps:

1. On the **Sensors** page, check that the connection is connected and that the sensors show live values. Check that the monitor follows its sensor.
2. Put the computer to sleep with your usual method. Leave it asleep for at least 2 minutes.
3. Wake the computer. Do not touch TelaViva OLED. Note the wake time.
4. Watch the **Sensors** page. Note when the connection shows connected and the values are live again.
5. Check that the monitor follows its sensor again, and that its "now" value matches the monitor.
6. Check that no screen dims, locks or starts the screensaver because of the sensor, the server or the connection. Sleep and the existing lock settings keep working as before.
7. Optional: stop the MQTT server before sleep, and start it again after the wake. Check that the connection returns within 60 seconds.

Expected:

- Live values return within 60 seconds of the wake, without user action.
- The monitor follows its sensor again.
- The connection problem never dims, locks or starts the screensaver.

**Done**

- [ ] macOS
- [ ] Windows

---

## Flicker while the light changes slowly (FR-018, SC-003)

Preconditions: a monitor follows a numeric sensor, with at least two points. You need a way to change the light slowly, such as a dimmer or a blind.

Steps:

1. Put the monitor in view. Check that it follows its sensor.
2. Change the light slowly over 2 to 5 minutes. Keep it changing in one direction.
3. Watch the monitor. Write any step, pause or visible flicker in the Results notes.
4. Keep the light steady for 2 minutes. Check that the monitor stays still.
5. Make a brief change: cover the sensor for about 5 seconds, then uncover it. Watch the monitor for 1 minute.
6. Check that the monitor does not flicker or move back and forth for the brief change.

Expected:

- The monitor moves gradually to the new brightness.
- The monitor does not flicker or move back and forth for small or brief changes.
- With the light steady, the monitor stays still.

**Done**

- [ ] macOS
- [ ] Windows

---

## End of the checklist

1. Quit the app.
2. Copy back the settings file you saved in **Before you start**, to the path given there.
3. Remove the test server on the **Sensors** page, so that its password entry is deleted.
4. On macOS, delete the test certificate from the **System** keychain, if it is still there.
5. Stop `tools/tests/mqtt-test-server.mjs`, if it is running.
6. Set each monitor back to the brightness you noted at the start.

---

## Results

Write Pass, Fail or Not run in the Result column. Write measured times and notice wording in Notes. Never write a password in this table.

| Item | Platform | Result | Notes |
|---|---|---|---|
| SC-001 Setup in under 5 minutes | macOS | | |
| SC-001 Setup in under 5 minutes | Windows | | |
| SC-002 Lasting light change reaches mapped brightness within 10 seconds | macOS | | |
| SC-002 Lasting light change reaches mapped brightness within 10 seconds | Windows | | |
| SC-003 No visible oscillation with a reading moving about ±5% | macOS | | |
| SC-003 No visible oscillation with a reading moving about ±5% | Windows | | |
| SC-004 Value 0 keeps the first point's brightness (12%) | macOS | | |
| SC-004 Value 0 keeps the first point's brightness (12%) | Windows | | |
| SC-005 Sensor as only presence source: dim, restore, no camera | macOS | | |
| SC-005 Sensor as only presence source: dim, restore, no camera | Windows | | |
| SC-006 Server, network or sensor failure never dims, locks or starts the screensaver | macOS | | |
| SC-006 Server, network or sensor failure never dims, locks or starts the screensaver | Windows | | |
| SC-007 Sensor values return within 60 seconds | macOS | | |
| SC-007 Sensor values return within 60 seconds | Windows | | |
| SC-008 Feature off opens no new connection | macOS | | |
| SC-008 Feature off opens no new connection | Windows | | |
| SC-009 Password in no settings file and no log | macOS | | |
| SC-009 Password in no settings file and no log | Windows | | |
| SC-010 Version 0.1.9 settings behave the same after update | macOS | | |
| SC-010 Version 0.1.9 settings behave the same after update | Windows | | |
| SC-011 Fallback to laptop screen, or hold on a desktop | macOS | | |
| SC-011 Fallback to laptop screen, or hold on a desktop | Windows | | |
| SC-012 Two monitors on two sensors | macOS | | |
| SC-012 Two monitors on two sensors | Windows | | |
| M-1 Local network permission: accept | macOS | | |
| M-2 Local network permission: refuse | macOS | | |
| M-3 Keychain prompt after rebuild or update | macOS | | |
| M-4 TLS with a certificate in the system keychain | macOS | | |
| W-1 TLS with an untrusted certificate, then trusted | Windows | | |
| Sleep and wake | macOS | | |
| Sleep and wake | Windows | | |
| Flicker while the light changes slowly | macOS | | |
| Flicker while the light changes slowly | Windows | | |

# Hardware checklist: Home Assistant sensors

**Feature**: home-assistant-sensors
**Covers**: SC-001 to SC-005 and FR-018 and FR-019 of [spec.md](../spec.md), on macOS and Windows, plus the macOS-only checks (local network prompt, Keychain and TLS) and the Windows-only TLS and Credential Manager checks. Protocol and data details are in [contracts.md](../contracts.md).
**Status**: Not run. The owner runs the steps and marks the checkboxes. This file records no results.

## Before you start

Read this section first.

**Hardware and accounts**

- A Home Assistant server on your network. Note its address in your own notes only, never in the Results table.
- In Home Assistant, a user made for the app that is not an administrator. Sign in as that user, open your profile, go to **Security**, and create a long-lived access token. Copy it when Home Assistant shows it.
- A numeric light sensor: an entity with device class `illuminance` or unit `lx`.
- A yes-or-no presence sensor, for example an occupancy, motion or presence binary sensor. An input boolean helper also works for the presence steps.
- For FR-018 and FR-019: a laptop with its built-in screen, and at least one external monitor that the app controls.
- Optional: a fake Home Assistant server (`tools/tests/ha-test-server.mjs`), if your checkout has it, for a test that needs a value your real sensors cannot give. Say so in the Results notes.

**Before the first test**

1. Quit the app.
2. If it exists, copy the settings file to a folder outside the app's folder. Keep the copy until the checklist is done.
   - macOS: `~/Library/Application Support/TelaVivaOLED/settings.json`
   - Windows: `%LOCALAPPDATA%\TelaVivaOLED\settings.json`
3. Note each monitor's brightness from its own on-screen menu.
4. Use the token created for this checklist, for the non-administrator user. Do not use your main account's token.
5. Build and run the app from the `home-assistant-sensors` branch, as described in `packaging/macos/` or `packaging/windows/`.

**Names used in this checklist**

- Settings page: **Sensors** (pt-BR: **Sensores**).
- Server section: **Connect to Home Assistant**, **Address**, **Access token**, **Test connection** and **Remove server**.
- Add sensor dialog: **Search by name, value or ID**, **Show all** and **Type an entity ID**.
- **Brightness source**, on the **Automatic brightness** page: Off, Laptop screen, Sensor.
- **Presence source**, on the **Protection** page: Camera, Sensor, Camera and sensor.
- Mapping points: **Use the current light…** and **Add a value**.

**How to run a section**

- Run the steps in order.
- Each section ends with checkboxes. Tick only the platform you ran.
- If a step does not match the expected result, write what you saw in the Results table and go on.

---

## SC-001: Connection test succeeds within 5 seconds

Criterion: with a correct address and token, the connection test succeeds within 5 seconds on a local network.

Steps:

1. Open **Settings**, then the **Sensors** page. If a server is saved, remove it with **Remove server**.
2. Turn on **Connect to Home Assistant**. Enter the address and the access token.
3. If the address starts with `http`, check that the notice about the unencrypted token appears.
4. Start a timer, press **Test connection**, and stop the timer when the result shows success.

Expected:

- The test reports success within 5 seconds.
- Write the measured time in the Notes.

**Done**

- [ ] macOS
- [ ] Windows

---

## SC-002: A light sensor is found by name and added without typing

Criterion: a user finds a light sensor in the list by the name shown in Home Assistant, and adds it without typing.

Steps:

1. On the **Sensors** page, choose **Add sensor**. Check that each row shows the friendly name, the current value with its unit, and the entity ID.
2. In **Search by name, value or ID**, type part of the sensor's name as Home Assistant shows it. Check that the sensor is listed.
3. Select the sensor. Check that the name field is already filled with the name from Home Assistant, and that no type or value has to be chosen.
4. Choose **Add**. Check that the sensor shows its live value on the page.
5. Check that you typed nothing except the search text.

Expected:

- The light sensor is found and added by its Home Assistant name.
- No entity ID or type had to be typed.

**Done**

- [ ] macOS
- [ ] Windows

---

## SC-003: A change in Home Assistant reaches the app within 2 seconds

Criterion: a change in Home Assistant reaches the app within 2 seconds.

Steps:

1. With the light sensor added (SC-002), watch its value on the **Sensors** page.
2. Change the light in a way that changes the sensor's state, such as covering or lighting the sensor. Start a timer at the moment you make the change.
3. Stop the timer when the value on the page changes. Write the time in the Notes.
4. Repeat with the presence sensor: change its state in Home Assistant, for example by toggling an input boolean helper, and time the change on the page.

Expected:

- Each change reaches the page within 2 seconds.

**Done**

- [ ] macOS
- [ ] Windows

---

## SC-004: Idle traffic is at most one small message pair every 30 seconds

Criterion: with the feature idle (no value changing), the app exchanges at most one small message pair every 30 seconds.

Steps:

1. Turn on the connection and wait until the **Sensors** page shows connected. Do not change any sensor.
2. Capture the traffic between the computer and the server's port for 2 minutes with a packet capture tool you trust, such as Wireshark.
3. Count the messages. The expected idle pattern is one ping from the app and one answer from the server every 30 seconds.
4. If the address uses `https`, the messages are encrypted: count the packets to the server's port instead, and say so in the Notes.

Expected:

- At most one small ping and answer every 30 seconds.
- No other traffic while no value changes.

**Done**

- [ ] macOS
- [ ] Windows

---

## SC-005: No log line contains the token, the address, entity IDs, names or values

Criterion: no log line contains the token, the address, entity IDs, names or values.

Steps:

1. Run the app with the connection on, and change a sensor value so that the app logs its activity.
2. Search the app's logs for the token, the address, one entity ID, one sensor name and one value you saw. Write these values in your own notes, not in the Results table.
   - macOS, in Terminal: `/usr/bin/log show --last 1h --predicate 'subsystem == "com.telaviva.oled"' | grep -F "VALUE"`
   - Windows, in PowerShell: `Get-ChildItem "$env:LOCALAPPDATA\TelaVivaOLED" -File | Select-String -SimpleMatch -Pattern "VALUE"`
   - Replace `VALUE` with each value. Each command must print nothing.
3. Search the app's settings folder for the token only. The address and the entity IDs are expected in `settings.json`; the token is not.
   - macOS: `grep -rF "TOKEN" "$HOME/Library/Application Support/TelaVivaOLED/"`
   - Windows: `Get-ChildItem "$env:LOCALAPPDATA\TelaVivaOLED" -File | Select-String -SimpleMatch -Pattern "TOKEN"`

Expected:

- No log line contains the token, the address, an entity ID, a name or a value.
- The token is in no file of the app's folder.

**Done**

- [ ] macOS
- [ ] Windows

---

## FR-018: Automatic brightness is off while a monitor follows a working sensor

Criterion: while a monitor follows a working sensor, the app's automatic brightness (following the laptop screen) is off for that monitor.

Steps:

1. On **Automatic brightness**, set **Brightness source** to **Laptop screen**. Calibrate one external monitor against the laptop screen, and check that the monitor follows the laptop screen.
2. Set **Brightness source** to **Sensor**. For that monitor, choose the light sensor and add two points, with **Use the current light…** and **Add a value**.
3. Check that the monitor follows the sensor, and that the popup says **Follows a sensor**.
4. Change the laptop screen brightness. Check that the monitor does not follow it while the sensor works.
5. Note that the app does not change the laptop's own adaptive brightness or the monitor's menu settings.

Expected:

- The monitor follows the sensor, not the laptop screen, while the sensor works.

**Done**

- [ ] macOS
- [ ] Windows

---

## FR-019: The monitor returns after 30 seconds unavailable or after removal, and follows the sensor again

Criterion: when the sensor stays unavailable for 30 seconds, or is removed, the monitor returns to how it worked before the sensor source was chosen. When the sensor returns, the monitor follows it again.

Steps:

1. Continue from FR-018 with the monitor following the sensor.
2. Make the sensor unavailable: stop the Home Assistant server, or unplug the network. Note the time.
3. Wait 20 seconds. Check that the monitor still keeps its brightness.
4. Wait until 30 seconds have passed. Check that the monitor returns to how it worked before **Sensor** was chosen: on a laptop with the monitor calibrated, it follows the laptop screen; otherwise it stays under manual control at its last brightness. Check that the popup shows **Sensor unavailable, following the laptop screen** or **Sensor unavailable, manual control**.
5. Restore the server or the network. Check that the monitor follows the sensor again and that the fallback text disappears.
6. Remove the light sensor with **Remove** on the **Sensors** page, and confirm. Check that the monitor does not wait 30 seconds. With **Laptop screen** chosen before and the monitor calibrated, it follows the laptop screen at once, and the popup shows **Follows the Laptop screen** (**Follows the MacBook screen** on macOS). Otherwise it stays under manual control at its last brightness, and the popup shows no sensor caption.
7. Add the light sensor again, and check that the monitor follows it again.

Expected:

- The monitor keeps its brightness for 30 seconds, then returns to its earlier behavior.
- A removed sensor, or a monitor left with no sensor or fewer than two points, returns the monitor at once, without the 30 seconds.
- After the sensor returns, or is added again, the monitor follows it.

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
3. Open **Sensors**. Turn on **Connect to Home Assistant** and run **Test connection**.
4. When macOS asks whether TelaViva OLED can find devices on your local network, click **Allow**.
5. Check that the test reports success and that the page shows connected.

Expected:

- The permission prompt appears before the app reaches the server on the local network. If it does not appear and the connection works, write that in the Notes.
- After you allow access, the test succeeds.

**Done**

- [ ] macOS

### M-2. Local network permission: refuse

Steps:

1. In System Settings, open Privacy & Security, then Local Network. Turn off the TelaViva OLED switch, if it is listed.
2. Quit the app, and start it again. Open **Sensors** and run **Test connection**.
3. When the prompt appears, click **Don't Allow**.
4. Read the message on the **Sensors** page, and copy its wording into the Notes.
5. Check that the connection is not connected and that the sensors show no value.
6. Check that no screen dims, the session stays unlocked, and no screensaver starts.
7. In System Settings, turn the TelaViva OLED switch on. Wait up to 60 seconds. If the connection does not return, quit the app, start it again, and write that in the Notes.

Expected:

- The test fails, and the message names local network access.
- No screen dims, locks or starts the screensaver because of the refusal.
- The connection returns after access is allowed.

**Done**

- [ ] macOS

### M-3. Keychain prompt after a rebuild or update

Preconditions: the access token is saved (see M-4, step 1).

Steps:

1. Rebuild the app from the branch, or install an updated build over the old one.
2. Start the app and turn the connection on.
3. If macOS asks to use the token from the Keychain, copy the prompt text into the Notes. Click **Allow** (or **Always Allow**).
4. Check that the connection works with the saved token. You should not need to type the token again.
5. Quit the app, and start it again. Write in the Notes whether the prompt appears again.
6. Optional: on a later prompt, click **Deny**. Write in the Notes what the app shows and does.

Expected:

- The Keychain prompt appears after the rebuild or update.
- After you allow it, the saved token is used and the connection works.

**Done**

- [ ] macOS

### M-4. The token is kept in the Keychain only

Steps:

1. On the **Sensors** page, enter the address and the token, and turn the connection on. Wait for connected.
2. Open Keychain Access and search for `com.telaviva.oled.homeassistant`. Check that the entry exists.
3. Search the app's folder for the token, as in SC-005, step 3. Check that it prints nothing.
4. Remove the server on the **Sensors** page. Search Keychain Access again. Check that the entry is gone.

Expected:

- The entry exists while the server is saved, and is gone after **Remove server**.
- The token is in no file of the app's folder.

**Done**

- [ ] macOS

### M-5. TLS with a certificate added to the system keychain

Preconditions: a Home Assistant server reached by `https`, whose certificate names the host you enter, signed by a CA that macOS does not trust. You need the server's CA certificate file and an administrator password.

Steps:

1. On the **Sensors** page, enter the `https` address and the token.
2. Run **Test connection**. Check that it reports that the certificate is not trusted, and that the app does not connect.
3. Check that the page has no option that skips the certificate check.
4. Open Keychain Access. Import the server's CA certificate into the **System** keychain, open its trust settings, and set **Always Trust**.
5. Run **Test connection** again. Check that it reports success, and turn the connection on. Check that it shows connected.
6. Delete the certificate from the **System** keychain.
7. Run **Test connection** again. Check that it reports that the certificate is not trusted.

Expected:

- With the certificate not trusted, the test reports it and the app does not connect.
- With the certificate trusted in the System keychain, the test succeeds and the connection works.
- After the certificate is deleted, the not-trusted result returns.

**Done**

- [ ] macOS

---

## Windows only: TLS certificate trust and Credential Manager

These checks run on Windows only. Each one has its own checkbox.

### W-1. TLS with an untrusted certificate, then trusted

Preconditions: a Home Assistant server reached by `https`, whose certificate names the host you enter and is signed by a CA that Windows does not trust. You need the server's CA certificate file and permission to import certificates into the Windows certificate store.

Steps:

1. On the **Sensors** page, enter the `https` address and the token.
2. Run **Test connection**. Check that it reports the certificate error, and that it does not connect.
3. Turn the connection on. Check that the connection does not show connected.
4. Open the Windows certificate manager (`certmgr.msc`). Import the server's CA certificate into **Trusted Root Certification Authorities**.
5. Run **Test connection** again. Check that it reports success, and turn the connection on. Check that it shows connected.
6. Remove the test CA certificate from **Trusted Root Certification Authorities**.

Expected:

- With the certificate untrusted, the test shows the certificate error and the app does not connect.
- After the certificate is trusted, the test succeeds and the connection works.

**Done**

- [ ] Windows

### W-2. The token is kept in Credential Manager only

Steps:

1. On the **Sensors** page, enter the address and the token, and turn the connection on. Wait for connected.
2. Open Credential Manager and look for the generic credential whose name starts with `TelaVivaOLED/homeassistant/`. Check that it exists.
3. Search the app's folder for the token, as in SC-005, step 3. Check that it prints nothing.
4. Remove the server on the **Sensors** page. Check that the credential is gone from Credential Manager.

Expected:

- The credential exists while the server is saved, and is gone after **Remove server**.
- The token is in no file of the app's folder.

**Done**

- [ ] Windows

---

## End of the checklist

1. Quit the app.
2. Copy back the settings file you saved in **Before you start**, to the path given there.
3. Remove the server on the **Sensors** page, so that its token entry is deleted.
4. In Home Assistant, delete the access token created for this checklist.
5. On macOS, delete the test certificate from the **System** keychain, if it is still there.
6. Stop the fake Home Assistant server, if it was running.
7. Set each monitor back to the brightness you noted at the start.

---

## Results

Write Pass, Fail or Not run in the Result column. Write measured times and notice wording in Notes. Never write a token, an address, an entity ID or a name in this table.

| Item | Platform | Result | Notes |
|---|---|---|---|
| SC-001 Connection test succeeds within 5 seconds | macOS | | |
| SC-001 Connection test succeeds within 5 seconds | Windows | | |
| SC-002 Light sensor found by name and added without typing | macOS | | |
| SC-002 Light sensor found by name and added without typing | Windows | | |
| SC-003 Change in Home Assistant reaches the app within 2 seconds | macOS | | |
| SC-003 Change in Home Assistant reaches the app within 2 seconds | Windows | | |
| SC-004 Idle traffic at most one message pair every 30 seconds | macOS | | |
| SC-004 Idle traffic at most one message pair every 30 seconds | Windows | | |
| SC-005 No log line with token, address, entity IDs, names or values | macOS | | |
| SC-005 No log line with token, address, entity IDs, names or values | Windows | | |
| FR-018 Automatic brightness is off while a monitor follows a sensor | macOS | | |
| FR-018 Automatic brightness is off while a monitor follows a sensor | Windows | | |
| FR-019 Return after 30 seconds unavailable or removal, then follow again | macOS | | |
| FR-019 Return after 30 seconds unavailable or removal, then follow again | Windows | | |
| M-1 Local network permission: accept | macOS | | |
| M-2 Local network permission: refuse | macOS | | |
| M-3 Keychain prompt after rebuild or update | macOS | | |
| M-4 Token kept in the Keychain only | macOS | | |
| M-5 TLS with a certificate in the system keychain | macOS | | |
| W-1 TLS with an untrusted certificate, then trusted | Windows | | |
| W-2 Token kept in Credential Manager only | Windows | | |

# Tasks: Code review — home-assistant-sensors

**Branch**: home-assistant-sensors **Context**: specs/archived/home-assistant-sensors/ **Target**: branch home-assistant-sensors, 178 files **Base**: main @ 9a2123e **Head**: 2ed554a **Reviewed**: 2027-01-01 **Status**: In Progress ⏰ (27 of 29 done; T012 open, T021 dropped)

## Summary

Verdict: ship after fixes. There are no Critical or High findings. The change does what the context asks for the Home Assistant sensor source, with two requirement gaps: FR-007 (a refused token is sent again after the connection is switched off and on, and when Add sensor opens; T003, T007) and FR-019 (a monitor whose sensor is removed does not return to laptop following; T001). The other Medium items are a hold that never releases at exactly 10.0 points (T002), the Windows Add sensor search and its row rebuilds (T004), input lost on the Windows Sensors page (T005), and missing tests for token handling and session branches (T024 to T026). This is a static review: nothing was built, run or tested on this PC, and Swift cannot be built on this PC; the macOS side was compiled and run by CI run 53186697859.

| Severity | Count |
|---|---|
| Critical | 0 |
| High | 0 |
| Medium | 8 |
| Low | 21 |
| Info | 5 |

Medium and Low count the tasks below by severity. Info counts the items under Needs Verification and Not Flagged.

Requirement fit:

| Criterion | Status | file:line |
|---|---|---|
| FR-001 off by default, no connection when off | Met | crates/telaviva-core/src/ha/session.rs:501-505 |
| FR-002 host, host:port or URL; http and 8123 by default | Met | crates/telaviva-core/src/ha/url.rs:19-44 |
| FR-003 token only in the credential store, keyed by address | Met (redirect case unverified, T012) | native/windows/TelaViva/Host/SensorService.cpp:90-115; native/macos/TelaViva/SensorPasswordStore.swift:24-44 |
| FR-004 http warning | Met | native/windows/TelaViva/SensorsPage.xaml.cpp:222-226 |
| FR-005 system certificate checks, no skip | Met | native/windows/Platform/WebSocketTransport.cpp:313; native/macos/TelaViva/HaTransport.swift:91-97 |
| FR-006 read only | Met | crates/telaviva-core/src/ha/session.rs:637, 647, 659, 794 |
| FR-007 no retry after a refused token | Partial (T003, T007) | crates/telaviva-core/src/ha/session.rs:369; native/windows/TelaViva/AddSensorDialog.xaml.cpp:204 |
| FR-008 retry; dead connection within 40 s | Met | crates/telaviva-core/src/ha/session.rs:16-22, 798-821, 927-940 |
| FR-009 token help | Met | native/windows/TelaViva/SensorsPage.xaml.cpp:242; native/macos/TelaViva/SensorsView.swift:218 |
| FR-010 to FR-014 entity list, filter, search, typed ID, prefilled name | Met | crates/telaviva-core/src/ha/browse.rs:77-126; native/windows/TelaViva/AddSensorDialog.xaml.cpp:310-458; native/macos/TelaViva/AddSensorView.swift:35-221 |
| FR-015 person and device_tracker present only at home | Met | crates/telaviva-core/src/ha/session.rs:192-201 |
| FR-016 mapping and presence rules kept | Met | crates/telaviva-core/src/sensors/mod.rs:213-257 |
| FR-017 unavailable, missing, lost, unknown | Met (shown as "waiting" after a lost connection) | crates/telaviva-core/src/ha/session.rs:173-188, 862-864; crates/telaviva-core/src/sensors/mod.rs:372-374 |
| FR-018 app automatic brightness off while following | Met | crates/telaviva-core/src/core.rs:2585-2590 |
| FR-019 return after 30 s unavailable or removal | Partial (removal, T001) | crates/telaviva-core/src/core.rs:2586 |
| FR-020 MQTT removed, other settings survive | Met | crates/telaviva-core/tests/sensor_settings_contract.rs:585 |
| SC-001 test succeeds within 5 s | Not verifiable statically | owner hardware checklist |
| SC-002 to SC-005 | Met by design, not timed | crates/telaviva-core/src/ha/browse.rs:77-96; crates/telaviva-core/src/ha/session.rs:783-796 |
| Screen strings, en-US and pt-BR, both platforms | Met | native/windows/TelaViva/Strings; native/macos/TelaViva/Localization.swift |
| Constraints: no new dependency, version 0.3.0 | Met (Rust 1.75 not compiled) | Cargo.lock |

Units or checks that could not be completed, and why:

- Nothing was built, run or tested on this PC: no cargo test, no Swift build (macOS cannot be built on this PC; the macOS side was compiled and run by CI run 53186697859), no run against a fake or real server, no screen or hardware check. Rust 1.75 was not compiled.
- SC-001 needs the owner's hardware checklist.
- IntelliJ inspections returned empty lists for the Rust, Swift, C++, XAML and shell files, so those files have no diagnostic coverage (see Diagnostics Coverage).
- Not traced: the effects the core returns for the disabling configure (T020), whether an eligible monitor can report no brightness (T010), whether the core refuses sensor_calibration (T021), whether the system WebSocket follows a redirect (T012), and the lag of the Windows search (T004).

## Phase 1: Medium ✅

- [x] T001 [Medium] Return a monitor to laptop following when its sensor is removed or not configured, except while calibrating, in crates/telaviva-core/src/core.rs (follow_target, 2585-2590).
  - Problem: A monitor whose sensor is removed, while the sensor source stays on, is left under manual control even with laptop following on. The same happens to a monitor whose sensor source is on but has no sensor bound.
  - Why (trace): Both shells clear the monitor's sensor and curve on removal and leave the sensor source on (native/windows/Platform/SensorSettings.cpp:252-263; native/macos/TelaViva/SensorSettings.swift:444-456). The source then returns NotConfigured with no percent (crates/telaviva-core/src/sensors/mod.rs:269-271), and follow_target gives the laptop target only for Off or Fallback (core.rs:2586-2589), so the target is None. FR-019 (specs/archived/home-assistant-sensors/spec.md:54), hardware checklist step 6 (specs/archived/home-assistant-sensors/validation/hardware-checklist.md:200) and docs/user-guide.md:302 all expect the return. The decision taken: FR-019 governs.
  - Fix direction: In follow_target, when the sensor is removed or not configured and the monitor is not calibrating, give the laptop target while ambient_follow_enabled is on; the sensor source stays on. This also changes the "none" expectation pinned at crates/telaviva-core/tests/sensor_follow_contract.rs:468-469 for a monitor that never had a sensor, so update that pin with the same change. With the code fixed, docs/user-guide.md:302 matches and needs no edit.
  - Verify: New contract test in crates/telaviva-core/tests/sensor_follow_contract.rs: laptop follow on, sensor source on, follow the sensor, remove it, assert follow_active is laptop. Add the calibrating case, which must give no laptop target. Run cargo test -p telaviva-core --test sensor_follow_contract.

- [x] T002 [Medium] Release a hold at exactly 10.0 points and stop the 1 s tick, in crates/telaviva-core/src/sensors/follow.rs (release test 279; next_tick_in 195-208).
  - Problem: A hold whose mapped sensor value settles exactly 10.0 points from the held value never releases, and the 1 s sensor tick keeps running while the value stays there.
  - Why (trace): next_tick_in asks for a tick while |input - held_at| >= RELEASE_GAP (follow.rs:195-208), but the release tests the filtered value (follow.rs:279). At a 1 s step the filter factor is exp(-0.5) = 0.607, so in f64 the filtered value stops one ulp short of the input (follow.rs:268) and filtered - held_at stays just under 10.0. A double-precision simulation (held 40, input 50; also 60/50, 30/40, 50/60) never released in 100000 steps. No Rust test was run.
  - Fix direction: Make the release test and the tick test agree, for example snap the filter to the input once the difference is negligible, or compare with a small tolerance in both places.
  - Verify: Boundary tests in follow.rs with the identity curve, upward and downward: hold at 40, feed 50 once a second for 120 s, expect Following and no further ticks; hold at 50, feed 40, expect the same. Run cargo test -p telaviva-core follow.

- [x] T003 [Medium] Keep a refused token across switching the connection off and on, in crates/telaviva-core/src/ha/session.rs (same_config 358-360; install 369-395; refused 372 and 678-680).
  - Problem: Turning "Connect to Home Assistant" off and on again clears the memory of a refused token, so the same refused token is sent again with no address or token change and no test (FR-007).
  - Why (trace): auth_invalid sets refused (session.rs:678-680). Off sends configure with enabled false and an empty token (native/windows/TelaViva/Host/SensorService.cpp:195; native/macos/TelaViva/SensorService.swift:161-168). same_config compares the whole ServerSettings, including enabled and the token (session.rs:358-360), so configure calls install (session.rs:391-393), which sets refused to false (session.rs:372). On connects and sends the same token (session.rs:395, 637). Each toggle is one more failed login toward a Home Assistant IP ban.
  - Fix direction: Remember the refused (url, token) pair separately from enabled, so the blank token of a disabled configuration does not erase it.
  - Verify: Contract test: refused, off, on, and no open. Place it beside a_refused_token_never_retries_until_the_configuration_changes (crates/telaviva-core/src/ha/mod.rs:955). Run cargo test -p telaviva-core.

- [x] T004 [Medium] Windows Add sensor search: Unicode case-insensitive, the same fields as macOS, filter moved to Platform/ with a test, rows not rebuilt per keystroke, in native/windows/TelaViva/AddSensorDialog.xaml.cpp (lowered 54-61; visibleCandidates 308-324; rebuildList 159-163 and 294-306; makeRow 326-367).
  - Problem: Windows ignores case only for ASCII letters, so the query "área" does not find a sensor named "Área". Windows also searches the unit, which macOS does not. Every keystroke clears the list and builds the XAML rows of every match again.
  - Why (trace): lowered() applies std::tolower byte by byte and leaves multi-byte UTF-8 as it is; visibleCandidates uses it on the query, name, entity ID and value (AddSensorDialog.xaml.cpp:310-319). macOS uses range(of:options:.caseInsensitive) (native/macos/TelaViva/AddSensorView.swift:40-44) and searches only the state text (:43); Windows also searches the unit (valueLine(), AddSensorDialog.xaml.cpp:115-123 and 319). TextChanged calls rebuildList (159-163, 294-306), which calls makeRow for each match (326-367: a Grid, a StackPanel, three TextBlocks, two ColumnDefinitions). With Show all on and up to 1000 entities, that creates thousands of XAML objects per keystroke on the UI thread.
  - Fix direction: Use a Unicode case-insensitive comparison (for example FindNLSStringEx with LINGUISTIC_IGNORECASE, or lowering the UTF-16 text with the invariant locale). Search the same fields as macOS: name, entity ID and state text, without the unit. Move the filter to native/windows/Platform/ as a pure function. Build the rows once per list and filter which ones are shown (or use an ItemsSource with a DataTemplate), and precompute the lowercase search keys.
  - Verify: Unit test of the filter in Platform/: "área" matches "Área"; a case-insensitive match on each of the three fields; the Show all filter. Manual: type "área" in the dialog with a sensor named "Área". The lag with about 800 entities was not measured (see Needs Verification).

- [x] T005 [Medium] Windows Sensors page: keep a typed token and an invalid address, in native/windows/TelaViva/SensorsPage.xaml.cpp (LostFocus 232; onTokenCommit 495-500; readServerFields 435-447).
  - Problem: Windows clears the typed token before checking that an address is saved, so a token typed first is lost. It also replaces a blank or invalid address with the saved one, so the typed text is lost. macOS keeps both.
  - Why (trace): In first-time setup, LostFocus calls onTokenCommit (232), which clears the token box (495) and then shows sensors.needAddress (496-500). readServerFields replaces an invalid or blank address with the saved one (435-447). macOS guards the empty address before clearing (native/macos/TelaViva/SensorsView.swift:380-384) and keeps the invalid address text (:348-350). Home Assistant shows a long-lived token only once, so a lost token means creating a new one.
  - Fix direction: Clear the token box only after a successful save, and leave a refused address in the box, as macOS does.
  - Verify: Manual on Windows: with no address saved, paste a token and tab out; the token must stay. Type an invalid address and press Enter; the text must stay.

**Checkpoint**: ✋ Run the related specs only: cargo test -p telaviva-core for the follow, session and sensor_follow_contract targets; the Windows tests for the touched files; the macOS tests on a Mac. Run lint and typecheck for the changed files. Never the full suite.

## Phase 2: Low and conventions ⏳

- [x] T006 [Low] Stop both Add sensor dialogs from polling browse_list once the browse is connected or failed, in native/windows/TelaViva/AddSensorDialog.xaml.cpp (timer 205-207; compare 227-241) and native/macos/TelaViva/AddSensorView.swift (timer 256-258; compare 270-275).
  - Problem: Both dialogs re-read the whole entity list every second, although the list cannot change after the first complete answer.
  - Why (trace): The browse session is one-shot and closes after the list (crates/telaviva-core/src/ha/session.rs:730-737). The dialog timers keep calling browse_list (AddSensorDialog.xaml.cpp:205-207; AddSensorView.swift:256-258). Each call rebuilds and serializes up to 1000 entities (crates/telaviva-core/src/ha/browse.rs:53-55; ha/mod.rs:230-244), and the shell parses them and compares them with the previous list (AddSensorDialog.xaml.cpp:227-241; AddSensorView.swift:270-275).
  - Fix direction: Stop the timer once the state is connected or failed, on both platforms.
  - Verify: Count browse_list events in a driver test after a connected answer; expect none on both platforms.
  - Done: the final-answer decision is a pure function on each platform, with tests: browseAnswerIsFinal (native/windows/Platform/SensorListFilter.h, tested in native/windows/Tests/sensor_list_filter.cpp) and SensorEntityFilter.browseStateIsFinal (native/macos/TelaViva/SensorEntityFilter.swift, tested in native/macos/Tests/SensorEntityFilterTests.swift). The macOS part is confirmed by CI run 53186697859. The driver test that counts browse_list calls (Verify) is still not in the tree.

- [x] T007 [Low] Do not start an Add sensor browse with a token the server just refused, in native/windows/TelaViva/AddSensorDialog.xaml.cpp (204) and native/macos/TelaViva/AddSensorView.swift (255).
  - Problem: Opening Add sensor after the server refused the token sends the refused token again.
  - Why (trace): The Add button stays enabled after an auth error (native/windows/TelaViva/SensorsPage.xaml.cpp:341). The dialog calls startSensorBrowse with the saved token (AddSensorDialog.xaml.cpp:204; AddSensorView.swift:255). The browse session has its own refused flag, cleared by install (crates/telaviva-core/src/ha/mod.rs:176-177), so each opening is one login attempt. FR-007 allows an attempt when the user asks for a test. Opening the list is not a test request, although specs/archived/home-assistant-sensors/contracts.md:68 calls browse_start "also the connection test".
  - Fix direction: While the main session reports auth for this address, do not start the browse from the dialog; show the refusal and let Test connection lift it. Apply on both platforms.
  - Verify: Fake server with a wrong token: after the main session is refused, open Add sensor twice and count the auth messages; the openings send none.

- [x] T008 [Low] Stop a running connection test and clear its result when the server changes, in native/windows/TelaViva/SensorsPage.xaml.cpp (commitServer 459-483; startTest 553; onTestResult 582-597) and native/macos/TelaViva/SensorsView.swift (364-375).
  - Problem: A running connection test is not stopped when the address changes or the switch is turned off, so the result for the old address is shown under the new one.
  - Why (trace): startTest browses the old address for up to 15 s and leaves the address box and switch enabled (SensorsPage.xaml.cpp:553). commitServer saves the new address without stopping the test (459-483), and onTestResult does not compare addresses (582-597). The browse session is separate from the main session, so it also stays open after the switch goes off. macOS is the same: SensorsView.swift:364-375 does not call connectionTest.stop(), and the last result line stays after an address change.
  - Fix direction: On both platforms, stop the test and clear its result line when a server change is committed, whether the address or the switch changes.
  - Verify: Manual: start a test on an unreachable address, change the address at once, and read the result line. Repeat with the switch turned off.

- [x] T009 [Low] macOS: a browse stopped during the Keychain read must not start, in native/macos/TelaViva/SensorService.swift (startBrowse 89-94 and 197; browseStop 98-100).
  - Problem: A browse session can open after it was stopped, and nothing closes it.
  - Why (trace): startBrowse waits for an asynchronous Keychain read when the address is not cached (SensorService.swift:91-94, 197; native/macos/TelaViva/SensorPasswordStore.swift:66-71). browseStop is only driver?.browseStop() (98-100), with no pending flag. If the page or the sheet closes during the read (native/macos/TelaViva/SensorsView.swift:160; AddSensorView.swift:262-268), the callback calls browseStart, sending the token for a test the user has left. The window is short unless the Keychain shows a prompt. Confidence: needs verification.
  - Fix direction: Keep a browse request counter in SensorService, bump it in browseStop, and skip browseStart when it has moved.
  - Verify: Unit test with a delayed password read: start, stop, complete the read; assert no browse_start. Needs a Mac.

- [x] T010 [Low] Disable "Use the current light" while the monitor brightness is unknown, on both platforms, in native/windows/Platform/SensorPointSession.cpp (end 46-48) and native/macos/TelaViva/SensorPointController.swift (49-50, 74).
  - Problem: On Windows, "Use the current light" followed by Cancel does not restore the monitor when its brightness was unknown. On macOS the same case writes 50 instead.
  - Why (trace): brightnessPercent returns nothing when the channel has no observed and no raw value (native/windows/TelaViva/Host/AppController.cpp:2332-2333), so remembered_ is empty (SensorPointSession.cpp:20). The slider starts at a fallback and moves the monitor (native/windows/TelaViva/SensorPointDialog.xaml.cpp:158-165, 199-205), and end restores only when a value was remembered (SensorPointSession.cpp:46-48). macOS falls back to 50 and writes that 50 on Cancel (SensorPointController.swift:49-50, 74), a level the monitor never had.
  - Fix direction: Disable "Use the current light" while the brightness is unknown, on both platforms: the macOS enable rule is at native/macos/TelaViva/SensorMappingView.swift:100, the Windows one at native/windows/TelaViva/AutomaticBrightnessPage.xaml.cpp:615. With the action disabled, Cancel never has an unknown level to restore.
  - Verify: Windows: native test of SensorPointSession with a monitor that returns no brightness (native/windows/Tests/sensor_point_session.cpp). macOS: SensorPointControllerTests with controls that return no brightness; the action must be disabled. Check first whether an eligible monitor can report no brightness (not traced).

- [x] T011 [Low] Reset an armed lock when the presence source changes, in crates/telaviva-core/src/core.rs (update_settings; sync 1403-1408; arming 1318 and 1462; camera absence 1099-1112) and crates/telaviva-core/src/lock.rs (158-164, 228-230, 318-319). Confirm with a test first.
  - Problem: An armed lock keeps a timestamp from the sensor clock after the presence source changes to Camera (or back), so the lock delay is skipped or never elapses.
  - Why (trace): A sensor absence arms the lock with the sensor uptime clock (core.rs:1462, 1318; lock.rs:228-230). update_settings does not reset the lock, so Armed survives sync when camera_mode() is face (core.rs:1403-1408; lock.rs:158-164). The next camera absence passes a wall-clock time (core.rs:1099-1112), delay_elapsed(uptime, wall) is then true at once (lock.rs:318-319), and the lock is requested without the configured delay. It needs a source change within the delay while dimmed, followed by an absent camera sample.
  - Fix direction: Write the test below first and confirm the failure. Then return an Armed stage to Idle when presence_source or the bound sensor changes.
  - Verify: Core test: arm with the sensor source, switch to camera, send one absent sample; expect the stage armed, not requested. It must fail before the fix. Run cargo test -p telaviva-core.

- [ ] T012 [Low] Verify that neither WebSocket follows an HTTP redirect on the handshake, and fix it if one does, in native/windows/Platform/WebSocketTransport.cpp (322) and native/macos/TelaViva/HaTransport.swift (handshake setup, next to 91-97).
  - Problem: Neither transport sets a redirect policy, and it is not known from the repo whether the system WebSocket follows a redirect on the handshake.
  - Why (trace): If it did, the auth message (crates/telaviva-core/src/ha/session.rs:637) would reach the redirect target, against FR-003.
  - Fix direction: Test each platform. If a platform follows the redirect, refuse redirects on that platform's handshake so the connection fails.
  - Verify: Fake server answers the upgrade with 302 to a second listener on 127.0.0.1. The second listener must receive no auth message. Run it on Windows and on a Mac.
  - Partly resolved. Windows: MessageWebSocket follows a 302 whose Location is http:// (verified with the fake server's --redirect: the second server received the auth message); a ws:// Location fails. The WinRT API has no redirect control, so closing this needs a transport rewrite on WinHTTP. Left open as a known limitation (see ADR 0061). macOS: covered by the redirect scenario in native/macos/Tests/HaEndToEndTests.swift, confirmed by CI run 53186697859.

- [x] T013 [Low] Curve brightness is a whole percent on both platforms, in native/macos/TelaViva/SensorMappingView.swift (parse 198-207; 202) and native/windows/TelaViva/SensorPointDialog.xaml.cpp (formatter 173-175; stored value 128).
  - Problem: A typed curve brightness with decimals is refused on macOS and accepted on Windows. "42.5" leaves Save disabled on macOS; Windows accepts it and stores the raw value. The contract only says "1 to 100".
  - Why (trace): macOS parses with Int(...) (SensorMappingView.swift:198-207). Windows gives the NumberBox a formatter with fractional increments (SensorPointDialog.xaml.cpp:173-175) and stores the raw value (:128).
  - Fix direction: Pick one rule (a whole percent is what both sliders produce) and apply it on both platforms.
  - Verify: Type 42.5 as the monitor brightness in "Add a value" on each platform; each platform has a test for the rule.
  - Done: wholePercent moved from SensorPointDialog.xaml.cpp to native/windows/Platform/SensorSettings and is tested in native/windows/Tests/sensor_settings.cpp (sensor_settings_curve_brightness_is_a_whole_percent); the dialog uses it for both of its checks. macOS has no change here: its rule and test are in native/macos/Tests/SensorSettingsTests.swift:583-593, confirmed by CI run 53186697859.

- [x] T014 [Low] macOS: an empty message takes the same path as Windows, in native/macos/TelaViva/HaDriver.swift (286-295; comment 287) and native/windows/Platform/HaDriver.cpp (300-309).
  - Problem: macOS reports an empty message as protocol, but the core drops that code and records closed, while Windows records protocol. The status text differs, and the comment at HaDriver.swift:287 is false.
  - Why (trace): HaDriver.swift:286-295 calls endRefused(code: "protocol"). transport_code has no protocol entry (crates/telaviva-core/src/ha/session.rs:912-922), so on_closed falls back to closed or unreachable (session.rs:550-555). Windows passes the empty text to the core (HaDriver.cpp:300-309), where a non-JSON message aborts with protocol (session.rs:597-598).
  - Fix direction: On macOS, hand the empty message to the core (or drop the special case) so both platforms take the same path.
  - Verify: tools/tests/test-ha-driver.sh with a real-core case that asserts the protocol error. The stub bridge does not count.

- [x] T015 [Low] Add sensor listing line and heading, in native/windows/TelaViva/AddSensorDialog.xaml.cpp (254-258; 269-272; 146), native/windows/TelaViva/AddSensorDialog.xaml (20-22), and native/macos/TelaViva/AddSensorView.swift (52-55; 63-65; 121-127).
  - Problem: The listing line differs between platforms in severity and in the empty state. A truncated list is a neutral caption on both platforms, but the styleguide requires a warning. Windows has no visible "Sensors found" heading.
  - Why (trace): Windows shows every listing error, including subscribe_denied, as an Error (AddSensorDialog.xaml.cpp:254-258); macOS shows subscribe_denied as a warning, though its comment claims parity (AddSensorView.swift:52-55). Windows shows "No sensor found." when the filters hide every row (AddSensorDialog.xaml.cpp:269-272); macOS shows it only when the server list is empty (AddSensorView.swift:63-65), so a search with no match gives a blank list and no text. "Only part of the list is shown" is a neutral caption (AddSensorView.swift:121-125; AddSensorDialog.xaml:21-22), but docs/styleguide.md:173 requires a warning. The Windows ListView has no Header (AddSensorDialog.xaml:20), while docs/styleguide.md:173 says the list is headed "Sensors found" and macOS has that header (AddSensorView.swift:126-127).
  - Fix direction: Windows: a warning for subscribe_denied. Both platforms: a warning for a truncated list (StatusLabel kind warning on macOS; a Warning InfoBar or status line on Windows). Empty notice when no row is visible: test visibleEntities.isEmpty on macOS. Windows: set EntityList().Header to the same localized string macOS uses for its header.
  - Verify: tools/tests/ha-test-server.mjs with a refused subscription; search with text that matches nothing; a list that the core truncates.

- [x] T016 [Low] Show a spinner while the connection test runs, on both platforms, in native/windows/TelaViva/SensorsPage.xaml.cpp (551) and native/macos/TelaViva/SensorsView.swift (251-252).
  - Problem: The "Testing..." state is a neutral status line with a dot and no spinner.
  - Why (trace): docs/styleguide.md:114 says a loading state has no dot and a spinner stands in for it, as on the About page. Windows calls UpdateStatusLine with Neutral (SensorsPage.xaml.cpp:551); macOS uses StatusLabel kind neutral (SensorsView.swift:251-252).
  - Fix direction: Show ProgressRing (Windows) or ProgressView (macOS) beside the text while the test runs.
  - Verify: Press Test connection against an address that does not answer; the spinner shows while testing and goes away with the result.

- [x] T017 [Low] macOS: use tabular digits for live values, in native/macos/TelaViva/SensorMappingView.swift (261), AddSensorView.swift (159-160, 176) and SensorsView.swift (489-494).
  - Problem: Live sensor values and "Received N s ago" do not use tabular digits.
  - Why (trace): docs/styleguide.md:54 requires monospacedDigit() for values that change (numbers and durations). The same view already applies it at SensorMappingView.swift:119 and :272.
  - Fix direction: Add .monospacedDigit() to those texts.
  - Verify: Watch a changing value on the Sensors page; the digits keep their width.

- [x] T018 [Low] Show sensor values with the app language's decimal separator, in native/windows/TelaViva/Host/SensorPageSupport.cpp (formatSensorNumber 59-79; used at 86), native/windows/TelaViva/AutomaticBrightnessPage.xaml.cpp (223, 578), native/windows/TelaViva/SensorPointDialog.xaml.cpp (236-237), and native/macos/TelaViva/SensorSettings.swift (numberText 585-595; editText 610-613).
  - Problem: In pt-BR, sensor values show a decimal point, while the edit fields of the same screens use a comma.
  - Why (trace): formatSensorNumber uses a C-locale stream. It is used for the Sensors page value (SensorPageSupport.cpp:86), the curve rows (AutomaticBrightnessPage.xaml.cpp:223, 578) and "The sensor reads {0}" (SensorPointDialog.xaml.cpp:236-237), next to a NumberBox formatted for the app language (SensorPointDialog.xaml.cpp:168-171). macOS does the same: numberText (SensorSettings.swift:585-595) for display, editText (:610-613) for fields.
  - Fix direction: Use the app-language decimal separator for display on both platforms: editText on macOS, the app-language formatter on Windows.
  - Verify: pt-BR with a sensor value of 52.5 on each platform.

- [x] T019 [Low] Use one suggested name for a typed entity ID that is not in the list, in native/windows/TelaViva/AddSensorDialog.xaml.cpp (451) and native/macos/TelaViva/AddSensorView.swift (217-218, 226-229).
  - Problem: For a typed entity ID that is not in the list, Windows suggests the full ID as the name, and macOS suggests the part after the dot.
  - Why (trace): AddSensorDialog.xaml.cpp:451 uses the full entity ID (`: entityId`); AddSensorView.swift:217-218 and 226-229 use the object part (objectPart).
  - Fix direction: Pick one fallback and apply it on both platforms.
  - Verify: Type sensor.office_illuminance with an empty list on each platform and compare the suggested names.

- [x] T020 [Low] macOS: during shutdown, run only the close effects, in native/macos/TelaViva/HaDriver.swift (shutdownNow 189-196; execute 223-244). Verify first.
  - Problem: During shutdown macOS runs every effect the core returns, while Windows runs only the close effects.
  - Why (trace): shutdownNow sets stopped = true only after it dispatches browse_stop and the disabling configure (HaDriver.swift:189-196), so execute (:223-244) still runs open, send and submitCommand. Windows sets closing_ and skips everything except close (native/windows/Platform/HaDriver.cpp:265-271, 357-359).
  - Fix direction: Add the same closing guard on macOS. First confirm which effects the core returns for the disabling configure while connected and following; that list was not traced.
  - Verify: Add the matching assertion to native/macos/Tests/HaDriverTests.swift for that case. Needs a Mac.

- [ ] T021 [Low] Windows point dialog reacts to a refused start of a point session, in native/windows/Platform/SensorPointSession.cpp (begin 14-23) and native/windows/TelaViva/SensorPointDialog.xaml.cpp (158-166, 199-205). Verify reachability first; drop the task if it is unreachable.
  - Problem: Windows does not react when the core refuses the start of a point session; macOS closes the sheet.
  - Why (trace): SensorPointSession::begin ignores the outcome of submit and goes Active (SensorPointSession.cpp:14-23); the dialog then moves the monitor (SensorPointDialog.xaml.cpp:199-205, 158-166). macOS returns nil when the core refuses (native/macos/TelaViva/SensorPointController.swift:51) and closes the sheet (native/macos/TelaViva/SensorMappingView.swift:294-297). Reachability was not traced.
  - Fix direction: First find the cases in which the core refuses sensor_calibration. If none is reachable, drop this task. Otherwise return the submit result through ISensorPointMonitor and close or block the dialog.
  - Verify: A test like native/macos/Tests/SensorPointControllerTests.swift:121-127, on Windows, for a refused start.
  - Dropped: the core refuses sensor_calibration only once it is shut down, when no dialog can be open, or for a malformed payload, which the shell builds itself; unreachable in practice.

- [x] T022 [Low] Uninstaller: a failure to list saved credentials fails the run only with -RemoveUserData, in packaging/windows/Uninstall-TelaVivaOLED.ps1 (345-351).
  - Problem: A failure to list the saved sensor credentials fails the uninstall run even when -RemoveUserData is not given.
  - Why (trace): The listing is wrapped in try/catch (Uninstall-TelaVivaOLED.ps1:345-351), and the catch calls Add-Failure without checking the switch. The credentials are only deleted with -RemoveUserData (lines 359-387), so the listing failure matters only then.
  - Fix direction: Record the listing failure only when -RemoveUserData is set. Without the switch, the run does not fail on it, and the kept-data message stays as it is.
  - Verify: Run the uninstaller with -WhatIf and a forced listing error: the run succeeds without -RemoveUserData and fails with it. No automated test exists (see Needs Verification).

- [x] T023 [Low] Rename the macOS "password" names of the sensor token to "token", in native/macos/TelaViva/SensorPasswordStore.swift (file, types and methods; header comment 6-7), native/macos/TelaViva/SensorsView.swift (147, 371, 390), native/macos/Tests/SensorPasswordTests.swift, tools/tests/test-sensor-password.sh, the CI step "Test sensor passwords" in .github/workflows/macos.yml (111-112), native/macos/TelaViva.xcodeproj/project.pbxproj and packaging/macos/build-app.sh.
  - Problem: The macOS side still calls the access token a "password", a leftover of the removed MQTT version. Windows uses "token" (SensorTokenStore).
  - Why (trace): The header comment (SensorPasswordStore.swift:6) says the names were kept on purpose, but the MQTT version was never published, and the requirement says its code must be gone. savePassword, forgetPasswords and refreshPasswordStatus are used at SensorsView.swift:147, 371 and 390.
  - Fix direction: Rename the file, types, methods, test, script and CI step to "token", and update project.pbxproj and packaging/macos/build-app.sh. Remove the misleading header comment. The owner may keep the names instead (see Needs Verification).
  - Verify: The macOS CI runs the renamed test script and step, and the project builds. A search of native/macos for "password" finds nothing that refers to the token. Needs a Mac.

**Checkpoint**: ✋ Run the related specs only: cargo test -p telaviva-core for the touched modules; the Windows tests for the touched files; the macOS tests and a Swift build on a Mac. Run lint and typecheck for the changed files. Never the full suite.

## Phase 3: Tests and docs ✅

- [x] T024 [Medium] Add token handling tests for SensorService on macOS (new native/macos/Tests/SensorServiceTests.swift, run by macos.yml) and on Windows (new case in native/windows/Tests), after making the classes testable.
  - Problem: Neither platform tests SensorService token handling: which token goes with which address, cache invalidation, and deletion when the address changes or the server is removed.
  - Why (trace): FR-003 (the token is never sent to another address; the old entry is deleted) is enforced in native/macos/TelaViva/SensorService.swift:158 and native/windows/TelaViva/Host/SensorService.cpp:101-115, 188-207. Only the pure tokenToErase and addressesToForget rules and the stores are tested; no test file references SensorService, forgetPasswords or serverChanged. Removing the delete call, or caching the token under the wrong address, keeps every suite green.
  - Fix direction: macOS: inject the token store and the driver into SensorService. Windows: move the cache behind a testable Platform class. Cases: save for address A, publish server B, expect an empty token and no read of A; change A to B, expect A deleted; save during a pending read, expect the new token.
  - Verify: The new tests run in macos.yml and in the Windows test build. Depends on T009 and T023 (see Dependencies).

- [x] T025 [Medium] Add the missing session branch tests, in crates/telaviva-core/src/ha/mod.rs or crates/telaviva-core/tests/ha_contract.rs.
  - Problem: Several session branches have no test: disabling an open session, a changed address lifting a token refusal, a browse that never opens or is cut off mid-list, and an empty browse token.
  - Why (trace): FR-001, FR-007 and the one-shot browse rule rest on them. a_disabled_server_opens_nothing (crates/telaviva-core/tests/ha_contract.rs:423) and disabled_and_empty_addresses_open_nothing (ha/mod.rs:732) start from a fresh handle. The refusal test changes only the token (ha/mod.rs:980-982). The browse-list refusal test (ha/mod.rs:1218) only sends success false.
  - Fix direction: (a) open and connect, configure enabled false, expect a close, state disabled, and no open after tick(60000); (b) refused token, configure another URL with the same token, expect one open; (c) browse_start, tick(15000), expect failed or unreachable and no retry; (d) close during get_states, expect failed; (e) browse_start with an empty token, expect no open and auth.
  - Verify: cargo test -p telaviva-core. Depends on T003 (see Dependencies).

- [x] T026 [Medium] Add follow tests with laptop following on while the monitor is held and while it is calibrating, in crates/telaviva-core/tests/sensor_follow_contract.rs.
  - Problem: No test covers laptop following while the follower is Held (FR-018) or Calibrating. The removal case is not covered either; T001 adds that test.
  - Why (trace): enable_laptop_follow is used only at lines 356, 460, 489 and 504; the held and calibrating tests run without it. A change in core.rs:2585-2590 that let the laptop screen drive a held or calibrating monitor would pass.
  - Fix direction: Add: enable laptop follow, hold with set_brightness, change the built-in level, expect no write; the same with sensor_calibration active. The removal case is the test T001 adds.
  - Verify: cargo test -p telaviva-core --test sensor_follow_contract. Depends on T001 (see Dependencies).

- [x] T027 [Low] End-to-end: assert the stalled-server bound, and add stall and no-secrets scenarios on macOS, in native/windows/Tests/ha_end_to_end.cpp (dropSeconds 1170; prints 1180-1181) and native/macos/Tests/HaEndToEndTests.swift (scenarios 458-463).
  - Problem: The stalled-server test on Windows waits up to 60 s and prints the drop time without asserting it, so the 40 s bound of FR-008 is not checked. macOS has no stalled-server scenario and no no-secrets scenario.
  - Why (trace): dropSeconds (ha_end_to_end.cpp:1170) is only printed (1180-1181). HaEndToEndTests.swift sends set, report, drop and quit, never stall. The Windows secrets check (ha_end_to_end.cpp:1404-1424) asserts that diagnostics and the settings file hold no token, address, entity ID or name; none of the five macOS scenarios does (C15). The requirement says logs never contain these values.
  - Fix direction: Windows: assert the drop time, about 41 s with a margin. macOS: port the secrets scenario and the stall and resume scenarios to HaEndToEndTests.swift.
  - Verify: Run the Windows ha_end_to_end and tools/tests/test-ha-end-to-end.sh; the macOS scenarios run in macOS CI.

- [x] T028 [Low] Transport tests: close cancels a pending connect, and the error code mapping, in native/windows/Tests/ha_transport.cpp (482-494), native/macos/TelaViva/HaTransport.swift (168) and native/windows/Platform/WebSocketTransport.cpp (72).
  - Problem: The Windows test that close cancels a pending connect would pass if close did nothing. No test covers the mapping to host_not_found and tls_failed on either platform, or to local_network_denied on macOS.
  - Why (trace): The test connects to the non-routable 10.255.255.1, calls close and counts events for 300 ms (ha_transport.cpp:482-494); a connect normally stays pending longer than 300 ms either way. The mapped codes choose the screen message and the retry class (crates/telaviva-core/src/ha/session.rs:927-939). No transport, driver or end-to-end test mentions host_not_found or tls_failed.
  - Fix direction: Close: use a loopback listener that accepts and never answers, and assert that the accepted socket is closed after close. Mapping: make the mapping functions visible to tests and assert them with constructed error values, on both platforms (a new Swift transport test; a new case in ha_transport.cpp).
  - Verify: Make close a no-op locally and confirm the new test fails. Run both transport test suites.
  - Done: the macOS local_network_denied mapping is tested. The decision is failureCode(_:localNetworkDenied:) in native/macos/TelaViva/HaTransport.swift, which the path-reading wrapper calls; native/macos/Tests/HaTransportTests.swift checks a denied path and a path that is not denied. Confirmed by CI run 53186697859. The Windows close test and the other mapping tests were, as the earlier note said, already in place; they were not re-verified here.

- [x] T029 [Low] Docs corrections: api.md, README.md (uninstall and tests), docs/user-guide.md (icon and Show all), adr/0061-home-assistant-sensors.md and docs/styleguide.md.
  - Problem: Several docs do not match the code: api.md (779, 792) says a too-large message closes the connection with protocol, but both shells report closed. README.md (71) omits the saved Home Assistant tokens from -RemoveUserData. The user guide and README describe the menu bar and tray icon only by face detection (docs/user-guide.md:37; README.md:91). The user guide (266) says Show all reveals people and input booleans. ADR 0061 (39) says Show all reveals every numeric and on/off entity. README.md (142) does not mention Node.js for the end-to-end tests. The styleguide calls the Sensors section "Server" (171) and limits the popup subtitle to a monitor that follows the MacBook screen (63).
  - Why (trace): api.md:779 and 792 against native/macos/TelaViva/HaDriver.swift:288-290, native/windows/Platform/HaDriver.cpp:301-307 and native/windows/Platform/WebSocketTransport.cpp:237-238 (closed), and specs/archived/home-assistant-sensors/contracts.md:130. README.md:71 against packaging/windows/Uninstall-TelaVivaOLED.ps1:359-387, which also deletes the Credential Manager entries. docs/user-guide.md:37 and README.md:91 against native/macos/TelaViva/StatusItemIcon.swift:22-33 and Strings/en-US/Resources.resw:76-80. docs/user-guide.md:266 against crates/telaviva-core/src/ha/browse.rs:77-83, which marks person and input_boolean as relevant by default. ADR 0061 (39) against SensorKind::of_domain (browse.rs:63; specs/archived/home-assistant-sensors/contracts.md:29). README.md:142 against native/windows/Tests/TestHarness.h and .github/workflows/windows.yml:206-210: without Node.js the tests pass with a notice unless TELAVIVA_REQUIRE_NODE=1. docs/styleguide.md:171 against the key sensors.server.title "Home Assistant" (specs/archived/home-assistant-sensors/contracts.md:153; Strings/en-US/Resources.resw:1003-1004). docs/styleguide.md:63 against line 135 and native/macos/TelaViva/MonitorCardStatus.swift:29-36, which also show sensor captions.
  - Fix direction: api.md:779 and 792: closed. README.md:71: add the saved access tokens to the sentence. docs/user-guide.md:37 and README.md:91: one sentence saying the icon shows the sensor's presence with a sensor source. docs/user-guide.md:266: "other binary sensors and device trackers". ADR 0061 (39): name the domains that SensorKind::of_domain accepts instead of "every numeric and on/off entity"; switches and lights are never listed. README.md:142: one sentence naming the fake server (tools/tests/ha-test-server.mjs), Node.js and TELAVIVA_REQUIRE_NODE. docs/styleguide.md:171: "Home Assistant". docs/styleguide.md:63: add the sensor captions.
  - Verify: Read each sentence against the cited source; check the styleguide against the en-US and pt-BR strings. AGENTS.md requires the styleguide to be updated with every UI change. Run T029 last (see Dependencies).

**Checkpoint**: ✋ Run the related specs only: cargo test -p telaviva-core --test ha_contract and the sensor follow tests; the new Windows and macOS test files; tools/tests/test-ha-end-to-end.sh. Run lint for the changed files. Never the full suite.

## Needs Verification

- A05 (macOS half, not a task): native/macos/TelaViva/SensorsView.swift (385-394) clears the token draft before savePassword, while the comment at 377-378 says it is cleared once saved. The owner chooses a comment-only fix or clearing after a successful save. The Windows half is T005.
- B18 (macOS half, not a task): the macOS Add sensor filter, search and name suggestion (native/macos/TelaViva/AddSensorView.swift:37-67, 206-223) have no test. No task covers them. Add a macOS task with the same cases as T004 if the owner wants parity.
- A09: the branch also carries work unrelated to the Home Assistant requirement: the Windows Defender scan of the build (commit 6de0e40), specs/defender-false-positive/plan.md, and its CHANGELOG and packaging README notes. The owner decides whether to keep them on this branch. Check with git log origin/main..HEAD -- scripts/build-windows.ps1 specs/defender-false-positive.
- A11: native/windows/Platform/HaDriver.h:72 documents the destruction order transport first, but SensorSession destroys the executor, the driver and then the transport (native/windows/TelaViva/Host/SensorService.cpp:34-45), which is the safe order. Correct the comment by hand; there is no behavior change.
- B19: the get_states answer is parsed into a full serde_json::Value before the list keeps at most 1000 entries (crates/telaviva-core/src/ha/session.rs:597). Peak memory was not measured. Measure it with a large fake server; no task is proposed.
- B02 lag: the lag of the Add sensor search on each keystroke (T004) was not measured. Check with about 800 entities and Show all on.
- T009, T010, T011, T012, T020 and T021: confirmed by reading the code only. Run the Verify step of each before changing code. T021 is dropped if the refusal is unreachable.
- macOS "Show all" is a Toggle without toggleStyle inside a grouped Form (native/macos/TelaViva/AddSensorView.swift:111), which usually draws a switch; docs/styleguide.md:173 says checkbox. Check by eye.
- The en-US and pt-BR key sets and the contract screen strings match (worker report, not re-verified key by key). The shell timer stops and leak checks, and the styleguide and user-guide UI strings against the resources, were not re-read line by line.
- T022: the uninstaller credential removal has no automated test and was not run. Run the uninstaller by hand with -RemoveUserData -WhatIf.
- T023 (owner decision): the owner may keep the macOS "password" names instead of renaming them (C14). If so, correct the header comment at SensorPasswordStore.swift:6 and drop the rename.
- SC-001: the test succeeds within 5 s; this needs the owner's hardware checklist.

## Diagnostics Coverage

| Source | Status (ran, failed or skipped) | Notes |
|---|---|---|
| SonarLint | ran | Analyzed 5 files (2 workflow YAML files, 2 JSON fixtures, tools/tests/ha-test-server.mjs): 0 issues. Every other file has no SonarLint language. |
| TypeScript | ran | 0 diagnostics. |
| IntelliJ | ran (partial) | 152 files queried, none errored or timed out; 22 problems, all in tools/tests/ha-test-server.mjs. Rust, Swift, C++, XAML and shell files returned empty lists, and it could not be confirmed that inspections are active for them. |

Files not covered by any source: the Rust, Swift, C++/header/IDL, XAML/resw, PowerShell and shell sources. Do not treat them as clean.

## Not Flagged

- No call_service: only auth, subscribe_entities, get_states and ping are sent.
- No logging of the token, address, entity IDs, names or values in the core or the shells; diagnostics carry state and error codes only. No such value was found in production log calls.
- Certificate checks use the system's on both platforms; the token stores use the specified keys and the 2048-byte limit; the uninstaller deletes only the two TelaVivaOLED credential prefixes.
- The fake server listens on 127.0.0.1 by default, and all sensor test scripts run in CI.
- Stale connection events are ignored; timers, message size limits and retry delays match the contract.
- No brightness jump after a short outage: follow.rs advances the filter toward the old input before it takes the new one.
- Core timers and idle traffic: deadlines are cleared when they fire; the idle main session sends one ping and one pong per 30 s (SC-004). No quadratic work over entity lists; followers, the calibrating set, the browse list and the token size are bounded.
- Shell timers stop with the dialogs and pages; no timer or socket is created with the feature off; tokens are cached and not read from the credential store on each refresh (partly read).
- Old MQTT sensors settings fall back to the default and keep the other settings, with a test (crates/telaviva-core/tests/sensor_settings_contract.rs:584-620). No current doc presents MQTT as a feature; ADR 0060 is marked superseded. Versions agree at 0.3.0.
- AGENTS.md rules in the Rust core and tooling: version copies are consistent, no new third-party dependency, comments in English (reported by the core worker, not re-verified line by line).
- Quit during an open point session on Windows is handled (native/windows/TelaViva/Host/AppController.cpp:2111-2115).
- "Add a value" at 32 points differs between platforms on purpose and is documented (docs/styleguide.md:172).
- tv_ha_create(abi_version, ...) matches specs/archived/home-assistant-sensors/contracts.md:54.
- IntelliJ's 22 problems in tools/tests/ha-test-server.mjs are not real: the one WARNING (line 473) cannot receive null, and the weak warnings come from Node types the IDE does not know. SonarLint reports the file clean. Enable Node.js coding assistance to re-inspect.
- Discarded as contrived or self-recovering: IPv4 with leading zeros, or https:443 read as a host name (the user's own input); a peer close between connect and resume on Windows (recovered by the 10 s hello timeout); the 48 KiB settings limit is not mirrored by the shells (about 1,400 curve points); macOS counts name length in grapheme clusters; a typed test token over 2048 bytes; a manual hold released by editing that monitor's curve.
- Not run on this PC: builds, tests, real or fake server, screens, hardware. Swift cannot be built on this PC; the macOS side was compiled and run by CI run 53186697859.

## Dependencies & Execution Order

- Run tasks in ID order. Tasks that edit the same file go to one agent, in ID order. The shared files are: AddSensorDialog.xaml.cpp (T004, T006, T007, T015, T019); AddSensorView.swift (T006, T007, T015, T017, T019); SensorsPage.xaml.cpp (T005, T007, T008, T016); SensorsView.swift (T008, T016, T017, T023); HaDriver.swift (T014, T020); SensorMappingView.swift (T010, T013, T017); SensorPointDialog.xaml.cpp (T013, T018, T021); SensorPointSession.cpp (T010, T021); AutomaticBrightnessPage.xaml.cpp (T010, T018); core.rs (T001, T011); sensor_follow_contract.rs (T001, T026); ha/session.rs and ha/mod.rs (T003, T025); SensorService.swift (T009, T023, T024); WebSocketTransport.cpp (T012, T028); HaTransport.swift (T012, T028).
- T003 before T025: T025 case (b) tests a refused token after a configuration change, and T003 changes how the refusal is remembered.
- T001 before T026: the removal case of T026 is the test that T001 adds.
- T009 and T023 before T024: both edit SensorService.swift. T023 renames the token names and the Xcode project, which the new test file of T024 also needs.
- T012 before T028: T012 decides first whether a redirect policy is needed; T028 changes the same two transports.
- T010, T011, T012, T020 and T021: run the Verify step first; T021 is dropped if its case is unreachable.
- T029 last: the docs then describe the final behavior. The removal return in docs/user-guide.md:302 needs no edit once T001 is done.

## Progress Tracking

| Phase | Tasks | Done | Dropped | Open |
|---|---|---|---|---|
| 1: Medium | 5 | 5 | 0 | 0 |
| 2: Low and conventions | 18 | 16 | 1 (T021) | 1 (T012, partly resolved) |
| 3: Tests and docs | 6 | 6 | 0 | 0 |
| Total | 29 | 27 | 1 | 1 |

---

_Generated by /ks-codereview as a read-only review of 2ed554a. Fixes since then are recorded on the checked tasks: 27 of 29 done, T021 dropped, T012 open (partly resolved; Windows limitation in ADR 0061). The macOS parts of the checked tasks are confirmed by CI run 53186697859._

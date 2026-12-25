// Contract tests for infrared presence: the setting, the infrared_status command, the sensor
// choice for the next sample, low-light gating, the fallback to color and the effects parity
// with color observations. Every expectation is read from the JSON snapshot.

use serde_json::{json, Value};
use std::path::{Path, PathBuf};
use std::time::Duration;
use telaviva_core::{Core, CoreOptions, Settings};

fn send(core: &mut Core, event: Value) -> Value {
    core.submit_json(&serde_json::to_vec(&event).unwrap())
        .unwrap();
    core.snapshot_value().unwrap()
}

// Like send, but returns the command error so the test can check that nothing changed.
fn try_send(core: &mut Core, event: Value) -> Result<(), String> {
    core.submit_json(&serde_json::to_vec(&event).unwrap())
}

// Same clock as the other contract suites: a minute in the past, so offsets stay ordered.
fn capture_time(offset_ms: u64) -> u64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_millis() as u64
        - 60_000
        + offset_ms
}

// The wall clock now, for timestamps outside the accepted 60 s window.
fn now_ms() -> u64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_millis() as u64
}

fn revision(core: &Core) -> u64 {
    core.snapshot_value().unwrap()["revision"].as_u64().unwrap()
}

fn generation(core: &Core) -> u64 {
    core.snapshot_value().unwrap()["camera"]["generation"]
        .as_u64()
        .unwrap()
}

fn dimmed(snapshot: &Value) -> bool {
    snapshot["monitors"][0]["presence_dimmed"].as_bool() == Some(true)
}

fn discover_monitor(core: &mut Core, id: &str, raw: Value) -> Value {
    send(
        core,
        json!({"type":"monitor_discovered","monitor":{
            "id":id,"name":id,"identity_status":"stable","connection_path":"usb",
            "brightness":{"supported":true,"value":raw,"raw":raw,"min":0,"max":100},
            "volume":{"supported":false,"value":null,"raw":null,"min":0,"max":100}
        }}),
    )
}

fn enable_presence(core: &mut Core) -> Value {
    send(core, json!({"type":"power","on_battery":false}));
    send(
        core,
        json!({"type":"update_settings","settings":{"presence_protection_enabled":true}}),
    )
}

// Shell report of a protectable built-in display, the shape the shells send.
fn builtin_report(core: &mut Core) -> Value {
    send(
        core,
        json!({"type":"builtin_display","available":true,"brightness":60,"calibrating":false,"protectable":true,"holding":false}),
    )
}

// Color presence sample, tagged with the current camera generation.
fn presence_sample(core: &mut Core, status: &str, offset_ms: u64) -> Value {
    let camera_generation = generation(core);
    send(
        core,
        json!({"type":"presence_observation","status":status,"captured_at_ms":capture_time(offset_ms),"camera_generation":camera_generation}),
    )
}

// Infrared presence sample: the shell tags it with the sensor it opened.
fn infrared_sample(core: &mut Core, status: &str, offset_ms: u64) -> Value {
    let camera_generation = generation(core);
    send(
        core,
        json!({"type":"presence_observation","status":status,"sensor":"infrared","captured_at_ms":capture_time(offset_ms),"camera_generation":camera_generation}),
    )
}

// A color or an infrared presence sample, chosen by the parity case.
fn sensor_sample(core: &mut Core, infrared: bool, status: &str, offset_ms: u64) -> Value {
    if infrared {
        infrared_sample(core, status, offset_ms)
    } else {
        presence_sample(core, status, offset_ms)
    }
}

// Shell report of the infrared sensor (infrared_status), tagged with the current generation.
fn report_infrared(core: &mut Core, status: &str, offset_ms: u64) -> Value {
    let camera_generation = generation(core);
    send(
        core,
        json!({"type":"infrared_status","status":status,"captured_at_ms":capture_time(offset_ms),"camera_generation":camera_generation}),
    )
}

// Settings files are per test, so parallel tests never share a path.
fn temp_root(name: &str) -> PathBuf {
    let root =
        std::env::temp_dir().join(format!("telaviva-infrared-{name}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&root);
    std::fs::create_dir_all(&root).unwrap();
    root
}

fn persisted_core(path: &Path) -> Core {
    Core::new(CoreOptions {
        config_path: Some(path.to_path_buf()),
        ..CoreOptions::default()
    })
    .unwrap()
}

#[test]
fn infrared_presence_defaults_to_on_and_no_infrared_is_reported_until_the_shell_says_so() {
    assert!(Settings::default().infrared_presence);
    let core = Core::new(CoreOptions::default()).unwrap();
    let snapshot = core.snapshot_value().unwrap();
    assert_eq!(
        snapshot["settings"]["infrared_presence"].as_bool(),
        Some(true)
    );
    assert_eq!(snapshot["camera"]["sensor"], "color");
    assert_eq!(
        snapshot["camera"]["infrared_available"].as_bool(),
        Some(false)
    );
    assert_eq!(snapshot["camera"]["infrared_status"], "none");
    assert!(snapshot["camera"]["presence_sensor"].is_null());
}

#[test]
fn settings_file_without_the_key_loads_as_on() {
    let bytes = br#"{"schema_version":1,"presence_protection_enabled":true}"#;
    let old = Settings::from_json(bytes).unwrap();
    assert!(old.infrared_presence);
    let root = temp_root("old-file");
    let path = root.join("settings.json");
    std::fs::write(&path, bytes).unwrap();
    let core = persisted_core(&path);
    let snapshot = core.snapshot_value().unwrap();
    assert_eq!(
        snapshot["settings"]["infrared_presence"].as_bool(),
        Some(true)
    );
}

#[test]
fn infrared_presence_is_persisted_and_reloaded() {
    let root = temp_root("persist");
    let path = root.join("settings.json");
    {
        let mut core = persisted_core(&path);
        let s = send(
            &mut core,
            json!({"type":"update_settings","settings":{"infrared_presence":false}}),
        );
        assert_eq!(s["settings"]["infrared_presence"].as_bool(), Some(false));
    }
    let reloaded = persisted_core(&path);
    let snapshot = reloaded.snapshot_value().unwrap();
    assert_eq!(
        snapshot["settings"]["infrared_presence"].as_bool(),
        Some(false)
    );
    // The setting is off, so the snapshot reports off even though the shell never reported.
    assert_eq!(snapshot["camera"]["infrared_status"], "off");
}

#[test]
fn infrared_presence_rejects_non_boolean_values_without_changing_state() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let before = revision(&core);
    for value in [json!("yes"), json!(1), json!(null)] {
        let event = json!({"type":"update_settings","settings":{"infrared_presence":value}});
        let error = try_send(&mut core, event).unwrap_err();
        assert_eq!(error, "setting must be boolean");
    }
    assert_eq!(revision(&core), before);
    let snapshot = core.snapshot_value().unwrap();
    assert_eq!(
        snapshot["settings"]["infrared_presence"].as_bool(),
        Some(true)
    );
}

#[test]
fn changing_infrared_presence_bumps_the_camera_generation() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let before = generation(&core);
    send(
        &mut core,
        json!({"type":"update_settings","settings":{"infrared_presence":false}}),
    );
    let after_off = generation(&core);
    assert!(after_off > before);
    // Saving the same value changes nothing, so the generation stays.
    send(
        &mut core,
        json!({"type":"update_settings","settings":{"infrared_presence":false}}),
    );
    assert_eq!(generation(&core), after_off);
    send(
        &mut core,
        json!({"type":"update_settings","settings":{"infrared_presence":true}}),
    );
    assert!(generation(&core) > after_off);
}

#[test]
fn infrared_status_rejects_unknown_statuses_and_unknown_keys_without_changing_state() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    enable_presence(&mut core);
    let before = revision(&core);
    let camera_generation = generation(&core);
    for status in [
        json!("thermal"),
        json!("ready"),
        json!("Available"),
        json!(1),
    ] {
        let event = json!({"type":"infrared_status","status":status,"captured_at_ms":capture_time(1_000),"camera_generation":camera_generation});
        assert!(try_send(&mut core, event).is_err());
    }
    for event in [
        json!({"type":"infrared_status","status":"available","captured_at_ms":capture_time(1_000),"camera_generation":camera_generation,"extra":true}),
        json!({"type":"infrared_status","status":"available","captured_at_ms":capture_time(1_000),"camera_generation":camera_generation,"sensor":"infrared"}),
    ] {
        assert!(try_send(&mut core, event).is_err());
    }
    assert_eq!(revision(&core), before);
    let snapshot = core.snapshot_value().unwrap();
    assert_eq!(
        snapshot["camera"]["infrared_available"].as_bool(),
        Some(false)
    );
}

#[test]
fn infrared_status_ignores_wrong_generation_future_and_stale_timestamps() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    discover_monitor(&mut core, "screen", json!(70));
    enable_presence(&mut core);
    let camera_generation = generation(&core);
    let ignored = [
        json!({"type":"infrared_status","status":"available","captured_at_ms":capture_time(1_000),"camera_generation":camera_generation + 1}),
        json!({"type":"infrared_status","status":"available","captured_at_ms":now_ms() + 120_000,"camera_generation":camera_generation}),
        json!({"type":"infrared_status","status":"available","captured_at_ms":now_ms() - 61_000,"camera_generation":camera_generation}),
    ];
    for event in ignored {
        // Silently ignored: the command succeeds and the snapshot shows no infrared sensor.
        let s = send(&mut core, event);
        assert_eq!(s["camera"]["infrared_available"].as_bool(), Some(false));
        assert_eq!(s["camera"]["sensor"], "color");
    }
    // The same report with a valid generation and timestamp is accepted.
    let s = report_infrared(&mut core, "available", 1_000);
    assert_eq!(s["camera"]["infrared_available"].as_bool(), Some(true));
}

#[test]
fn infrared_status_is_ignored_while_the_camera_is_disabled_and_older_reports_lose() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    // Presence protection is off, so the camera mode is disabled and the report is ignored.
    let s = report_infrared(&mut core, "available", 1_000);
    assert_eq!(s["camera"]["infrared_available"].as_bool(), Some(false));
    discover_monitor(&mut core, "screen", json!(70));
    enable_presence(&mut core);
    report_infrared(&mut core, "available", 1_000);
    report_infrared(&mut core, "unusable", 5_000);
    // Older than the last infrared report, so it is ignored and the reset does not apply.
    let s = report_infrared(&mut core, "none", 4_000);
    assert_eq!(s["camera"]["infrared_available"].as_bool(), Some(true));
    assert_eq!(s["camera"]["infrared_status"], "unusable");
}

#[test]
fn presence_sensor_and_infrared_statuses_are_validated_before_the_stale_gate() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    discover_monitor(&mut core, "screen", json!(70));
    enable_presence(&mut core);
    let before = revision(&core);
    let camera_generation = generation(&core);
    for sensor in [json!("thermal"), json!("Infrared"), json!(5), json!(true)] {
        let event = json!({"type":"presence_observation","status":"present","sensor":sensor,"captured_at_ms":capture_time(1_000),"camera_generation":camera_generation});
        let error = try_send(&mut core, event).unwrap_err();
        assert_eq!(error, "invalid presence sensor");
    }
    // The sensor is checked even when the sample would be dropped as stale.
    let event = json!({"type":"presence_observation","status":"present","sensor":"thermal","captured_at_ms":capture_time(1_000),"camera_generation":camera_generation + 1});
    let error = try_send(&mut core, event).unwrap_err();
    assert_eq!(error, "invalid presence sensor");
    // Infrared carries only present and absent; its failures use infrared_status.
    for status in ["insufficient_light", "usable_light", "unavailable"] {
        let event = json!({"type":"presence_observation","status":status,"sensor":"infrared","captured_at_ms":capture_time(1_000),"camera_generation":camera_generation});
        let error = try_send(&mut core, event).unwrap_err();
        assert_eq!(error, "invalid infrared presence status");
    }
    assert_eq!(revision(&core), before);
    // The explicit color tag is accepted and recorded as the presence sensor.
    let s = send(
        &mut core,
        json!({"type":"presence_observation","status":"absent","sensor":"color","captured_at_ms":capture_time(1_000),"camera_generation":camera_generation}),
    );
    assert_eq!(s["camera"]["presence"], "absent");
    assert_eq!(s["camera"]["presence_sensor"], "color");
}

#[test]
fn infrared_available_switches_the_sensor_and_an_infrared_present_makes_it_active() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    discover_monitor(&mut core, "screen", json!(70));
    let s = enable_presence(&mut core);
    assert_eq!(s["camera"]["sensor"], "color");
    assert_eq!(s["camera"]["infrared_status"], "none");
    assert_eq!(s["camera"]["infrared_available"].as_bool(), Some(false));
    let s = report_infrared(&mut core, "available", 1_000);
    assert_eq!(s["camera"]["sensor"], "infrared");
    assert_eq!(s["camera"]["infrared_available"].as_bool(), Some(true));
    assert_eq!(s["camera"]["infrared_status"], "ready");
    assert_eq!(s["camera"]["mode"], "face");
    let s = infrared_sample(&mut core, "present", 2_000);
    assert_eq!(s["camera"]["infrared_status"], "active");
    assert_eq!(s["camera"]["presence"], "present");
    assert_eq!(s["camera"]["presence_sensor"], "infrared");
    assert_eq!(s["camera"]["sensor"], "infrared");
    assert_eq!(s["camera"]["status"], "ready");
}

#[test]
fn infrared_absence_dims_the_monitor_and_builtin_display_like_color() {
    for infrared in [false, true] {
        let mut core = Core::new(CoreOptions::default()).unwrap();
        discover_monitor(&mut core, "screen", json!(70));
        enable_presence(&mut core);
        builtin_report(&mut core);
        if infrared {
            report_infrared(&mut core, "available", 500);
        }
        let expected = if infrared { "infrared" } else { "color" };
        sensor_sample(&mut core, infrared, "present", 1_000);
        // Three no-face checks after the face keep both displays awake.
        for offset in [2_000, 3_000, 4_000] {
            let s = sensor_sample(&mut core, infrared, "absent", offset);
            assert!(!dimmed(&s));
            assert_eq!(s["builtin_protection"]["reasons"], json!([]));
        }
        // The fourth no-face check dims both displays at once.
        let s = sensor_sample(&mut core, infrared, "absent", 5_000);
        assert!(dimmed(&s));
        assert_eq!(s["builtin_protection"]["reasons"], json!(["presence"]));
        assert_eq!(s["camera"]["presence"], "absent");
        assert_eq!(s["camera"]["presence_sensor"], expected);
        // A present sample restores both displays, for either sensor.
        let s = sensor_sample(&mut core, infrared, "present", 6_000);
        assert!(!dimmed(&s));
        assert_eq!(s["builtin_protection"]["reasons"], json!([]));
        assert_eq!(s["camera"]["presence_sensor"], expected);
    }
}

#[test]
fn infrared_absence_ends_the_keep_awake_lease_like_color() {
    for infrared in [false, true] {
        let mut core = Core::new(CoreOptions::default()).unwrap();
        discover_monitor(&mut core, "screen", json!(70));
        send(&mut core, json!({"type":"power","on_battery":false}));
        send(
            &mut core,
            json!({"type":"update_settings","settings":{"presence_protection_enabled":true,"keep_awake_with_presence":true,"always_on_camera":false}}),
        );
        send(
            &mut core,
            json!({"type":"keep_awake_session","active":true}),
        );
        if infrared {
            report_infrared(&mut core, "available", 500);
        }
        let s = sensor_sample(&mut core, infrared, "present", 1_000);
        assert_eq!(s["keep_awake"]["requested"].as_bool(), Some(true));
        // The first three no-face checks keep the lease while the absence is confirmed.
        for offset in [2_000, 3_000, 4_000] {
            let s = sensor_sample(&mut core, infrared, "absent", offset);
            assert_eq!(s["keep_awake"]["requested"].as_bool(), Some(true));
        }
        // The fourth no-face check confirms the absence and ends the lease.
        let s = sensor_sample(&mut core, infrared, "absent", 5_000);
        assert_eq!(s["keep_awake"]["requested"].as_bool(), Some(false));
    }
}

#[test]
fn infrared_absence_arms_then_requests_the_lock_like_color() {
    for infrared in [false, true] {
        let mut core = Core::new(CoreOptions::default()).unwrap();
        discover_monitor(&mut core, "screen", json!(70));
        enable_presence(&mut core);
        send(
            &mut core,
            json!({"type":"update_settings","settings":{"lock_on_absence":true}}),
        );
        if infrared {
            report_infrared(&mut core, "available", 500);
        }
        sensor_sample(&mut core, infrared, "present", 1_000);
        // The first three no-face checks keep the lock idle while the absence is confirmed.
        for offset in [2_000, 3_000, 4_000] {
            let s = sensor_sample(&mut core, infrared, "absent", offset);
            assert_eq!(s["lock"]["stage"], "idle");
            assert_eq!(s["lock"]["requested"].as_bool(), Some(false));
        }
        // The stage arms on the fourth absent sample, the one that dims the display.
        let s = sensor_sample(&mut core, infrared, "absent", 5_000);
        assert!(dimmed(&s));
        assert_eq!(s["lock"]["stage"], "armed");
        assert_eq!(s["lock"]["requested"].as_bool(), Some(false));
        // Five seconds after arming, by captured_at_ms, reaches the default delay.
        let s = sensor_sample(&mut core, infrared, "absent", 10_000);
        assert_eq!(s["lock"]["stage"], "requested");
        assert_eq!(s["lock"]["requested"].as_bool(), Some(true));
        assert_eq!(s["lock"]["token"], 1);
    }
}

#[test]
fn low_light_gates_only_the_color_sensor() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    discover_monitor(&mut core, "screen", json!(70));
    enable_presence(&mut core);
    let s = presence_sample(&mut core, "present", 1_000);
    assert_eq!(s["camera"]["mode"], "face");
    // A dark color sample sets low light: the mode is light_only while color is in use.
    let s = presence_sample(&mut core, "insufficient_light", 2_000);
    assert_eq!(s["camera"]["mode"], "light_only");
    assert_eq!(s["camera"]["sensor"], "color");
    assert!(s["camera"]["presence_sensor"].is_null());
    // Once infrared is available, the same low-light flag no longer gates the sample.
    let s = report_infrared(&mut core, "available", 3_000);
    assert_eq!(s["camera"]["sensor"], "infrared");
    assert_eq!(s["camera"]["mode"], "face");
    // An infrared presence result does not clear low light.
    let s = infrared_sample(&mut core, "present", 4_000);
    assert_eq!(s["camera"]["presence_sensor"], "infrared");
    // Without infrared, low light applies again: the flag was never cleared.
    let s = report_infrared(&mut core, "none", 5_000);
    assert_eq!(s["camera"]["sensor"], "color");
    assert_eq!(s["camera"]["mode"], "light_only");
    assert_eq!(s["camera"]["presence"], "insufficient_light");
}

#[test]
fn unusable_infrared_frame_is_a_non_result_and_color_runs_next() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    discover_monitor(&mut core, "screen", json!(70));
    enable_presence(&mut core);
    report_infrared(&mut core, "available", 500);
    infrared_sample(&mut core, "present", 1_000);
    // The first infrared absence is the first no-face check after the face, so it does not dim.
    let s = infrared_sample(&mut core, "absent", 2_000);
    assert_eq!(s["camera"]["presence"], "present");
    assert_eq!(s["camera"]["presence_sensor"], "infrared");
    assert!(!dimmed(&s));
    let s = report_infrared(&mut core, "unusable", 3_000);
    // Presence, its sensor, the dims and the camera status are untouched.
    assert_eq!(s["camera"]["presence"], "present");
    assert_eq!(s["camera"]["presence_sensor"], "infrared");
    assert!(!dimmed(&s));
    assert_eq!(s["camera"]["status"], "ready");
    // The fallback: color is used, and the next sample comes after the resume delay.
    assert_eq!(s["camera"]["sensor"], "color");
    assert_eq!(s["camera"]["infrared_status"], "unusable");
    assert_eq!(s["camera"]["next_sample_in_ms"].as_f64(), Some(1_000.0));
    // The no-face check from before the failure still counts: two color checks do not dim yet.
    for offset in [4_000, 5_000] {
        let s = presence_sample(&mut core, "absent", offset);
        assert!(!dimmed(&s));
    }
    // The fourth no-face check dims the monitor, and the presence is confirmed absent.
    let s = presence_sample(&mut core, "absent", 6_000);
    assert!(dimmed(&s));
    assert_eq!(s["camera"]["presence"], "absent");
    assert_eq!(s["camera"]["presence_sensor"], "color");
    assert_eq!(s["camera"]["sensor"], "color");
}

#[test]
fn infrared_returns_once_the_retry_time_has_passed() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    discover_monitor(&mut core, "screen", json!(70));
    enable_presence(&mut core);
    report_infrared(&mut core, "available", 500);
    // The first unusable retry is 60 s after the frame. An accepted timestamp is at most 60 s
    // old, so a retry cannot be reached with offsets alone. This frame is 59 s old, so its retry
    // is due 1 s from now: wait past it, then send a color sample captured 50 ms before now.
    report_infrared(&mut core, "unusable", 1_000);
    std::thread::sleep(Duration::from_millis(1_100));
    let s = presence_sample(&mut core, "present", 59_950);
    assert_eq!(s["camera"]["sensor"], "infrared");
    assert_eq!(s["camera"]["infrared_status"], "ready");
    assert_eq!(s["camera"]["presence"], "present");
    assert_eq!(s["camera"]["presence_sensor"], "color");
}

#[test]
fn infrared_open_failures_keep_color_and_leave_presence_alone() {
    for status in ["permission", "busy", "unsupported", "error"] {
        let mut core = Core::new(CoreOptions::default()).unwrap();
        discover_monitor(&mut core, "screen", json!(70));
        enable_presence(&mut core);
        report_infrared(&mut core, "available", 500);
        presence_sample(&mut core, "present", 1_000);
        let s = report_infrared(&mut core, status, 2_000);
        assert_eq!(s["camera"]["infrared_status"], status);
        assert_eq!(s["camera"]["sensor"], "color");
        assert_eq!(s["camera"]["presence"], "present");
        assert_eq!(s["camera"]["presence_sensor"], "color");
        assert_eq!(s["camera"]["status"], "ready");
        assert_eq!(s["camera"]["next_sample_in_ms"].as_f64(), Some(1_000.0));
    }
}

#[test]
fn turning_the_setting_off_shows_off_and_keeps_the_capability() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    discover_monitor(&mut core, "screen", json!(70));
    enable_presence(&mut core);
    report_infrared(&mut core, "available", 500);
    let s = send(
        &mut core,
        json!({"type":"update_settings","settings":{"infrared_presence":false}}),
    );
    assert_eq!(s["camera"]["infrared_status"], "off");
    assert_eq!(s["camera"]["sensor"], "color");
    assert_eq!(s["camera"]["infrared_available"].as_bool(), Some(true));
    // Turning it back on uses the kept capability at once.
    let s = send(
        &mut core,
        json!({"type":"update_settings","settings":{"infrared_presence":true}}),
    );
    assert_eq!(s["camera"]["infrared_status"], "ready");
    assert_eq!(s["camera"]["sensor"], "infrared");
}

#[test]
fn a_shell_that_never_reports_infrared_sees_the_color_behavior() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    discover_monitor(&mut core, "screen", json!(70));
    enable_presence(&mut core);
    let s = presence_sample(&mut core, "present", 1_000);
    assert_eq!(s["camera"]["sensor"], "color");
    assert_eq!(s["camera"]["infrared_status"], "none");
    assert_eq!(s["camera"]["infrared_available"].as_bool(), Some(false));
    assert_eq!(s["camera"]["presence_sensor"], "color");
    assert_eq!(s["camera"]["next_sample_in_ms"].as_f64(), Some(10_000.0));
    let s = presence_sample(&mut core, "insufficient_light", 2_000);
    assert_eq!(s["camera"]["mode"], "light_only");
    assert_eq!(s["camera"]["sensor"], "color");
    assert!(s["camera"]["presence_sensor"].is_null());
    assert_eq!(s["camera"]["infrared_status"], "none");
    presence_sample(&mut core, "usable_light", 3_000);
    let s = presence_sample(&mut core, "usable_light", 4_000);
    assert_eq!(s["camera"]["mode"], "face");
    assert_eq!(s["camera"]["sensor"], "color");
    assert_eq!(s["camera"]["infrared_status"], "none");
}

// Keep awake on with an active session and one protected monitor: the camera runs in face mode,
// so the keep-awake reason is the one the snapshot shows when no lease is valid.
fn keep_awake_core() -> Core {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    discover_monitor(&mut core, "screen", json!(70));
    send(&mut core, json!({"type":"power","on_battery":false}));
    send(
        &mut core,
        json!({"type":"update_settings","settings":{"presence_protection_enabled":true,"keep_awake_with_presence":true,"always_on_camera":false}}),
    );
    send(
        &mut core,
        json!({"type":"keep_awake_session","active":true}),
    );
    core
}

#[test]
fn keep_awake_reason_ignores_low_light_while_infrared_is_in_use() {
    // With color in use, a dark sample is still the keep-awake reason.
    let mut dark = keep_awake_core();
    let s = presence_sample(&mut dark, "insufficient_light", 1_000);
    assert_eq!(s["camera"]["sensor"], "color");
    assert_eq!(s["keep_awake"]["reason"], "insufficient_light");
    // Infrared in use: the low-light flag is still set but does not gate the sensor, so the
    // reason is the one a camera without low light shows.
    let mut infrared = keep_awake_core();
    presence_sample(&mut infrared, "insufficient_light", 1_000);
    let s = report_infrared(&mut infrared, "available", 2_000);
    assert_eq!(s["camera"]["sensor"], "infrared");
    assert_eq!(s["camera"]["mode"], "face");
    assert_eq!(s["keep_awake"]["requested"].as_bool(), Some(false));
    assert_ne!(s["keep_awake"]["reason"], "insufficient_light");
    // Control: the same infrared state without any dark sample.
    let mut control = keep_awake_core();
    let c = report_infrared(&mut control, "available", 2_000);
    assert_eq!(s["keep_awake"]["reason"], c["keep_awake"]["reason"]);
    assert_eq!(s["keep_awake"]["reason"], "presence_unknown");
}

// A shell that never sends infrared_status, like macOS, gets the color behavior on every snapshot.
fn assert_color_only(s: &Value) {
    assert_eq!(s["camera"]["sensor"], "color");
    assert_eq!(s["camera"]["infrared_status"], "none");
    assert_eq!(s["camera"]["infrared_available"].as_bool(), Some(false));
}

#[test]
fn a_shell_that_never_reports_infrared_runs_a_full_color_cycle_unchanged() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    discover_monitor(&mut core, "screen", json!(70));
    let s = enable_presence(&mut core);
    assert_color_only(&s);
    // The cadences are the values core_contract.rs asserts for the same steps, so they stand in
    // for a comparison with a core that has no infrared module.
    // A dark color sample enters light only, sampled every 10 s.
    let s = presence_sample(&mut core, "insufficient_light", 1_000);
    assert_color_only(&s);
    assert_eq!(s["camera"]["mode"], "light_only");
    assert!(s["camera"]["presence_sensor"].is_null());
    assert_eq!(s["camera"]["next_sample_in_ms"].as_f64(), Some(10000.0));
    // The first usable-light sample keeps light only; the second one returns to face mode.
    let s = presence_sample(&mut core, "usable_light", 2_000);
    assert_color_only(&s);
    assert_eq!(s["camera"]["mode"], "light_only");
    assert_eq!(s["camera"]["next_sample_in_ms"].as_f64(), Some(10000.0));
    let s = presence_sample(&mut core, "usable_light", 3_000);
    assert_color_only(&s);
    assert_eq!(s["camera"]["mode"], "face");
    assert_eq!(s["camera"]["next_sample_in_ms"].as_f64(), Some(10000.0));
    // A color present is reported with the color sensor and keeps the face cadence.
    let s = presence_sample(&mut core, "present", 4_000);
    assert_color_only(&s);
    assert_eq!(s["camera"]["presence"], "present");
    assert_eq!(s["camera"]["presence_sensor"], "color");
    assert_eq!(s["camera"]["next_sample_in_ms"].as_f64(), Some(10000.0));
    // A single color absence is the first no-face check after the face: the presence stays
    // present, the monitor is not dimmed, and the confirming checks run every second.
    let s = presence_sample(&mut core, "absent", 5_000);
    assert_color_only(&s);
    assert_eq!(s["camera"]["presence"], "present");
    assert_eq!(s["camera"]["presence_sensor"], "color");
    assert!(!dimmed(&s));
    assert_eq!(s["camera"]["next_sample_in_ms"].as_f64(), Some(1000.0));
    for offset in [6_000, 7_000] {
        let s = presence_sample(&mut core, "absent", offset);
        assert_color_only(&s);
        assert!(!dimmed(&s));
        assert_eq!(s["camera"]["next_sample_in_ms"].as_f64(), Some(1000.0));
    }
    // The fourth no-face check dims the monitor, and the presence is confirmed absent.
    let s = presence_sample(&mut core, "absent", 8_000);
    assert_color_only(&s);
    assert_eq!(s["camera"]["presence"], "absent");
    assert_eq!(s["camera"]["presence_sensor"], "color");
    assert!(dimmed(&s));
    assert_eq!(s["camera"]["next_sample_in_ms"].as_f64(), Some(500.0));
}

// The infrared open failures change only the infrared fields. The camera status, its retry and
// the presence reported before the failure are left as they were.
#[test]
fn infrared_open_failures_leave_camera_status_and_color_presence_unchanged() {
    for status in ["permission", "busy", "unsupported", "error"] {
        let mut core = Core::new(CoreOptions::default()).unwrap();
        discover_monitor(&mut core, "screen", json!(70));
        enable_presence(&mut core);
        report_infrared(&mut core, "available", 500);
        let before = infrared_sample(&mut core, "present", 1_000);
        assert_eq!(before["camera"]["infrared_status"], "active");
        assert_eq!(before["camera"]["presence_sensor"], "infrared");
        // Drop the lines logged so far, so only the lines of the failure report are checked.
        core.drain_diagnostics();
        // Accepted timestamps are at most 60 s old, so the failure is captured 58 s ago.
        let s = report_infrared(&mut core, status, 2_000);
        assert_eq!(s["camera"]["infrared_status"], status);
        assert_eq!(s["camera"]["sensor"], "color");
        assert_eq!(s["camera"]["status"], before["camera"]["status"]);
        assert_eq!(
            s["camera"]["display_status"],
            before["camera"]["display_status"]
        );
        assert_eq!(s["camera"]["retry_in_ms"], before["camera"]["retry_in_ms"]);
        assert_eq!(s["camera"]["mode"], before["camera"]["mode"]);
        assert_eq!(s["camera"]["presence"], before["camera"]["presence"]);
        assert_eq!(
            s["camera"]["presence_sensor"],
            before["camera"]["presence_sensor"]
        );
        // An infrared failure is not a camera failure, so no camera_failure line is logged.
        let lines = core.drain_diagnostics();
        assert!(lines.iter().all(|line| !line.contains("camera_failure")));
        // A color presence observation still works while the failure is pending.
        let s = presence_sample(&mut core, "present", 3_000);
        assert_eq!(s["camera"]["presence"], "present");
        assert_eq!(s["camera"]["presence_sensor"], "color");
        assert_eq!(s["camera"]["sensor"], "color");
        assert_eq!(s["camera"]["infrared_status"], status);
        // The retry is due 10 minutes after the failure, which accepted timestamps cannot reach.
        // This only checks that a color sample captured now does not make the retry due. The
        // 10-minute boundary itself is covered by the unit tests in src/infrared.rs.
        let s = presence_sample(&mut core, "present", 59_900);
        assert_eq!(s["camera"]["sensor"], "color");
        assert_eq!(s["camera"]["infrared_status"], status);
    }
}

#[test]
fn a_generation_change_clears_a_pending_infrared_failure() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    discover_monitor(&mut core, "screen", json!(70));
    enable_presence(&mut core);
    report_infrared(&mut core, "available", 500);
    let s = report_infrared(&mut core, "busy", 1_000);
    assert_eq!(s["camera"]["sensor"], "color");
    assert_eq!(s["camera"]["infrared_status"], "busy");
    // Turning the setting off bumps the generation, which clears the failure and shows off.
    let s = send(
        &mut core,
        json!({"type":"update_settings","settings":{"infrared_presence":false}}),
    );
    assert_eq!(s["camera"]["infrared_status"], "off");
    // Turning it back on bumps the generation again. The kept capability is used at once, and
    // the busy failure does not come back although its 10-minute retry was still pending.
    let s = send(
        &mut core,
        json!({"type":"update_settings","settings":{"infrared_presence":true}}),
    );
    assert_eq!(s["camera"]["infrared_status"], "ready");
    assert_eq!(s["camera"]["sensor"], "infrared");
    assert_eq!(s["camera"]["infrared_available"].as_bool(), Some(true));
}

#[test]
fn a_power_event_does_not_clear_a_pending_infrared_failure() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    discover_monitor(&mut core, "screen", json!(70));
    enable_presence(&mut core);
    report_infrared(&mut core, "available", 500);
    let s = report_infrared(&mut core, "busy", 1_000);
    assert_eq!(s["camera"]["infrared_status"], "busy");
    assert_eq!(s["camera"]["sensor"], "color");
    // The power event bumps the camera generation, but it is neither a settings save nor a
    // resume, so the 10-minute wait of the busy failure stays in place.
    let before = generation(&core);
    let s = send(&mut core, json!({"type":"power","on_battery":false}));
    assert!(s["camera"]["generation"].as_u64().unwrap() > before);
    assert_eq!(s["camera"]["infrared_status"], "busy");
    assert_eq!(s["camera"]["sensor"], "color");
    assert_eq!(s["camera"]["infrared_available"].as_bool(), Some(true));
}

#[test]
fn a_settings_save_that_changes_infrared_presence_clears_a_pending_infrared_failure() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    discover_monitor(&mut core, "screen", json!(70));
    enable_presence(&mut core);
    report_infrared(&mut core, "available", 500);
    let s = report_infrared(&mut core, "busy", 1_000);
    assert_eq!(s["camera"]["infrared_status"], "busy");
    // Saving a changed infrared_presence ends the wait: once the setting is back on, the sensor
    // is used at once instead of waiting out the 10-minute busy retry.
    send(
        &mut core,
        json!({"type":"update_settings","settings":{"infrared_presence":false}}),
    );
    let s = send(
        &mut core,
        json!({"type":"update_settings","settings":{"infrared_presence":true}}),
    );
    assert_eq!(s["camera"]["infrared_status"], "ready");
    assert_eq!(s["camera"]["sensor"], "infrared");
}

#[test]
fn a_camera_change_resets_the_infrared_report_clock() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    discover_monitor(&mut core, "screen", json!(70));
    enable_presence(&mut core);
    report_infrared(&mut core, "available", 1_000);
    report_infrared(&mut core, "unusable", 5_000);
    // Another camera: the infrared capability of the old camera is dropped until it is reported.
    let s = send(
        &mut core,
        json!({"type":"update_settings","settings":{"selected_camera_id":"camera-b"}}),
    );
    assert_eq!(s["camera"]["infrared_available"].as_bool(), Some(false));
    assert_eq!(s["camera"]["infrared_status"], "none");
    assert_eq!(s["camera"]["sensor"], "color");
    // Older than the 5 s report of the old camera, so it is accepted only because the camera
    // change reset the infrared report clock.
    let s = report_infrared(&mut core, "available", 3_000);
    assert_eq!(s["camera"]["infrared_available"].as_bool(), Some(true));
}

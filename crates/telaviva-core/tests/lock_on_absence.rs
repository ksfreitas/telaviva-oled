use serde_json::{json, Value};
use std::path::{Path, PathBuf};
use telaviva_core::{Core, CoreOptions};

fn send(core: &mut Core, event: Value) -> Value {
    core.submit_json(&serde_json::to_vec(&event).unwrap())
        .unwrap();
    core.snapshot_value().unwrap()
}

// Like send, but returns the command error so the test can check that nothing changed.
fn try_send(core: &mut Core, event: Value) -> Result<(), String> {
    core.submit_json(&serde_json::to_vec(&event).unwrap())
}

// A stable monitor with supported brightness, the shape the shell reports for a DDC display.
fn monitor_object(id: &str) -> Value {
    json!({
        "id": id,
        "name": id,
        "identity_status": "stable",
        "connection_path": "usb",
        "brightness": {"supported": true, "value": 50, "raw": 50, "min": 0, "max": 100},
        "volume": {"supported": false, "value": null, "raw": null, "min": 0, "max": 100}
    })
}

// Like monitor_object, at the given brightness level (0..=100).
fn monitor_at(id: &str, level: u64) -> Value {
    let mut monitor = monitor_object(id);
    monitor["brightness"]["value"] = json!(level);
    monitor["brightness"]["raw"] = json!(level);
    monitor
}

fn discover(core: &mut Core, monitor: Value) -> Value {
    send(
        core,
        json!({"type": "monitor_discovered", "monitor": monitor}),
    )
}

fn update(core: &mut Core, settings: Value) -> Value {
    send(
        core,
        json!({"type": "update_settings", "settings": settings}),
    )
}

fn try_update(core: &mut Core, settings: Value) -> Result<(), String> {
    try_send(
        core,
        json!({"type": "update_settings", "settings": settings}),
    )
}

// Turns presence protection on with AC power, as the shells report it.
fn enable_camera(core: &mut Core) -> Value {
    send(core, json!({"type": "power", "on_battery": false}));
    update(core, json!({"presence_protection_enabled": true}))
}

// One bright protected monitor keeps the camera in face mode, so absence can dim it.
// The lock option is set only when asked, so the default case can be tested on its own.
fn camera_core(lock_on: bool) -> Core {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    discover(&mut core, monitor_at("m1", 50));
    enable_camera(&mut core);
    if lock_on {
        update(&mut core, json!({"lock_on_absence": true}));
    }
    core
}

// Presence samples carry the current camera generation, as the shell tags them.
fn presence_sample(core: &mut Core, status: &str, offset_ms: u64) -> Value {
    let generation = core.snapshot_value().unwrap()["camera"]["generation"].clone();
    send(
        core,
        json!({"type": "presence_observation", "status": status, "captured_at_ms": capture_time(offset_ms), "camera_generation": generation}),
    )
}

// An unavailable sample carries the camera status the shell reports with it.
fn unavailable_sample(core: &mut Core, offset_ms: u64) -> Value {
    let generation = core.snapshot_value().unwrap()["camera"]["generation"].clone();
    send(
        core,
        json!({"type": "presence_observation", "status": "unavailable", "camera_status": "unavailable", "captured_at_ms": capture_time(offset_ms), "camera_generation": generation}),
    )
}

// Same clock as the other contract suites: a minute in the past, so offsets stay ordered.
fn capture_time(offset_ms: u64) -> u64 {
    let now_ms = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_millis() as u64;
    now_ms - 60_000 + offset_ms
}

// A face, then four absent samples. The first three absent samples after the face only confirm
// the absence. The fourth dims the protected display and arms the stage, at offset 2_000.
fn arm(core: &mut Core) {
    presence_sample(core, "present", 1_000);
    presence_sample(core, "absent", 1_250);
    presence_sample(core, "absent", 1_500);
    presence_sample(core, "absent", 1_750);
    presence_sample(core, "absent", 2_000);
}

// The shell reports the result of its lock attempt for the given request token.
fn lock_result(core: &mut Core, token: u64, ok: bool) -> Value {
    send(
        core,
        json!({"type": "lock_result", "token": token, "ok": ok}),
    )
}

fn dimmed(snapshot: &Value) -> bool {
    snapshot["monitors"][0]["presence_dimmed"] == true
}

// Settings files are per test, so parallel tests never share a path.
fn temp_root(name: &str) -> PathBuf {
    let root = std::env::temp_dir().join(format!("telaviva-lock-{name}-{}", std::process::id()));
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
fn lock_defaults_to_off_and_snapshot_shows_idle() {
    let core = Core::new(CoreOptions::default()).unwrap();
    let snapshot = core.snapshot_value().unwrap();
    assert_eq!(
        snapshot["lock"],
        json!({"enabled": false, "stage": "idle", "requested": false, "token": null, "action": "lock"})
    );
    assert_eq!(snapshot["settings"]["lock_on_absence"], false);
    assert_eq!(snapshot["settings"]["lock_delay_s"].as_f64(), Some(5.0));
    // With the option off, the same absence pattern dims the display but never arms or requests.
    let mut core = camera_core(false);
    arm(&mut core);
    let s = presence_sample(&mut core, "absent", 12_000);
    assert!(dimmed(&s));
    assert_eq!(s["lock"]["stage"], "idle");
    assert_eq!(s["lock"]["requested"], false);
    assert!(s["lock"]["token"].is_null());
}

#[test]
fn absence_action_defaults_to_lock() {
    let core = Core::new(CoreOptions::default()).unwrap();
    let snapshot = core.snapshot_value().unwrap();
    assert_eq!(snapshot["settings"]["absence_action"], "lock");
    assert_eq!(snapshot["lock"]["action"], "lock");
}

#[test]
fn lock_stage_arms_on_the_sample_that_dims() {
    // A fresh core has no earlier face, so the first absent sample dims and arms at once.
    let mut core = camera_core(true);
    let first = presence_sample(&mut core, "absent", 1_000);
    assert!(dimmed(&first));
    assert_eq!(first["lock"]["stage"], "armed");
    assert_eq!(first["lock"]["enabled"], true);
    assert_eq!(first["lock"]["requested"], false);
    assert!(first["lock"]["token"].is_null());
}

#[test]
fn lock_stage_waits_for_the_fourth_absent_after_a_face() {
    let mut core = camera_core(true);
    presence_sample(&mut core, "present", 1_000);
    // The first three absent samples after the face only confirm the absence.
    for offset in [1_250, 1_500, 1_750] {
        let s = presence_sample(&mut core, "absent", offset);
        assert!(!dimmed(&s));
        assert_eq!(s["lock"]["stage"], "idle");
    }
    let fourth = presence_sample(&mut core, "absent", 2_000);
    assert!(dimmed(&fourth));
    assert_eq!(fourth["lock"]["stage"], "armed");
    assert_eq!(fourth["lock"]["requested"], false);
    assert!(fourth["lock"]["token"].is_null());
}

#[test]
fn no_lock_request_before_the_delay() {
    let mut core = camera_core(true);
    arm(&mut core);
    let s = presence_sample(&mut core, "absent", 6_000);
    // Four seconds after arming is still inside the default five-second delay.
    assert_eq!(s["lock"]["stage"], "armed");
    assert_eq!(s["lock"]["requested"], false);
}

#[test]
fn lock_request_is_issued_at_the_delay_with_a_token() {
    let mut core = camera_core(true);
    arm(&mut core);
    let s = presence_sample(&mut core, "absent", 7_000);
    // Five seconds after arming, by captured_at_ms, reaches the default delay.
    assert_eq!(s["lock"]["stage"], "requested");
    assert_eq!(s["lock"]["requested"], true);
    assert_eq!(s["lock"]["token"], 1);
}

#[test]
fn lock_delay_setting_changes_the_wait() {
    let mut core = camera_core(true);
    update(&mut core, json!({"lock_delay_s": 10}));
    arm(&mut core);
    let s = presence_sample(&mut core, "absent", 7_000);
    // Five seconds after arming is inside the new ten-second delay.
    assert_eq!(s["lock"]["stage"], "armed");
    let s = presence_sample(&mut core, "absent", 12_000);
    assert_eq!(s["lock"]["stage"], "requested");
    assert_eq!(s["lock"]["token"], 1);
}

#[test]
fn lock_delay_is_range_checked() {
    let mut core = camera_core(true);
    let before = core.snapshot_value().unwrap();
    for invalid in [0, 301] {
        assert_eq!(
            try_update(&mut core, json!({"lock_delay_s": invalid})),
            Err("lock delay out of range".to_string())
        );
    }
    // Rejected updates store nothing and do not bump the revision.
    let after = core.snapshot_value().unwrap();
    assert_eq!(after["settings"]["lock_delay_s"].as_f64(), Some(5.0));
    assert_eq!(after["revision"], before["revision"]);
    for valid in [1, 60, 120, 300] {
        let s = update(&mut core, json!({"lock_delay_s": valid}));
        assert_eq!(s["settings"]["lock_delay_s"].as_f64(), Some(valid as f64));
    }
}

#[test]
fn stored_lock_delay_outside_the_range_is_clamped_on_load() {
    let root = temp_root("delay-clamp");
    let path = root.join("settings.json");
    std::fs::write(
        &path,
        br#"{"schema_version":1,"lock_on_absence":true,"lock_delay_s":500,"presence_protection_enabled":true}"#,
    )
    .unwrap();
    let core = persisted_core(&path);
    let s = core.snapshot_value().unwrap();
    assert_eq!(s["settings"]["lock_delay_s"].as_f64(), Some(300.0));
    // The unrelated settings are kept, so the file was loaded rather than replaced by defaults.
    assert_eq!(s["settings"]["lock_on_absence"], true);
    assert_eq!(s["settings"]["presence_protection_enabled"], true);
    assert!(!root.join("settings.json.corrupt").exists());
    drop(core);

    std::fs::write(
        &path,
        br#"{"schema_version":1,"lock_on_absence":true,"lock_delay_s":0,"presence_protection_enabled":true}"#,
    )
    .unwrap();
    let core = persisted_core(&path);
    let s = core.snapshot_value().unwrap();
    assert_eq!(s["settings"]["lock_delay_s"].as_f64(), Some(1.0));
    assert_eq!(s["settings"]["lock_on_absence"], true);
    assert!(!root.join("settings.json.corrupt").exists());
    let _ = std::fs::remove_dir_all(root);
}

#[test]
fn stored_absence_action_falls_back_to_lock_on_load() {
    let root = temp_root("action-load");
    let path = root.join("settings.json");
    // A 0.1.7 file has no absence_action. It loads as lock, with its other preferences kept.
    std::fs::write(
        &path,
        br#"{"schema_version":1,"lock_on_absence":true,"lock_delay_s":30,"presence_protection_enabled":true}"#,
    )
    .unwrap();
    let core = persisted_core(&path);
    let s = core.snapshot_value().unwrap();
    assert_eq!(s["settings"]["absence_action"], "lock");
    assert_eq!(s["settings"]["lock_on_absence"], true);
    assert_eq!(s["settings"]["lock_delay_s"].as_f64(), Some(30.0));
    assert_eq!(s["lock"]["enabled"], true);
    assert!(!root.join("settings.json.corrupt").exists());
    drop(core);

    // An unknown value is read as lock, and the other preferences are not reset.
    std::fs::write(
        &path,
        br#"{"schema_version":1,"lock_on_absence":true,"lock_delay_s":30,"absence_action":"bogus","presence_protection_enabled":true}"#,
    )
    .unwrap();
    let core = persisted_core(&path);
    let s = core.snapshot_value().unwrap();
    assert_eq!(s["settings"]["absence_action"], "lock");
    assert_eq!(s["settings"]["lock_on_absence"], true);
    assert_eq!(s["settings"]["lock_delay_s"].as_f64(), Some(30.0));
    assert_eq!(s["settings"]["presence_protection_enabled"], true);
    assert!(!root.join("settings.json.corrupt").exists());
    let _ = std::fs::remove_dir_all(root);
}

#[test]
fn stored_absence_action_of_wrong_type_loads_as_lock() {
    let root = temp_root("action-type");
    let path = root.join("settings.json");
    // A non-string absence action reads as lock. The file is kept, not reset to defaults.
    std::fs::write(
        &path,
        br#"{"schema_version":1,"lock_on_absence":true,"lock_delay_s":30,"absence_action":42}"#,
    )
    .unwrap();
    let core = persisted_core(&path);
    let s = core.snapshot_value().unwrap();
    assert_eq!(s["settings"]["absence_action"], "lock");
    assert_eq!(s["settings"]["lock_on_absence"], true);
    assert_eq!(s["settings"]["lock_delay_s"].as_f64(), Some(30.0));
    assert_eq!(s["lock"]["enabled"], true);
    assert!(!root.join("settings.json.corrupt").exists());
    drop(core);
    let _ = std::fs::remove_dir_all(root);
}

#[test]
fn present_sample_cancels_the_armed_stage() {
    let mut core = camera_core(true);
    arm(&mut core);
    let s = presence_sample(&mut core, "present", 3_000);
    assert_eq!(s["lock"]["stage"], "idle");
    assert!(!dimmed(&s));
}

#[test]
fn insufficient_light_never_requests_a_lock() {
    let mut core = camera_core(true);
    arm(&mut core);
    let s = presence_sample(&mut core, "insufficient_light", 3_000);
    assert_eq!(s["lock"]["stage"], "idle");
    // Two usable-light samples bring the camera back to face mode. The next absent sample then
    // starts a new episode at once: it dims and arms, and the delay counts from that sample.
    presence_sample(&mut core, "usable_light", 4_000);
    presence_sample(&mut core, "usable_light", 5_000);
    let s = presence_sample(&mut core, "absent", 8_000);
    assert!(dimmed(&s));
    assert_eq!(s["lock"]["stage"], "armed");
    assert_eq!(s["lock"]["requested"], false);
    assert!(s["lock"]["token"].is_null());
}

#[test]
fn unavailable_camera_cancels_the_stage() {
    let mut core = camera_core(true);
    arm(&mut core);
    let s = unavailable_sample(&mut core, 3_000);
    assert_eq!(s["lock"]["stage"], "idle");
    assert_eq!(s["lock"]["requested"], false);
}

#[test]
fn inactive_session_cancels_the_stage() {
    let mut core = camera_core(true);
    arm(&mut core);
    let s = send(
        &mut core,
        json!({"type": "keep_awake_session", "active": false}),
    );
    assert_eq!(s["lock"]["stage"], "idle");
    assert_eq!(s["lock"]["requested"], false);
}

#[test]
fn disabling_the_option_or_protection_cancels_the_stage() {
    let mut core = camera_core(true);
    arm(&mut core);
    let s = update(&mut core, json!({"lock_on_absence": false}));
    assert_eq!(s["lock"]["enabled"], false);
    assert_eq!(s["lock"]["stage"], "idle");

    let mut core = camera_core(true);
    arm(&mut core);
    let s = update(&mut core, json!({"presence_protection_enabled": false}));
    assert_eq!(s["lock"]["stage"], "idle");
    assert_eq!(s["lock"]["requested"], false);
}

#[test]
fn one_request_per_episode() {
    let mut core = camera_core(true);
    arm(&mut core);
    let s = presence_sample(&mut core, "absent", 7_000);
    assert_eq!(s["lock"]["token"], 1);
    // A further absent sample in the same episode keeps the same request.
    let s = presence_sample(&mut core, "absent", 8_000);
    assert_eq!(s["lock"]["stage"], "requested");
    assert_eq!(s["lock"]["token"], 1);
    let s = lock_result(&mut core, 1, true);
    assert_eq!(s["lock"]["stage"], "locked");
    assert_eq!(s["lock"]["requested"], false);
    // Later absent samples in the same episode never issue a second request.
    let s = presence_sample(&mut core, "absent", 9_000);
    assert_eq!(s["lock"]["stage"], "locked");
    assert_eq!(s["lock"]["requested"], false);
    assert_eq!(s["lock"]["token"], 1);
}

#[test]
fn failed_lock_keeps_the_dim_and_does_not_retry() {
    let mut core = camera_core(true);
    arm(&mut core);
    presence_sample(&mut core, "absent", 7_000);
    let s = lock_result(&mut core, 1, false);
    assert_eq!(s["lock"]["stage"], "failed");
    assert_eq!(s["lock"]["requested"], false);
    assert!(dimmed(&s));
    // A further absent sample keeps the failure and does not retry.
    let s = presence_sample(&mut core, "absent", 8_000);
    assert_eq!(s["lock"]["stage"], "failed");
    assert_eq!(s["lock"]["requested"], false);
    // A present sample ends the episode and restores the display.
    let s = presence_sample(&mut core, "present", 9_000);
    assert_eq!(s["lock"]["stage"], "idle");
    assert!(!dimmed(&s));
    // A new absence episode needs four absent samples after the face. The fourth arms the stage,
    // and the delay then issues token 2.
    for offset in [10_000, 11_000, 12_000] {
        let s = presence_sample(&mut core, "absent", offset);
        assert!(!dimmed(&s));
        assert_eq!(s["lock"]["stage"], "idle");
    }
    let s = presence_sample(&mut core, "absent", 13_000);
    assert!(dimmed(&s));
    assert_eq!(s["lock"]["stage"], "armed");
    let s = presence_sample(&mut core, "absent", 18_000);
    assert_eq!(s["lock"]["stage"], "requested");
    assert_eq!(s["lock"]["requested"], true);
    assert_eq!(s["lock"]["token"], 2);
}

#[test]
fn lock_result_with_a_wrong_token_is_ignored() {
    let mut core = camera_core(true);
    arm(&mut core);
    presence_sample(&mut core, "absent", 7_000);
    let s = lock_result(&mut core, 99, true);
    assert_eq!(s["lock"]["stage"], "requested");
    assert_eq!(s["lock"]["requested"], true);
    assert_eq!(s["lock"]["token"], 1);
    let s = lock_result(&mut core, 99, false);
    assert_eq!(s["lock"]["stage"], "requested");
    assert_eq!(s["lock"]["token"], 1);
}

#[test]
fn lock_result_outside_a_request_is_ignored() {
    let mut core = camera_core(true);
    assert!(try_send(
        &mut core,
        json!({"type": "lock_result", "token": 1, "ok": true})
    )
    .is_ok());
    let s = core.snapshot_value().unwrap();
    assert_eq!(s["lock"]["stage"], "idle");
    assert_eq!(s["lock"]["requested"], false);
    assert!(s["lock"]["token"].is_null());
}

#[test]
fn locked_session_suspends_the_camera_and_unlock_resumes_it() {
    let mut core = camera_core(true);
    arm(&mut core);
    presence_sample(&mut core, "absent", 7_000);
    lock_result(&mut core, 1, true);
    let before = core.snapshot_value().unwrap()["camera"]["generation"]
        .as_u64()
        .unwrap();
    // The session is locked, so the camera stops sampling.
    let s = send(
        &mut core,
        json!({"type": "keep_awake_session", "active": false}),
    );
    assert_eq!(s["camera"]["mode"], "suspended");
    // Unlock returns the stage to idle and resumes the camera with a new generation.
    let s = send(
        &mut core,
        json!({"type": "keep_awake_session", "active": true}),
    );
    assert_eq!(s["lock"]["stage"], "idle");
    assert_eq!(s["camera"]["mode"], "face");
    assert!(s["camera"]["generation"].as_u64().unwrap() > before);
}

fn session(core: &mut Core, active: bool) -> Value {
    send(
        core,
        json!({"type": "keep_awake_session", "active": active}),
    )
}

// Arms, then requests a lock with token 1 at 7_000.
fn requested_core() -> Core {
    let mut core = camera_core(true);
    arm(&mut core);
    let s = presence_sample(&mut core, "absent", 7_000);
    assert_eq!(s["lock"]["stage"], "requested");
    core
}

#[test]
fn session_inactive_before_lock_result_keeps_the_lock() {
    let mut core = requested_core();
    // The session locks before the shell confirms it: the request stays.
    let s = session(&mut core, false);
    assert_eq!(s["lock"]["stage"], "requested");
    assert_eq!(s["lock"]["token"], 1);
    let s = lock_result(&mut core, 1, true);
    assert_eq!(s["lock"]["stage"], "locked");
    assert_eq!(s["lock"]["requested"], false);
    // The camera is held while the session stays locked.
    assert_eq!(s["camera"]["mode"], "suspended");
    let s = session(&mut core, true);
    assert_eq!(s["lock"]["stage"], "idle");
    assert_eq!(s["camera"]["mode"], "face");
}

#[test]
fn requested_without_a_result_ends_when_the_session_is_active_again() {
    let mut core = requested_core();
    session(&mut core, false);
    let s = session(&mut core, true);
    assert_eq!(s["lock"]["stage"], "idle");
    assert_eq!(s["lock"]["requested"], false);
    // A result that arrives afterwards matches no request.
    let s = lock_result(&mut core, 1, true);
    assert_eq!(s["lock"]["stage"], "idle");
}

#[test]
fn late_success_after_failed_report_reaches_locked() {
    let mut core = requested_core();
    // The shell gave up after its window, then the session locked, then the success arrived late.
    let s = lock_result(&mut core, 1, false);
    assert_eq!(s["lock"]["stage"], "failed");
    let s = session(&mut core, false);
    assert_eq!(s["lock"]["stage"], "failed");
    // A late failure changes nothing.
    let s = lock_result(&mut core, 1, false);
    assert_eq!(s["lock"]["stage"], "failed");
    let s = lock_result(&mut core, 1, true);
    assert_eq!(s["lock"]["stage"], "locked");
    assert_eq!(s["lock"]["token"], 1);
    assert_eq!(s["camera"]["mode"], "suspended");
    let s = session(&mut core, true);
    assert_eq!(s["lock"]["stage"], "idle");
}

#[test]
fn success_for_a_failed_stage_is_ignored_while_the_session_is_active() {
    let mut core = requested_core();
    lock_result(&mut core, 1, false);
    let s = lock_result(&mut core, 1, true);
    assert_eq!(s["lock"]["stage"], "failed");
}

#[test]
fn lock_failed_diagnostic_carries_the_error_code() {
    let mut core = requested_core();
    core.drain_diagnostics();
    send(
        &mut core,
        json!({"type": "lock_result", "token": 1, "ok": false, "error": "not_confirmed"}),
    );
    let lines = core.drain_diagnostics();
    assert!(
        lines
            .iter()
            .any(|l| l == "lock_failed action=lock error=not_confirmed"),
        "lines were {lines:?}"
    );
}

#[test]
fn lock_result_rejects_malformed_fields() {
    let mut core = requested_core();
    let long = "x".repeat(65);
    let cases = [
        json!({"type": "lock_result", "token": "1", "ok": true}),
        json!({"type": "lock_result", "token": 1.5, "ok": true}),
        json!({"type": "lock_result", "token": -1, "ok": true}),
        json!({"type": "lock_result", "ok": true}),
        json!({"type": "lock_result", "token": 1, "ok": "true"}),
        json!({"type": "lock_result", "token": 1}),
        json!({"type": "lock_result", "token": 1, "ok": false, "error": 7}),
        json!({"type": "lock_result", "token": 1, "ok": false, "error": long}),
    ];
    for event in cases {
        assert!(try_send(&mut core, event.clone()).is_err(), "{event}");
        let s = core.snapshot_value().unwrap();
        assert_eq!(s["lock"]["stage"], "requested", "{event}");
        assert_eq!(s["lock"]["token"], 1);
    }
    // A 64-character error is accepted.
    let ok = "x".repeat(64);
    assert!(try_send(
        &mut core,
        json!({"type": "lock_result", "token": 1, "ok": false, "error": ok})
    )
    .is_ok());
    assert_eq!(core.snapshot_value().unwrap()["lock"]["stage"], "failed");
}

#[test]
fn lock_result_from_an_earlier_episode_is_ignored() {
    let mut core = requested_core();
    // A present sample ends the episode before the result arrives.
    let s = presence_sample(&mut core, "present", 8_000);
    assert_eq!(s["lock"]["stage"], "idle");
    let s = lock_result(&mut core, 1, true);
    assert_eq!(s["lock"]["stage"], "idle");
    // A new episode takes token 2, and the old token still matches nothing. It starts after the
    // face of 8_000: four absent samples arm the stage, and the delay then requests.
    presence_sample(&mut core, "absent", 9_000);
    presence_sample(&mut core, "absent", 10_000);
    presence_sample(&mut core, "absent", 11_000);
    let s = presence_sample(&mut core, "absent", 12_000);
    assert_eq!(s["lock"]["stage"], "armed");
    let s = presence_sample(&mut core, "absent", 17_000);
    assert_eq!(s["lock"]["stage"], "requested");
    assert_eq!(s["lock"]["token"], 2);
    let s = lock_result(&mut core, 1, true);
    assert_eq!(s["lock"]["stage"], "requested");
    assert_eq!(s["lock"]["token"], 2);
}

#[test]
fn disabling_the_option_while_locked_releases_the_hold() {
    let mut core = requested_core();
    lock_result(&mut core, 1, true);
    let s = session(&mut core, false);
    assert_eq!(s["camera"]["mode"], "suspended");
    let s = update(&mut core, json!({"lock_on_absence": false}));
    assert_eq!(s["lock"]["stage"], "idle");
    assert_eq!(s["camera"]["mode"], "face");

    // With the session active, a present sample (the dim clears) also ends the locked stage.
    let mut core = requested_core();
    lock_result(&mut core, 1, true);
    let s = presence_sample(&mut core, "present", 8_000);
    assert_eq!(s["lock"]["stage"], "idle");
    assert!(!dimmed(&s));

    // And so does turning the option off while the session is active.
    let mut core = requested_core();
    lock_result(&mut core, 1, true);
    let s = update(&mut core, json!({"lock_on_absence": false}));
    assert_eq!(s["lock"]["stage"], "idle");
}

#[test]
fn second_lock_after_unlock_uses_token_two() {
    let mut core = requested_core();
    lock_result(&mut core, 1, true);
    session(&mut core, false);
    let s = session(&mut core, true);
    assert_eq!(s["lock"]["stage"], "idle");
    // The next absence episode starts with a face, then four absent samples arm the stage again,
    // and the delay issues the next token.
    presence_sample(&mut core, "present", 19_000);
    presence_sample(&mut core, "absent", 20_000);
    presence_sample(&mut core, "absent", 21_000);
    presence_sample(&mut core, "absent", 22_000);
    let s = presence_sample(&mut core, "absent", 23_000);
    assert_eq!(s["lock"]["stage"], "armed");
    let s = presence_sample(&mut core, "absent", 28_000);
    assert_eq!(s["lock"]["stage"], "requested");
    assert_eq!(s["lock"]["token"], 2);
}

#[test]
fn lock_settings_reject_wrong_types() {
    let mut core = camera_core(true);
    let before = core.snapshot_value().unwrap();
    let invalid = [
        json!({"lock_on_absence": "yes"}),
        json!({"lock_on_absence": 1}),
        json!({"lock_on_absence": null}),
        json!({"lock_delay_s": "5"}),
        json!({"lock_delay_s": true}),
        json!({"lock_delay_s": null}),
    ];
    for settings in invalid {
        assert!(
            try_update(&mut core, settings.clone()).is_err(),
            "{settings}"
        );
    }
    let after = core.snapshot_value().unwrap();
    assert_eq!(after["settings"]["lock_on_absence"], true);
    assert_eq!(after["settings"]["lock_delay_s"].as_f64(), Some(5.0));
    assert_eq!(after["revision"], before["revision"]);
}

#[test]
fn absence_action_rejects_unknown_values() {
    let mut core = camera_core(true);
    update(&mut core, json!({"absence_action": "screensaver"}));
    let before = core.snapshot_value().unwrap();
    for invalid in [json!("other"), json!(42)] {
        assert_eq!(
            try_update(&mut core, json!({"absence_action": invalid})),
            Err("unsupported absence action".to_string())
        );
    }
    // Rejected updates store nothing and do not bump the revision.
    let after = core.snapshot_value().unwrap();
    assert_eq!(after["settings"]["absence_action"], "screensaver");
    assert_eq!(after["revision"], before["revision"]);
}

#[test]
fn lock_settings_persist_across_restart() {
    let root = temp_root("persist");
    let path = root.join("settings.json");
    let mut core = persisted_core(&path);
    let s = update(
        &mut core,
        json!({"lock_on_absence": true, "lock_delay_s": 12}),
    );
    assert_eq!(s["settings"]["lock_on_absence"], true);
    drop(core);

    let core = persisted_core(&path);
    let s = core.snapshot_value().unwrap();
    assert_eq!(s["settings"]["lock_on_absence"], true);
    assert_eq!(s["settings"]["lock_delay_s"].as_f64(), Some(12.0));
    assert_eq!(s["lock"]["enabled"], true);
    assert_eq!(s["lock"]["stage"], "idle");
    drop(core);
    let _ = std::fs::remove_dir_all(root);
}

#[test]
fn absence_action_screensaver_persists_across_restart() {
    let root = temp_root("action-persist");
    let path = root.join("settings.json");
    let mut core = persisted_core(&path);
    let s = update(&mut core, json!({"absence_action": "screensaver"}));
    assert_eq!(s["settings"]["absence_action"], "screensaver");
    drop(core);

    let core = persisted_core(&path);
    let s = core.snapshot_value().unwrap();
    assert_eq!(s["settings"]["absence_action"], "screensaver");
    assert!(!root.join("settings.json.corrupt").exists());
    drop(core);
    let _ = std::fs::remove_dir_all(root);
}

// The shell answers the queued brightness write of the protected display.
fn answer_dim_write(core: &mut Core, ok: bool) -> Value {
    let write = core.snapshot_value().unwrap()["pending_actions"][0].clone();
    assert_eq!(write["kind"], "set_brightness");
    let mut result = json!({
        "type": "hardware_result",
        "action_id": write["id"],
        "generation": write["generation"],
        "ok": ok
    });
    if !ok {
        result["error"] = json!("io");
    }
    send(core, result)
}

// The shell reports the screensaver state, as the OS screensaver starts or ends.
fn screensaver_state(core: &mut Core, state: &str) -> Value {
    send(core, json!({"type": "screensaver", "state": state}))
}

// True while the protected display lists the presence dim among its brightness reasons.
fn presence_reason(snapshot: &Value) -> bool {
    snapshot["monitors"][0]["brightness"]["reasons"]
        .as_array()
        .is_some_and(|reasons| reasons.contains(&json!("presence")))
}

// Arms with the screensaver action and a one-second delay, answers the dim write, then requests
// the screensaver with token 1 at 3_000.
fn screensaver_requested_core() -> Core {
    let mut core = camera_core(true);
    update(
        &mut core,
        json!({"absence_action": "screensaver", "lock_delay_s": 1}),
    );
    arm(&mut core);
    answer_dim_write(&mut core, true);
    let s = presence_sample(&mut core, "absent", 3_000);
    assert_eq!(s["lock"]["stage"], "requested");
    assert_eq!(s["lock"]["action"], "screensaver");
    assert_eq!(s["lock"]["token"], 1);
    core
}

// The shell confirms the screensaver while it runs, so the stage is locked.
fn screensaver_locked_core() -> Core {
    let mut core = screensaver_requested_core();
    screensaver_state(&mut core, "active");
    let s = lock_result(&mut core, 1, true);
    assert_eq!(s["lock"]["stage"], "locked");
    core
}

#[test]
fn a_request_keeps_its_action_when_the_setting_changes() {
    let mut core = screensaver_requested_core();
    let s = update(&mut core, json!({"absence_action": "lock"}));
    assert_eq!(s["lock"]["stage"], "requested");
    assert_eq!(s["lock"]["action"], "screensaver");
    // A present sample ends the request, and the action follows the setting again.
    let s = presence_sample(&mut core, "present", 4_000);
    assert_eq!(s["lock"]["stage"], "idle");
    assert_eq!(s["lock"]["action"], "lock");
}

#[test]
fn screensaver_hold_keeps_the_camera_and_the_dim_while_the_saver_runs() {
    let mut core = screensaver_requested_core();
    screensaver_state(&mut core, "active");
    let s = lock_result(&mut core, 1, true);
    assert_eq!(s["lock"]["stage"], "locked");
    assert_eq!(s["lock"]["requested"], false);
    assert_eq!(s["camera"]["display_status"], "suspended");
    assert!(presence_reason(&s));
}

#[test]
fn screensaver_release_resumes_the_camera_and_keeps_the_dim_until_a_present_sample() {
    let mut core = screensaver_locked_core();
    let s = screensaver_state(&mut core, "inactive");
    assert_eq!(s["lock"]["stage"], "idle");
    assert_eq!(s["camera"]["mode"], "face");
    assert_ne!(s["camera"]["display_status"], "suspended");
    // The dim stays after the release until a present sample clears it.
    assert!(dimmed(&s));
    assert!(presence_reason(&s));
    let s = presence_sample(&mut core, "present", 8_000);
    assert!(!dimmed(&s));
    assert!(!presence_reason(&s));
}

#[test]
fn lock_result_while_the_saver_is_inactive_releases_the_stage() {
    let mut core = screensaver_requested_core();
    screensaver_state(&mut core, "inactive");
    let s = lock_result(&mut core, 1, true);
    // The core syncs after every accepted command, so the release is already in this snapshot.
    assert_eq!(s["lock"]["stage"], "idle");
    assert_eq!(s["lock"]["requested"], false);
    assert_eq!(s["camera"]["mode"], "face");
    assert_ne!(s["camera"]["display_status"], "suspended");
}

#[test]
fn a_user_started_screensaver_never_holds_the_camera_or_locks() {
    let mut core = camera_core(true);
    update(&mut core, json!({"absence_action": "screensaver"}));
    // Idle: a screensaver the user starts holds nothing.
    let s = screensaver_state(&mut core, "active");
    assert_eq!(s["lock"]["stage"], "idle");
    assert_eq!(s["camera"]["mode"], "face");
    screensaver_state(&mut core, "inactive");
    // Armed: the same screensaver does not turn the stage into locked.
    arm(&mut core);
    let s = screensaver_state(&mut core, "active");
    assert_eq!(s["lock"]["stage"], "armed");
    assert_eq!(s["camera"]["mode"], "face");
    assert_ne!(s["camera"]["display_status"], "suspended");
    // The delay elapses while the saver still runs: the request waits, so nothing is requested.
    answer_dim_write(&mut core, true);
    let s = presence_sample(&mut core, "absent", 7_000);
    assert_eq!(s["lock"]["stage"], "armed");
    assert_eq!(s["lock"]["requested"], false);
    assert_eq!(s["camera"]["mode"], "face");
    assert_ne!(s["camera"]["display_status"], "suspended");
}

#[test]
fn screensaver_request_waits_for_a_pending_dim_write() {
    let mut core = camera_core(true);
    update(
        &mut core,
        json!({"absence_action": "screensaver", "lock_delay_s": 1}),
    );
    arm(&mut core);
    // The dim write is still pending: the delay has elapsed, but the request waits.
    let s = presence_sample(&mut core, "absent", 3_000);
    assert_eq!(s["lock"]["stage"], "armed");
    assert_eq!(s["lock"]["requested"], false);
    // The shell answers the write, and the next absent sample requests the screensaver.
    answer_dim_write(&mut core, true);
    let s = presence_sample(&mut core, "absent", 4_000);
    assert_eq!(s["lock"]["stage"], "requested");
    assert_eq!(s["lock"]["token"], 1);
}

// A failed dim write is queued again at once, and the request waits until that retry is answered.
// The grace bound itself (DIM_SETTLE_GRACE_MS) is covered by the lock.rs unit tests, because this
// suite runs on real timestamps and must not sleep.
#[test]
fn screensaver_request_waits_for_the_retry_after_a_failed_dim_write() {
    let mut core = camera_core(true);
    update(
        &mut core,
        json!({"absence_action": "screensaver", "lock_delay_s": 1}),
    );
    arm(&mut core);
    // The write fails, but the level still differs, so the core queues the dim again.
    let s = answer_dim_write(&mut core, false);
    assert_eq!(s["pending_actions"][0]["kind"], "set_brightness");
    let s = presence_sample(&mut core, "absent", 3_000);
    assert_eq!(s["lock"]["stage"], "armed");
    // The retry is answered, and the next absent sample requests the screensaver.
    answer_dim_write(&mut core, true);
    let s = presence_sample(&mut core, "absent", 4_000);
    assert_eq!(s["lock"]["stage"], "requested");
    assert_eq!(s["lock"]["token"], 1);
}

#[test]
fn disabling_the_option_while_the_saver_holds_releases_the_hold() {
    let mut core = screensaver_locked_core();
    let s = update(&mut core, json!({"lock_on_absence": false}));
    assert_eq!(s["lock"]["enabled"], false);
    assert_eq!(s["lock"]["stage"], "idle");
    assert_eq!(s["camera"]["mode"], "face");
    assert_ne!(s["camera"]["display_status"], "suspended");
}

#[test]
fn screensaver_run_writes_its_diagnostic_lines() {
    let mut core = camera_core(true);
    update(
        &mut core,
        json!({"absence_action": "screensaver", "lock_delay_s": 1}),
    );
    core.drain_diagnostics();
    arm(&mut core);
    answer_dim_write(&mut core, true);
    presence_sample(&mut core, "absent", 3_000);
    screensaver_state(&mut core, "active");
    lock_result(&mut core, 1, true);
    screensaver_state(&mut core, "inactive");
    let lines = core.drain_diagnostics();
    for expected in [
        "lock_armed action=screensaver",
        "lock_requested action=screensaver",
        "lock_ok action=screensaver",
        "lock_released action=screensaver",
    ] {
        assert!(lines.iter().any(|l| l == expected), "lines were {lines:?}");
    }
}

#[test]
fn lock_run_writes_its_diagnostic_lines() {
    let mut core = camera_core(true);
    core.drain_diagnostics();
    arm(&mut core);
    answer_dim_write(&mut core, true);
    presence_sample(&mut core, "absent", 7_000);
    lock_result(&mut core, 1, true);
    session(&mut core, false);
    session(&mut core, true);
    let lines = core.drain_diagnostics();
    for expected in [
        "lock_armed action=lock",
        "lock_requested action=lock",
        "lock_ok action=lock",
        "lock_released action=lock",
    ] {
        assert!(lines.iter().any(|l| l == expected), "lines were {lines:?}");
    }
}

#[test]
fn lock_action_ignores_a_pending_dim_write_and_the_screensaver() {
    // The dim write is still pending, and a request with the lock action does not wait for it.
    let mut core = requested_core();
    let s = core.snapshot_value().unwrap();
    assert_eq!(s["monitors"][0]["brightness"]["status"], "pending");
    assert_eq!(s["lock"]["action"], "lock");
    // A screensaver that starts does not change the lock stage.
    let s = screensaver_state(&mut core, "active");
    assert_eq!(s["lock"]["stage"], "requested");
    assert_eq!(s["lock"]["token"], 1);
    let s = lock_result(&mut core, 1, true);
    assert_eq!(s["lock"]["stage"], "locked");
    // The lock holds the camera only while the session is inactive, so the screensaver does not.
    assert_eq!(s["camera"]["mode"], "face");
}

#[test]
fn screensaver_hold_waits_for_the_session_after_the_saver_ends() {
    let mut core = screensaver_locked_core();
    let s = session(&mut core, false);
    assert_eq!(s["lock"]["stage"], "locked");
    // The saver stops while the session is inactive: the hold stays and the camera stays off.
    let s = screensaver_state(&mut core, "inactive");
    assert_eq!(s["lock"]["stage"], "locked");
    assert_eq!(s["camera"]["display_status"], "suspended");
    assert!(dimmed(&s));
    // The session is active again: the hold ends and the camera resumes. The dim stays.
    let s = session(&mut core, true);
    assert_eq!(s["lock"]["stage"], "idle");
    assert_eq!(s["camera"]["mode"], "face");
    assert_ne!(s["camera"]["display_status"], "suspended");
    assert!(dimmed(&s));
}

#[test]
fn screensaver_failed_start_keeps_the_dim_and_does_not_retry() {
    let mut core = screensaver_requested_core();
    core.drain_diagnostics();
    let s = send(
        &mut core,
        json!({"type": "lock_result", "token": 1, "ok": false, "error": "unavailable"}),
    );
    assert_eq!(s["lock"]["stage"], "failed");
    assert_eq!(s["lock"]["action"], "screensaver");
    assert_eq!(s["lock"]["requested"], false);
    assert_eq!(s["camera"]["mode"], "face");
    assert_ne!(s["camera"]["display_status"], "suspended");
    assert!(dimmed(&s));
    assert!(presence_reason(&s));
    // Later absent samples keep the failure: no second request, so no token 2.
    let s = presence_sample(&mut core, "absent", 4_000);
    assert_eq!(s["lock"]["stage"], "failed");
    let s = presence_sample(&mut core, "absent", 9_000);
    assert_eq!(s["lock"]["stage"], "failed");
    assert_eq!(s["lock"]["requested"], false);
    assert_eq!(s["lock"]["token"], 1);
    let lines = core.drain_diagnostics();
    assert!(
        lines
            .iter()
            .any(|l| l == "lock_failed action=screensaver error=unavailable"),
        "lines were {lines:?}"
    );
}

#[test]
fn keep_awake_session_going_inactive_keeps_the_dim_under_a_screensaver_hold() {
    let mut core = screensaver_locked_core();
    update(&mut core, json!({"keep_awake_with_presence": true}));
    let before = core.snapshot_value().unwrap()["pending_actions"].clone();
    let s = session(&mut core, false);
    // The keep-awake session ends while the saver holds: the stage stays locked and the dim stays.
    assert_eq!(s["lock"]["stage"], "locked");
    assert_eq!(s["camera"]["display_status"], "suspended");
    assert!(dimmed(&s));
    assert!(presence_reason(&s));
    // No brightness restore is queued for the held display.
    assert_eq!(s["pending_actions"], before);
}

#[test]
fn screensaver_request_is_held_until_delay_plus_ten_seconds() {
    let mut core = camera_core(true);
    update(
        &mut core,
        json!({"absence_action": "screensaver", "lock_delay_s": 1}),
    );
    // Arms at 2_000. The dim write is never answered, so only the grace ends the wait.
    // The exact boundary (delay + DIM_SETTLE_GRACE_MS, 13_000 here) is pinned by the pure unit
    // test in lock.rs. This test only checks that the wait is bounded, with 500 ms margins on each
    // side, because the suite runs on real timestamps and real time elapsed shifts the offsets.
    arm(&mut core);
    let s = presence_sample(&mut core, "absent", 12_500);
    assert_eq!(s["lock"]["stage"], "armed");
    assert_eq!(s["lock"]["requested"], false);
    let s = presence_sample(&mut core, "absent", 13_500);
    assert_eq!(s["lock"]["stage"], "requested");
    assert_eq!(s["lock"]["token"], 1);
}

// Answers the queued brightness write of one display, found by its monitor id.
fn answer_dim_write_of(core: &mut Core, monitor_id: &str) -> Value {
    let pending = core.snapshot_value().unwrap()["pending_actions"].clone();
    let write = pending
        .as_array()
        .unwrap()
        .iter()
        .find(|a| a["monitor_id"] == monitor_id && a["kind"] == "set_brightness")
        .unwrap()
        .clone();
    send(
        core,
        json!({
            "type": "hardware_result",
            "action_id": write["id"],
            "generation": write["generation"],
            "ok": true
        }),
    )
}

#[test]
fn screensaver_request_waits_for_a_monitor_dimmed_on_the_same_sample() {
    let mut core = camera_core(true);
    update(
        &mut core,
        json!({"absence_action": "screensaver", "lock_delay_s": 1}),
    );
    // The face and four absent samples dim the first display at 2_000, and that arms the stage.
    arm(&mut core);
    let s = core.snapshot_value().unwrap();
    assert_eq!(s["lock"]["stage"], "armed");
    // The second display joins after the arming, so the next absent sample dims it.
    discover(&mut core, monitor_at("m2", 50));
    answer_dim_write_of(&mut core, "m1");
    // The sample at 3_000 is past the delay and dims the second display. Its write is queued before
    // the dim gate is read, so the request waits for that write.
    let s = presence_sample(&mut core, "absent", 3_000);
    assert_eq!(s["monitors"][1]["id"], "m2");
    assert_eq!(s["monitors"][1]["presence_dimmed"], true);
    assert_eq!(s["lock"]["stage"], "armed");
    assert_eq!(s["lock"]["requested"], false);
    answer_dim_write_of(&mut core, "m2");
    let s = presence_sample(&mut core, "absent", 4_000);
    assert_eq!(s["lock"]["stage"], "requested");
    assert_eq!(s["lock"]["token"], 1);
}

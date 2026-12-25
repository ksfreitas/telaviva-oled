// Contract tests for the absence confirmation. A face is confirmed absent only after four
// consecutive no-face checks, the state held during the confirmation, and the events that forget
// an earlier face. Every expectation is read from the JSON snapshot or the diagnostics.

use serde_json::{json, Value};
use std::time::{SystemTime, UNIX_EPOCH};
use telaviva_core::{Core, CoreOptions};

fn send(core: &mut Core, event: Value) -> Value {
    core.submit_json(&serde_json::to_vec(&event).unwrap())
        .unwrap();
    core.snapshot_value().unwrap()
}

fn update(core: &mut Core, settings: Value) -> Value {
    send(
        core,
        json!({"type": "update_settings", "settings": settings}),
    )
}

// A stable monitor with supported brightness, the shape the shell reports for a DDC display.
fn discover(core: &mut Core, id: &str) -> Value {
    let monitor = json!({
        "id": id,
        "name": id,
        "identity_status": "stable",
        "connection_path": "usb",
        "brightness": {"supported": true, "value": 50, "raw": 50, "min": 0, "max": 100},
        "volume": {"supported": false, "value": null, "raw": null, "min": 0, "max": 100}
    });
    send(
        core,
        json!({"type": "monitor_discovered", "monitor": monitor}),
    )
}

// Pins "Keep camera on" off, so single-frame sampling does not depend on the default.
fn enable_protection(core: &mut Core) {
    send(core, json!({"type": "power", "on_battery": false}));
    update(
        core,
        json!({"presence_protection_enabled": true, "always_on_camera": false}),
    );
}

fn protected_core() -> Core {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    discover(&mut core, "m1");
    enable_protection(&mut core);
    core
}

// The capture time is a minute in the past, which keeps every offset inside the 60 s window.
fn capture_time(offset_ms: u64) -> u64 {
    let now_ms = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap()
        .as_millis() as u64;
    now_ms - 60_000 + offset_ms
}

// Each sample needs a later capture time than the previous one, so every call steps the clock.
fn tick(clock: &mut u64) -> u64 {
    *clock += 1_000;
    *clock
}

// A presence sample tagged with the current camera generation, as the shell tags it.
fn sample(core: &mut Core, status: &str, offset_ms: u64) -> Value {
    scored_sample(core, status, None, offset_ms)
}

// The same sample, with the detector score a face or no-face result carries.
fn scored_sample(core: &mut Core, status: &str, confidence: Option<f64>, offset_ms: u64) -> Value {
    let generation = core.snapshot_value().unwrap()["camera"]["generation"].clone();
    let mut event = json!({
        "type": "presence_observation",
        "status": status,
        "captured_at_ms": capture_time(offset_ms),
        "camera_generation": generation,
    });
    if let Some(score) = confidence {
        event["confidence"] = json!(score);
    }
    send(core, event)
}

// Shell report of the infrared sensor, tagged with the current camera generation.
fn infrared_report(core: &mut Core, status: &str, offset_ms: u64) -> Value {
    let generation = core.snapshot_value().unwrap()["camera"]["generation"].clone();
    send(
        core,
        json!({
            "type": "infrared_status",
            "status": status,
            "captured_at_ms": capture_time(offset_ms),
            "camera_generation": generation,
        }),
    )
}

// Shell report of a protectable built-in display, the shape the shells send.
fn builtin_report(core: &mut Core, brightness: f64) -> Value {
    send(
        core,
        json!({
            "type": "builtin_display",
            "available": true,
            "brightness": brightness,
            "calibrating": false,
            "protectable": true,
            "holding": false,
        }),
    )
}

// The shell reports a display going to sleep or waking, tagged with the monitor generation.
fn set_display_state(core: &mut Core, id: &str, state: &str) -> Value {
    let snapshot = core.snapshot_value().unwrap();
    let generation = monitor_entry(&snapshot, id)["generation"].clone();
    send(
        core,
        json!({
            "type": "monitor_display_state",
            "monitor_id": id,
            "generation": generation,
            "state": state,
        }),
    )
}

fn monitor_entry<'a>(snapshot: &'a Value, id: &str) -> &'a Value {
    snapshot["monitors"]
        .as_array()
        .unwrap()
        .iter()
        .find(|m| m["id"] == id)
        .unwrap()
}

fn dimmed(snapshot: &Value, id: &str) -> bool {
    monitor_entry(snapshot, id)["presence_dimmed"] == true
}

#[test]
fn with_no_earlier_face_the_first_no_face_check_dims_at_once() {
    let mut core = protected_core();
    builtin_report(&mut core, 60.0);
    let mut clock = 0;
    let s = sample(&mut core, "absent", tick(&mut clock));
    assert!(dimmed(&s, "m1"));
    assert_eq!(s["builtin_protection"]["reasons"], json!(["presence"]));
}

#[test]
fn the_fourth_consecutive_no_face_check_is_the_first_to_dim() {
    let mut core = protected_core();
    builtin_report(&mut core, 60.0);
    let mut clock = 0;
    sample(&mut core, "present", tick(&mut clock));
    for _ in 0..3 {
        let s = sample(&mut core, "absent", tick(&mut clock));
        assert!(!dimmed(&s, "m1"));
        assert_eq!(s["builtin_protection"]["reasons"], json!([]));
    }
    let s = sample(&mut core, "absent", tick(&mut clock));
    assert!(dimmed(&s, "m1"));
    assert_eq!(s["builtin_protection"]["reasons"], json!(["presence"]));
}

#[test]
fn the_fourth_check_dims_every_protected_awake_monitor_and_the_builtin_at_once() {
    let mut core = protected_core();
    discover(&mut core, "m2");
    set_display_state(&mut core, "m2", "asleep");
    builtin_report(&mut core, 60.0);
    let mut clock = 0;
    sample(&mut core, "present", tick(&mut clock));
    for _ in 0..3 {
        let s = sample(&mut core, "absent", tick(&mut clock));
        assert!(!dimmed(&s, "m1"));
        assert_eq!(s["builtin_protection"]["reasons"], json!([]));
    }
    let s = sample(&mut core, "absent", tick(&mut clock));
    assert!(dimmed(&s, "m1"));
    // A sleeping display is skipped, so it is not dimmed with the awake ones.
    assert!(!dimmed(&s, "m2"));
    assert_eq!(s["builtin_protection"]["reasons"], json!(["presence"]));
}

#[test]
fn confirmation_reports_present_with_the_last_score_and_the_confirming_cadence() {
    let mut core = protected_core();
    let mut clock = 0;
    scored_sample(&mut core, "present", Some(0.9), tick(&mut clock));
    for score in [0.2, 0.15, 0.1] {
        let s = scored_sample(&mut core, "absent", Some(score), tick(&mut clock));
        assert_eq!(s["camera"]["presence"], "present");
        assert_eq!(s["camera"]["next_sample_in_ms"].as_f64(), Some(1000.0));
        assert_eq!(s["camera"]["capture_mode"], "continuous_return");
        assert_eq!(s["camera"]["face_confidence"].as_f64(), Some(score));
        assert!(!dimmed(&s, "m1"));
    }
}

#[test]
fn a_face_at_any_point_ends_the_confirmation_and_the_next_one_needs_four_checks() {
    for misses in 1..=3 {
        let mut core = protected_core();
        let mut clock = 0;
        sample(&mut core, "present", tick(&mut clock));
        for _ in 0..misses {
            sample(&mut core, "absent", tick(&mut clock));
        }
        let s = sample(&mut core, "present", tick(&mut clock));
        assert_eq!(
            s["camera"]["capture_mode"], "single_frame",
            "misses={misses}"
        );
        assert_eq!(s["camera"]["next_sample_in_ms"].as_f64(), Some(10000.0));
        for _ in 0..3 {
            let s = sample(&mut core, "absent", tick(&mut clock));
            assert!(!dimmed(&s, "m1"), "misses={misses}");
        }
        let s = sample(&mut core, "absent", tick(&mut clock));
        assert!(dimmed(&s, "m1"), "misses={misses}");
    }
}

#[test]
fn return_sampling_interval_does_not_change_the_confirmation_cadence() {
    let mut core = protected_core();
    update(&mut core, json!({"return_sampling_interval_s": 3.0}));
    let mut clock = 0;
    sample(&mut core, "present", tick(&mut clock));
    for _ in 0..3 {
        let s = sample(&mut core, "absent", tick(&mut clock));
        assert_eq!(s["camera"]["next_sample_in_ms"].as_f64(), Some(1000.0));
    }
    // The confirmed absence switches to the return interval the user set.
    let s = sample(&mut core, "absent", tick(&mut clock));
    assert!(dimmed(&s, "m1"));
    assert_eq!(s["camera"]["next_sample_in_ms"].as_f64(), Some(3000.0));
}

#[test]
fn keep_awake_stays_requested_through_the_confirmation_with_or_without_protection() {
    for protection in [true, false] {
        let mut core = Core::new(CoreOptions::default()).unwrap();
        discover(&mut core, "m1");
        send(&mut core, json!({"type": "power", "on_battery": false}));
        update(
            &mut core,
            json!({
                "keep_awake_with_presence": true,
                "always_on_camera": false,
                "presence_protection_enabled": protection,
            }),
        );
        send(
            &mut core,
            json!({"type": "keep_awake_session", "active": true}),
        );
        let mut clock = 0;
        let s = sample(&mut core, "present", tick(&mut clock));
        assert_eq!(
            s["keep_awake"]["requested"], true,
            "protection={protection}"
        );
        for _ in 0..3 {
            let s = sample(&mut core, "absent", tick(&mut clock));
            assert_eq!(
                s["keep_awake"]["requested"], true,
                "protection={protection}"
            );
        }
        let s = sample(&mut core, "absent", tick(&mut clock));
        assert_eq!(
            s["keep_awake"]["requested"], false,
            "protection={protection}"
        );
    }
}

#[test]
fn lock_stays_idle_through_the_confirmation_and_arms_at_the_fourth_check() {
    let mut core = protected_core();
    update(&mut core, json!({"lock_on_absence": true}));
    let mut clock = 0;
    sample(&mut core, "present", tick(&mut clock));
    for _ in 0..3 {
        let s = sample(&mut core, "absent", tick(&mut clock));
        assert_eq!(s["lock"]["stage"], "idle");
        assert_eq!(s["lock"]["requested"], false);
    }
    let s = sample(&mut core, "absent", tick(&mut clock));
    assert_eq!(s["lock"]["stage"], "armed");
    assert_eq!(s["lock"]["requested"], false);
}

#[test]
fn diagnostics_announce_the_confirmation_and_its_cancellation() {
    let mut core = protected_core();
    let mut clock = 0;
    sample(&mut core, "present", tick(&mut clock));
    core.drain_diagnostics();
    sample(&mut core, "absent", tick(&mut clock));
    let lines = core.drain_diagnostics();
    assert!(
        lines.iter().any(|l| l == "absence_check_started"),
        "lines were {lines:?}"
    );
    sample(&mut core, "absent", tick(&mut clock));
    core.drain_diagnostics();
    sample(&mut core, "present", tick(&mut clock));
    let lines = core.drain_diagnostics();
    assert!(
        lines
            .iter()
            .any(|l| l == "absence_check_cancelled misses=2"),
        "lines were {lines:?}"
    );
    // Two misses never dim, so no presence_dim line comes with the cancellation.
    assert!(lines.iter().all(|l| !l.starts_with("presence_dim")));
}

#[test]
fn insufficient_light_forgets_the_face() {
    let mut core = protected_core();
    let mut clock = 0;
    sample(&mut core, "present", tick(&mut clock));
    sample(&mut core, "absent", tick(&mut clock));
    let s = sample(&mut core, "insufficient_light", tick(&mut clock));
    assert_eq!(s["camera"]["mode"], "light_only");
    // Light only ends after two usable light samples.
    sample(&mut core, "usable_light", tick(&mut clock));
    let s = sample(&mut core, "usable_light", tick(&mut clock));
    assert_eq!(s["camera"]["mode"], "face");
    let s = sample(&mut core, "absent", tick(&mut clock));
    assert!(dimmed(&s, "m1"));
}

#[test]
fn an_unavailable_result_forgets_the_face() {
    let mut core = protected_core();
    let mut clock = 0;
    sample(&mut core, "present", tick(&mut clock));
    sample(&mut core, "absent", tick(&mut clock));
    let generation = core.snapshot_value().unwrap()["camera"]["generation"].clone();
    send(
        &mut core,
        json!({
            "type": "presence_observation",
            "status": "unavailable",
            "camera_status": "unavailable",
            "captured_at_ms": capture_time(tick(&mut clock)),
            "camera_generation": generation,
        }),
    );
    // An unavailable camera suspends sampling until the shell reports it ready again.
    send(
        &mut core,
        json!({"type": "camera_status", "status": "ready"}),
    );
    let s = sample(&mut core, "absent", tick(&mut clock));
    assert!(dimmed(&s, "m1"));
}

#[test]
fn changing_the_selected_camera_forgets_the_face() {
    let mut core = protected_core();
    let mut clock = 0;
    sample(&mut core, "present", tick(&mut clock));
    sample(&mut core, "absent", tick(&mut clock));
    update(&mut core, json!({"selected_camera_id": "camera-b"}));
    let s = sample(&mut core, "absent", tick(&mut clock));
    assert!(dimmed(&s, "m1"));
}

#[test]
fn the_only_monitor_going_asleep_and_waking_forgets_the_face() {
    let mut core = protected_core();
    let mut clock = 0;
    sample(&mut core, "present", tick(&mut clock));
    sample(&mut core, "absent", tick(&mut clock));
    set_display_state(&mut core, "m1", "asleep");
    set_display_state(&mut core, "m1", "awake");
    let s = sample(&mut core, "absent", tick(&mut clock));
    assert!(dimmed(&s, "m1"));
}

#[test]
fn the_brightness_gate_suspending_the_camera_forgets_the_face() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    enable_protection(&mut core);
    builtin_report(&mut core, 60.0);
    let mut clock = 0;
    sample(&mut core, "present", tick(&mut clock));
    sample(&mut core, "absent", tick(&mut clock));
    // At or below the default threshold of 20 percent, the gate suspends the camera.
    let s = builtin_report(&mut core, 15.0);
    assert_eq!(s["camera"]["mode"], "suspended");
    let s = builtin_report(&mut core, 60.0);
    assert_eq!(s["camera"]["mode"], "face");
    let s = sample(&mut core, "absent", tick(&mut clock));
    assert_eq!(s["builtin_protection"]["reasons"], json!(["presence"]));
}

#[test]
fn the_builtin_display_going_away_and_back_forgets_the_face() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    enable_protection(&mut core);
    builtin_report(&mut core, 60.0);
    let mut clock = 0;
    sample(&mut core, "present", tick(&mut clock));
    // A built-in display that goes away suspends the camera.
    let s = send(
        &mut core,
        json!({
            "type": "builtin_display",
            "available": false,
            "brightness": null,
            "calibrating": false,
            "protectable": true,
            "holding": false,
        }),
    );
    assert_eq!(s["camera"]["mode"], "suspended");
    builtin_report(&mut core, 60.0);
    let s = sample(&mut core, "absent", tick(&mut clock));
    assert_eq!(s["builtin_protection"]["reasons"], json!(["presence"]));
}

#[test]
fn a_settings_save_that_changes_no_camera_setting_keeps_the_face_and_the_count() {
    let mut core = protected_core();
    let mut clock = 0;
    sample(&mut core, "present", tick(&mut clock));
    sample(&mut core, "absent", tick(&mut clock));
    let s = update(&mut core, json!({"locale": "pt-BR"}));
    // A new generation clears the shown presence; the count is what survives.
    assert_eq!(s["camera"]["presence"], Value::Null);
    assert!(!dimmed(&s, "m1"));
    for _ in 0..2 {
        let s = sample(&mut core, "absent", tick(&mut clock));
        assert!(!dimmed(&s, "m1"));
    }
    let s = sample(&mut core, "absent", tick(&mut clock));
    assert!(dimmed(&s, "m1"));
}

#[test]
fn a_power_event_that_does_not_suspend_keeps_the_face_and_the_count() {
    let mut core = protected_core();
    let mut clock = 0;
    sample(&mut core, "present", tick(&mut clock));
    sample(&mut core, "absent", tick(&mut clock));
    sample(&mut core, "absent", tick(&mut clock));
    let s = send(&mut core, json!({"type": "power", "on_battery": false}));
    // A new generation clears the shown presence; the count is what survives.
    assert_eq!(s["camera"]["presence"], Value::Null);
    let s = sample(&mut core, "absent", tick(&mut clock));
    assert!(!dimmed(&s, "m1"));
    let s = sample(&mut core, "absent", tick(&mut clock));
    assert!(dimmed(&s, "m1"));
}

#[test]
fn a_battery_suspension_forgets_the_face() {
    let mut core = protected_core();
    let mut clock = 0;
    sample(&mut core, "present", tick(&mut clock));
    sample(&mut core, "absent", tick(&mut clock));
    // Running on battery stops the camera, which forgets the earlier face.
    let s = send(&mut core, json!({"type": "power", "on_battery": true}));
    assert_eq!(s["camera"]["capture_mode"], "stopped");
    send(&mut core, json!({"type": "power", "on_battery": false}));
    let s = sample(&mut core, "absent", tick(&mut clock));
    assert!(dimmed(&s, "m1"));
}

#[test]
fn a_newly_connected_monitor_keeps_the_face_and_the_count() {
    let mut core = protected_core();
    let mut clock = 0;
    sample(&mut core, "present", tick(&mut clock));
    sample(&mut core, "absent", tick(&mut clock));
    sample(&mut core, "absent", tick(&mut clock));
    let s = discover(&mut core, "m2");
    // A new generation clears the shown presence; the count is what survives.
    assert_eq!(s["camera"]["presence"], Value::Null);
    assert!(!dimmed(&s, "m1"));
    assert!(!dimmed(&s, "m2"));
    let s = sample(&mut core, "absent", tick(&mut clock));
    assert!(!dimmed(&s, "m1"));
    assert!(!dimmed(&s, "m2"));
    let s = sample(&mut core, "absent", tick(&mut clock));
    assert!(dimmed(&s, "m1"));
    assert!(dimmed(&s, "m2"));
}

#[test]
fn an_infrared_failure_during_the_confirmation_keeps_the_count() {
    for status in ["unusable", "permission", "busy", "unsupported", "error"] {
        let mut core = protected_core();
        let mut clock = 0;
        infrared_report(&mut core, "available", tick(&mut clock));
        sample(&mut core, "present", tick(&mut clock));
        sample(&mut core, "absent", tick(&mut clock));
        sample(&mut core, "absent", tick(&mut clock));
        let s = infrared_report(&mut core, status, tick(&mut clock));
        assert_eq!(s["camera"]["presence"], "present", "status={status}");
        assert!(!dimmed(&s, "m1"), "status={status}");
        let s = sample(&mut core, "absent", tick(&mut clock));
        assert!(!dimmed(&s, "m1"), "status={status}");
        let s = sample(&mut core, "absent", tick(&mut clock));
        assert!(dimmed(&s, "m1"), "status={status}");
    }
}

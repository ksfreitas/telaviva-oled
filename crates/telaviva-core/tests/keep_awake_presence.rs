use serde_json::{json, Value};
use std::time::{Duration, SystemTime, UNIX_EPOCH};
use telaviva_core::{Core, CoreOptions, Settings};

fn send(core: &mut Core, event: Value) -> Value {
    core.submit_json(&serde_json::to_vec(&event).unwrap())
        .unwrap();
    core.snapshot_value().unwrap()
}

fn captured_at() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap()
        .as_millis() as u64
}

fn enable(core: &mut Core) -> Value {
    send(
        core,
        json!({"type":"update_settings","settings":{"keep_awake_with_presence":true,"always_on_camera":false}}),
    );
    send(core, json!({"type":"keep_awake_session","active":true}))
}

fn observe(core: &mut Core, status: &str) -> Value {
    std::thread::sleep(Duration::from_millis(2));
    let generation = core.snapshot_value().unwrap()["camera"]["generation"]
        .as_u64()
        .unwrap();
    send(
        core,
        json!({"type":"presence_observation","status":status,"captured_at_ms":captured_at(),"camera_generation":generation}),
    )
}

fn add_monitor(core: &mut Core, raw: f64) -> Value {
    send(
        core,
        json!({"type":"monitor_discovered","monitor":{
            "id":"screen","name":"Screen","identity_status":"stable","connection_path":"usb",
            "brightness":{"supported":true,"value":raw,"raw":raw,"min":0,"max":100},
            "volume":{"supported":false,"value":null,"raw":null,"min":0,"max":100}
        }}),
    )
}

#[test]
fn setting_defaults_off_and_migrates_from_older_json() {
    assert!(!Settings::default().keep_awake_with_presence);
    let old =
        Settings::from_json(br#"{"schema_version":1,"presence_protection_enabled":true}"#).unwrap();
    assert!(old.presence_protection_enabled);
    assert!(!old.keep_awake_with_presence);
}

#[test]
fn keep_awake_uses_single_frame_checks_without_displays_or_on_battery() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    enable(&mut core);
    let snapshot = send(&mut core, json!({"type":"power","on_battery":true}));
    assert_eq!(snapshot["camera"]["mode"], "face");
    // Keep awake alone does not change the capture mode; always_on_camera (off here) does.
    assert_eq!(snapshot["camera"]["capture_mode"], "single_frame");
    assert!(snapshot["settings"]["suspend_presence_on_battery"]
        .as_bool()
        .unwrap());
    assert!(!snapshot["settings"]["always_on_camera"].as_bool().unwrap());
}

#[test]
fn brightness_threshold_does_not_suspend_keep_awake_but_inactive_session_is_not_mislabeled_low_brightness(
) {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    add_monitor(&mut core, 40.0);
    send(&mut core, json!({"type":"power","on_battery":false}));
    send(
        &mut core,
        json!({"type":"update_settings","settings":{
            "presence_min_brightness_by_display":{"screen":40.0},
            "keep_awake_with_presence":true,
            "presence_protection_enabled":true
        }}),
    );

    let inactive = core.snapshot_value().unwrap();
    assert_eq!(inactive["camera"]["mode"], "suspended");
    assert_eq!(inactive["camera"]["display_status"], "suspended");

    let active = send(
        &mut core,
        json!({"type":"keep_awake_session","active":true}),
    );
    assert_eq!(active["camera"]["mode"], "face");
    assert_eq!(active["camera"]["display_status"], "checking");
    assert_eq!(active["camera"]["capture_mode"], "single_frame");
}

#[test]
fn monitoring_bypasses_power_threshold_and_protection_gates_without_changing_dimming_policy() {
    for (raw, on_battery, protection_disabled) in [
        (70.0, Some(true), false),
        (70.0, None, false),
        (10.0, Some(false), false),
        (70.0, Some(false), true),
    ] {
        let mut core = Core::new(CoreOptions::default()).unwrap();
        add_monitor(&mut core, raw);
        send(
            &mut core,
            json!({"type":"update_settings","settings":{
                "keep_awake_with_presence":true,
                "presence_protection_enabled":true,
                "suspend_presence_on_battery":true,
                "protection_disabled": if protection_disabled { json!(["screen"]) } else { json!([]) }
            }}),
        );
        if let Some(value) = on_battery {
            send(&mut core, json!({"type":"power","on_battery":value}));
        }
        let mut snapshot = send(
            &mut core,
            json!({"type":"keep_awake_session","active":true}),
        );
        assert_eq!(snapshot["camera"]["mode"], "face");
        assert_eq!(
            observe(&mut core, "present")["keep_awake"]["requested"],
            true
        );
        // Results 1-3 after the face keep the awake request and dim nothing.
        for _ in 0..3 {
            snapshot = observe(&mut core, "absent");
            assert_eq!(snapshot["keep_awake"]["requested"], true);
            assert_eq!(snapshot["monitors"][0]["presence_dimmed"], false);
        }
        // The fourth releases keep awake. Each case's gate still blocks the dim, so it stays off.
        snapshot = observe(&mut core, "absent");
        assert_eq!(snapshot["keep_awake"]["requested"], false);
        assert_eq!(snapshot["monitors"][0]["presence_dimmed"], false);
    }
}

#[test]
fn absence_after_a_face_releases_keep_awake_and_dims_at_the_fourth_check() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    add_monitor(&mut core, 70.0);
    send(
        &mut core,
        json!({"type":"update_settings","settings":{
            "keep_awake_with_presence":true,
            "presence_protection_enabled":true,
            "suspend_presence_on_battery":false
        }}),
    );
    send(&mut core, json!({"type":"power","on_battery":false}));
    send(
        &mut core,
        json!({"type":"keep_awake_session","active":true}),
    );
    assert_eq!(
        observe(&mut core, "present")["keep_awake"]["requested"],
        true
    );
    // Results 1-3 after the face are confirmations: the face still counts, so keep awake holds,
    // the capture stays continuous, and nothing dims.
    for _ in 0..3 {
        let confirming = observe(&mut core, "absent");
        assert_eq!(confirming["keep_awake"]["requested"], true);
        assert_eq!(confirming["camera"]["presence"], "present");
        assert_eq!(confirming["camera"]["capture_mode"], "continuous_return");
        assert_eq!(
            confirming["camera"]["next_sample_in_ms"].as_f64(),
            Some(1000.0)
        );
        assert_eq!(confirming["monitors"][0]["presence_dimmed"], false);
    }
    // The fourth absent releases keep awake and dims the protected display.
    let dimmed = observe(&mut core, "absent");
    assert_eq!(dimmed["keep_awake"]["requested"], false);
    assert_eq!(dimmed["keep_awake"]["valid_for_ms"], 0);
    assert_eq!(dimmed["monitors"][0]["presence_dimmed"], true);
    assert_eq!(dimmed["camera"]["capture_mode"], "continuous_return");
}

#[test]
fn session_events_leave_camera_state_unchanged_while_keep_awake_is_disabled() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    add_monitor(&mut core, 70.0);
    send(&mut core, json!({"type":"power","on_battery":false}));
    send(
        &mut core,
        json!({"type":"update_settings","settings":{"presence_protection_enabled":true}}),
    );
    let active = send(
        &mut core,
        json!({"type":"keep_awake_session","active":true}),
    );
    assert_eq!(active["camera"]["mode"], "face");
    let present = observe(&mut core, "present");
    let generation = present["camera"]["generation"].clone();
    assert_eq!(present["camera"]["presence"], "present");

    let inactive = send(
        &mut core,
        json!({"type":"keep_awake_session","active":false}),
    );
    assert_eq!(inactive["camera"]["generation"], generation);
    assert_eq!(inactive["camera"]["mode"], "face");
    assert_eq!(inactive["camera"]["presence"], "present");
}

#[test]
fn fresh_presence_requests_inhibition_without_snapshot_reads_renewing_the_lease() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    enable(&mut core);
    let snapshot = observe(&mut core, "present");
    assert_eq!(snapshot["keep_awake"]["enabled"], true);
    assert_eq!(snapshot["keep_awake"]["requested"], true);
    assert!(snapshot["keep_awake"]["observation_id"].as_u64().unwrap() > 0);
    assert_eq!(
        snapshot["keep_awake"]["generation"],
        snapshot["camera"]["generation"]
    );
    let remaining = snapshot["keep_awake"]["valid_for_ms"].as_u64().unwrap();
    assert!((1..=25_000).contains(&remaining));

    let later = core.snapshot_value().unwrap();
    assert_eq!(later["keep_awake"]["requested"], true);
    assert!(later["keep_awake"]["valid_for_ms"].as_u64().unwrap() <= remaining);
}

#[test]
fn unassessable_observations_release_keep_awake_immediately() {
    // An absence is not listed: after a face it releases only at the fourth check, see
    // absence_after_a_face_releases_keep_awake_and_dims_at_the_fourth_check.
    for status in ["insufficient_light", "unavailable"] {
        let mut core = Core::new(CoreOptions::default()).unwrap();
        enable(&mut core);
        assert_eq!(
            observe(&mut core, "present")["keep_awake"]["requested"],
            true
        );
        let snapshot = observe(&mut core, status);
        assert_eq!(
            snapshot["keep_awake"]["requested"], false,
            "status={status}"
        );
        assert_eq!(snapshot["keep_awake"]["valid_for_ms"], 0);
    }
}

// Capture mode in face mode at a normal check, a confirmation and the dimmed wait. Only
// always_on_camera picks the mode of a normal check; the confirmation and the dimmed wait are
// continuous whatever keep awake does.
#[test]
fn capture_mode_follows_the_absence_state_and_always_on_camera_only() {
    for always_on in [false, true] {
        for keep_awake_with_presence in [false, true] {
            let case = format!("always_on={always_on} keep_awake={keep_awake_with_presence}");
            let mut core = Core::new(CoreOptions::default()).unwrap();
            add_monitor(&mut core, 70.0);
            send(&mut core, json!({"type":"power","on_battery":false}));
            send(
                &mut core,
                json!({"type":"update_settings","settings":{
                    "presence_protection_enabled":true,
                    "keep_awake_with_presence":keep_awake_with_presence,
                    "always_on_camera":always_on
                }}),
            );
            let active = send(
                &mut core,
                json!({"type":"keep_awake_session","active":true}),
            );
            assert_eq!(active["camera"]["mode"], "face", "{case}");

            // A normal check after a face.
            let normal = observe(&mut core, "present");
            let expected = if always_on {
                "continuous_monitoring"
            } else {
                "single_frame"
            };
            assert_eq!(normal["camera"]["capture_mode"], expected, "{case}");
            assert_eq!(
                normal["keep_awake"]["requested"], keep_awake_with_presence,
                "{case}"
            );

            // A confirmation, after one absent.
            let confirming = observe(&mut core, "absent");
            assert_eq!(confirming["camera"]["presence"], "present", "{case}");
            assert_eq!(
                confirming["camera"]["capture_mode"], "continuous_return",
                "{case}"
            );
            assert_eq!(
                confirming["keep_awake"]["requested"], keep_awake_with_presence,
                "{case}"
            );

            // A dimmed wait, after the fourth absent.
            observe(&mut core, "absent");
            observe(&mut core, "absent");
            let dimmed = observe(&mut core, "absent");
            assert_eq!(dimmed["monitors"][0]["presence_dimmed"], true, "{case}");
            assert_eq!(
                dimmed["camera"]["capture_mode"], "continuous_return",
                "{case}"
            );
            assert_eq!(dimmed["keep_awake"]["requested"], false, "{case}");
        }
    }
}

#[test]
fn session_changes_and_settings_generation_changes_require_fresh_presence() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    enable(&mut core);
    let present = observe(&mut core, "present");
    assert_eq!(present["keep_awake"]["requested"], true);

    let inactive = send(
        &mut core,
        json!({"type":"keep_awake_session","active":false}),
    );
    assert_eq!(inactive["keep_awake"]["requested"], false);
    assert_eq!(inactive["keep_awake"]["observation_id"], 0);
    assert_eq!(inactive["camera"]["mode"], "suspended");

    let active = send(
        &mut core,
        json!({"type":"keep_awake_session","active":true}),
    );
    assert_eq!(active["keep_awake"]["requested"], false);
    assert!(
        active["camera"]["generation"].as_u64().unwrap()
            > present["camera"]["generation"].as_u64().unwrap()
    );

    let renewed = observe(&mut core, "present");
    let old_generation = renewed["keep_awake"]["generation"].as_u64().unwrap();
    let changed = send(
        &mut core,
        json!({"type":"update_settings","settings":{"locale":"pt-BR"}}),
    );
    assert_eq!(changed["keep_awake"]["requested"], false);
    assert_eq!(changed["keep_awake"]["observation_id"], 0);
    assert!(changed["camera"]["generation"].as_u64().unwrap() > old_generation);
    let stale = send(
        &mut core,
        json!({"type":"presence_observation","status":"present","captured_at_ms":captured_at(),"camera_generation":old_generation}),
    );
    assert_eq!(stale["keep_awake"]["requested"], false);
    assert_eq!(stale["keep_awake"]["observation_id"], 0);
}

#[test]
fn snapshots_do_not_create_an_observation_and_session_event_is_strict() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let snapshot = enable(&mut core);
    assert_eq!(snapshot["keep_awake"]["requested"], false);
    assert_eq!(snapshot["keep_awake"]["observation_id"], 0);
    let generation = snapshot["camera"]["generation"].as_u64().unwrap();
    let unchanged = send(
        &mut core,
        json!({"type":"keep_awake_session","active":true}),
    );
    assert_eq!(unchanged["camera"]["generation"], generation);
    assert!(core
        .submit_json(br#"{"type":"keep_awake_session","active":true,"extra":1}"#)
        .is_err());
    assert!(core
        .submit_json(br#"{"type":"keep_awake_session","active":"yes"}"#)
        .is_err());
}

// With no earlier face the first no-face check dims, and the wait for the return holds the session (ADR 0057).
#[test]
fn a_dimmed_display_keeps_the_session_open_at_the_return_cadence() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    add_monitor(&mut core, 70.0);
    send(&mut core, json!({"type":"power","on_battery":false}));
    send(
        &mut core,
        json!({"type":"update_settings","settings":{
            "keep_awake_with_presence":true,
            "always_on_camera":false,
            "presence_protection_enabled":true
        }}),
    );
    send(
        &mut core,
        json!({"type":"keep_awake_session","active":true}),
    );
    observe(&mut core, "absent");
    let dimmed = observe(&mut core, "absent");
    assert_eq!(dimmed["monitors"][0]["presence_dimmed"], true);
    assert_eq!(dimmed["camera"]["mode"], "face");
    assert_eq!(dimmed["camera"]["capture_mode"], "continuous_return");
    assert_eq!(dimmed["camera"]["next_sample_in_ms"], 500.0);
}

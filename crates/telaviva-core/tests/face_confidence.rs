use serde_json::{json, Value};
use std::path::{Path, PathBuf};
use std::time::{Duration, SystemTime, UNIX_EPOCH};
use telaviva_core::{Core, CoreOptions, Settings};

const BASE_FILE: &[u8] = br#"{"schema_version":1,"presence_protection_enabled":true}"#;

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

fn temp_root(tag: &str) -> PathBuf {
    let root = std::env::temp_dir().join(format!(
        "telaviva-face-confidence-{tag}-{}",
        std::process::id()
    ));
    let _ = std::fs::remove_dir_all(&root);
    std::fs::create_dir_all(&root).unwrap();
    root
}

fn options_for(path: &Path) -> CoreOptions {
    CoreOptions {
        config_path: Some(path.to_path_buf()),
        ..CoreOptions::default()
    }
}

// The sleep keeps each captured_at_ms newer than the previous observation.
fn submit_observation(core: &mut Core, fields: Value) -> Result<(), String> {
    std::thread::sleep(Duration::from_millis(2));
    let generation = core.snapshot_value().unwrap()["camera"]["generation"]
        .as_u64()
        .unwrap();
    let mut event = json!({
        "type":"presence_observation",
        "captured_at_ms":captured_at(),
        "camera_generation":generation
    });
    let object = event.as_object_mut().unwrap();
    for (key, value) in fields.as_object().unwrap() {
        object.insert(key.clone(), value.clone());
    }
    core.submit_json(&serde_json::to_vec(&event).unwrap())
}

fn observe(core: &mut Core, fields: Value) -> Value {
    submit_observation(core, fields).unwrap();
    core.snapshot_value().unwrap()
}

// Camera mode "face" needs presence protection, a monitor and a battery state
// that does not suspend it.
fn protection_core(options: CoreOptions) -> Core {
    let mut core = Core::new(options).unwrap();
    send(
        &mut core,
        json!({"type":"update_settings","settings":{"presence_protection_enabled":true}}),
    );
    add_monitor(&mut core, 70.0);
    let snapshot = send(&mut core, json!({"type":"power","on_battery":false}));
    assert_eq!(snapshot["camera"]["mode"], "face");
    core
}

// The tolerance absorbs any float32 storage of the confidence value.
fn assert_face_confidence(snapshot: &Value, expected: f64) {
    let actual = snapshot["camera"]["face_confidence"]
        .as_f64()
        .unwrap_or(f64::NAN);
    assert!(
        (actual - expected).abs() < 1e-6,
        "expected {expected}, got {}",
        snapshot["camera"]["face_confidence"]
    );
}

fn assert_no_face_confidence(snapshot: &Value) {
    assert!(
        snapshot["camera"]["face_confidence"].is_null(),
        "expected null, got {}",
        snapshot["camera"]["face_confidence"]
    );
}

#[test]
fn face_confidence_percent_defaults_to_50_in_settings_and_snapshot() {
    assert_eq!(Settings::default().face_confidence_percent, 50.0);
    let core = Core::new(CoreOptions::default()).unwrap();
    let snapshot = core.snapshot_value().unwrap();
    assert_eq!(
        snapshot["settings"]["face_confidence_percent"].as_f64(),
        Some(50.0)
    );
}

#[test]
fn face_confidence_percent_accepts_bounds_and_persists_across_reopen() {
    let root = temp_root("persist");
    let path = root.join("settings.json");
    std::fs::write(&path, BASE_FILE).unwrap();
    let mut core = Core::new(options_for(&path)).unwrap();
    for value in [30.0, 50.0, 90.0] {
        let snapshot = send(
            &mut core,
            json!({"type":"update_settings","settings":{"face_confidence_percent":value}}),
        );
        assert_eq!(
            snapshot["settings"]["face_confidence_percent"].as_f64(),
            Some(value)
        );
        let reopened = Core::new(options_for(&path)).unwrap();
        assert_eq!(reopened.settings().unwrap().face_confidence_percent, value);
    }
    let _ = std::fs::remove_dir_all(root);
}

#[test]
fn face_confidence_percent_rejects_bad_values_without_changing_settings_or_file() {
    let root = temp_root("reject");
    let path = root.join("settings.json");
    std::fs::write(&path, BASE_FILE).unwrap();
    let mut core = Core::new(options_for(&path)).unwrap();
    let before = std::fs::read(&path).unwrap();
    for rejected in [json!(29), json!(91), json!("50"), Value::Null] {
        let event = json!({
            "type":"update_settings",
            "settings":{"face_confidence_percent":rejected}
        });
        assert!(
            core.submit_json(&serde_json::to_vec(&event).unwrap())
                .is_err(),
            "rejected={rejected}"
        );
        assert_eq!(
            core.snapshot_value().unwrap()["settings"]["face_confidence_percent"].as_f64(),
            Some(50.0)
        );
        assert_eq!(std::fs::read(&path).unwrap(), before);
    }
    let _ = std::fs::remove_dir_all(root);
}

#[test]
fn face_confidence_percent_is_missing_from_0_1_8_files_and_loads_the_default() {
    let old = br#"{"schema_version":1,"presence_protection_enabled":true,"lock_delay_s":9}"#;
    let parsed = Settings::from_json(old).unwrap();
    assert_eq!(parsed.face_confidence_percent, 50.0);
    assert!(parsed.presence_protection_enabled);
    assert_eq!(parsed.lock_delay_s, 9.0);

    let root = temp_root("old-file");
    let path = root.join("settings.json");
    std::fs::write(&path, old).unwrap();
    let core = Core::new(options_for(&path)).unwrap();
    let loaded = core.settings().unwrap();
    assert_eq!(loaded.face_confidence_percent, 50.0);
    assert!(loaded.presence_protection_enabled);
    assert_eq!(loaded.lock_delay_s, 9.0);
    drop(core);
    let _ = std::fs::remove_dir_all(root);
}

#[test]
fn face_confidence_percent_out_of_range_in_a_file_is_clamped_on_load() {
    for (tag, stored, expected) in [("low", json!(10), 30.0), ("high", json!(99), 90.0)] {
        let root = temp_root(tag);
        let path = root.join("settings.json");
        let file = json!({
            "schema_version": 1,
            "presence_protection_enabled": true,
            "lock_delay_s": 9,
            "face_confidence_percent": stored
        });
        std::fs::write(&path, serde_json::to_vec(&file).unwrap()).unwrap();
        let core = Core::new(options_for(&path)).unwrap();
        let loaded = core.settings().unwrap();
        assert_eq!(loaded.face_confidence_percent, expected, "stored={tag}");
        assert!(loaded.presence_protection_enabled);
        assert_eq!(loaded.lock_delay_s, 9.0);
        drop(core);
        let _ = std::fs::remove_dir_all(root);
    }
}

#[test]
fn face_confidence_change_keeps_generation_and_reading() {
    let mut core = protection_core(CoreOptions::default());
    let present = observe(&mut core, json!({"status":"present","confidence":0.8}));
    assert_face_confidence(&present, 0.8);
    let generation = present["camera"]["generation"].as_u64().unwrap();
    // The minimum is only read by the shells, so saving it must not start a new generation.
    let saved = send(
        &mut core,
        json!({"type":"update_settings","settings":{"face_confidence_percent":65}}),
    );
    assert_eq!(saved["camera"]["generation"].as_u64(), Some(generation));
    assert_eq!(saved["camera"]["presence"], "present");
    assert_face_confidence(&saved, 0.8);
    assert_eq!(
        saved["settings"]["face_confidence_percent"].as_f64(),
        Some(65.0)
    );
}

#[test]
fn presence_observation_reports_its_confidence_for_present_and_absent() {
    let mut core = protection_core(CoreOptions::default());
    let present = observe(&mut core, json!({"status":"present","confidence":0.91}));
    assert_face_confidence(&present, 0.91);
    // The first absent sample after a face only confirms the absence, so the face still counts.
    let absent = observe(&mut core, json!({"status":"absent","confidence":0.56}));
    assert_face_confidence(&absent, 0.56);
    assert_eq!(absent["camera"]["presence"], "present");
    let without_confidence = observe(&mut core, json!({"status":"absent"}));
    assert_no_face_confidence(&without_confidence);
}

#[test]
fn presence_observation_accepts_zero_and_one_as_confidence() {
    let mut core = protection_core(CoreOptions::default());
    let zero = observe(&mut core, json!({"status":"present","confidence":0.0}));
    assert_face_confidence(&zero, 0.0);
    let one = observe(&mut core, json!({"status":"present","confidence":1.0}));
    assert_face_confidence(&one, 1.0);
}

#[test]
fn presence_observation_rejects_invalid_confidence_and_keeps_the_previous_value() {
    let mut core = protection_core(CoreOptions::default());
    let present = observe(&mut core, json!({"status":"present","confidence":0.91}));
    assert_face_confidence(&present, 0.91);
    let rejected = [
        json!({"status":"insufficient_light","confidence":0.5}),
        json!({"status":"usable_light","confidence":0.5}),
        json!({"status":"unavailable","camera_status":"busy","confidence":0.5}),
        json!({"status":"present","confidence":-0.1}),
        json!({"status":"present","confidence":1.1}),
        json!({"status":"present","confidence":"0.5"}),
        json!({"status":"present","confidence":null}),
    ];
    for fields in rejected {
        assert!(
            submit_observation(&mut core, fields.clone()).is_err(),
            "fields={fields}"
        );
        assert_face_confidence(&core.snapshot_value().unwrap(), 0.91);
    }
}

#[test]
fn stale_observation_does_not_change_face_confidence() {
    let mut core = protection_core(CoreOptions::default());
    let old_generation = core.snapshot_value().unwrap()["camera"]["generation"]
        .as_u64()
        .unwrap();
    // A settings save starts a new camera generation, which makes old_generation stale.
    send(
        &mut core,
        json!({"type":"update_settings","settings":{"locale":"pt-BR"}}),
    );
    let present = observe(&mut core, json!({"status":"present","confidence":0.8}));
    assert_face_confidence(&present, 0.8);
    // A stale sample is accepted without error and ignored, so it must not change the reading.
    submit_observation(
        &mut core,
        json!({"status":"absent","confidence":0.2,"camera_generation":old_generation}),
    )
    .unwrap();
    let after = core.snapshot_value().unwrap();
    assert_face_confidence(&after, 0.8);
    assert_eq!(after["camera"]["presence"], "present");
}

#[test]
fn infrared_observation_reports_its_confidence() {
    let mut core = protection_core(CoreOptions::default());
    let infrared = observe(
        &mut core,
        json!({"sensor":"infrared","status":"present","confidence":0.7}),
    );
    assert_face_confidence(&infrared, 0.7);
    assert_eq!(infrared["camera"]["presence_sensor"], "infrared");
}

#[test]
fn face_confidence_is_null_before_any_observation() {
    let core = protection_core(CoreOptions::default());
    assert_no_face_confidence(&core.snapshot_value().unwrap());
}

#[test]
fn unassessable_observations_clear_face_confidence() {
    for fields in [
        json!({"status":"insufficient_light"}),
        json!({"status":"unavailable","camera_status":"busy"}),
    ] {
        let mut core = protection_core(CoreOptions::default());
        let present = observe(&mut core, json!({"status":"present","confidence":0.8}));
        assert_face_confidence(&present, 0.8);
        assert_no_face_confidence(&observe(&mut core, fields));
    }
}

#[test]
fn face_confidence_is_null_while_presence_is_suspended_on_battery() {
    let mut core = protection_core(CoreOptions::default());
    let present = observe(&mut core, json!({"status":"present","confidence":0.8}));
    assert_face_confidence(&present, 0.8);
    let suspended = send(&mut core, json!({"type":"power","on_battery":true}));
    assert_eq!(suspended["camera"]["mode"], "suspended");
    assert_no_face_confidence(&suspended);
}

#[test]
fn face_confidence_is_neither_persisted_nor_logged() {
    let root = temp_root("private");
    let path = root.join("settings.json");
    std::fs::write(&path, BASE_FILE).unwrap();
    let mut core = protection_core(options_for(&path));
    // A fresh core has no earlier face, so the first absent sample dims the display. This run
    // therefore also reaches the presence_dim diagnostic that the confidence must stay out of.
    // The loop stops at the first dim.
    let mut observed = Value::Null;
    for _ in 0..3 {
        observed = observe(&mut core, json!({"status":"absent","confidence":0.6543}));
        if observed["monitors"][0]["presence_dimmed"] == true {
            break;
        }
    }
    assert_eq!(observed["monitors"][0]["presence_dimmed"], true);
    assert_face_confidence(&observed, 0.6543);
    send(
        &mut core,
        json!({"type":"update_settings","settings":{"locale":"pt-BR"}}),
    );

    let file_text = std::fs::read_to_string(&path).unwrap();
    assert!(!file_text.contains("0.6543"), "config file: {file_text}");
    let diagnostics = core.drain_diagnostics();
    assert!(
        diagnostics
            .iter()
            .any(|line| line.starts_with("presence_dim")),
        "diagnostics: {diagnostics:?}"
    );
    assert!(!diagnostics.join("\n").contains("0.6543"));
    for line in &diagnostics {
        assert!(!line.contains("confidence"), "diagnostic: {line}");
    }
    let _ = std::fs::remove_dir_all(root);
}

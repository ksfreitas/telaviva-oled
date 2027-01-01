//! Contract tests for presence from a boolean Home Assistant sensor, alone or with the camera,
//! through the public `Core` API. The rules follow
//! specs/archived/home-assistant-sensors/contracts.md; the presence rules (State Transitions
//! and the combined verdict table) are those of the archived MQTT contracts, which the
//! replacement keeps.

use serde_json::{json, Value};
use std::time::{SystemTime, UNIX_EPOCH};
use telaviva_core::{Core, CoreOptions};

// The boolean sensor of every test. Its "true" means someone is here.
const DESK: &str = "desk";

fn new_core() -> Core {
    Core::new(CoreOptions::default()).expect("a core without a settings file")
}

fn send(core: &mut Core, command: &Value) -> Value {
    core.submit_json(&serde_json::to_vec(command).unwrap())
        .expect("the command is accepted");
    core.snapshot_value().unwrap()
}

fn update(core: &mut Core, settings: Value) -> Value {
    send(
        core,
        &json!({"type": "update_settings", "settings": settings}),
    )
}

// Presence from the desk sensor with the given source and absence wait. The sensors object is
// replaced as a whole, so every sensor setting is given here.
fn configure(core: &mut Core, source: &str, wait_s: u64) -> Value {
    update(
        core,
        json!({
            "presence_protection_enabled": true,
            "sensors": {
                "items": [{"id": DESK, "name": "Desk", "kind": "boolean",
                           "entity_id": "binary_sensor.desk"}],
                "presence_source": source,
                "presence_sensor_id": DESK,
                "absence_wait_s": wait_s
            }
        }),
    )
}

// A stable monitor the core can dim, at brightness `level` (0..=100).
fn discover(core: &mut Core, id: &str, level: f64) -> Value {
    send(
        core,
        &json!({"type": "monitor_discovered", "monitor": {
            "id": id, "name": id, "identity_status": "stable", "connection_path": "usb",
            "brightness": {"supported": true, "value": level, "raw": level, "min": 0, "max": 100},
            "volume": {"supported": false, "value": null, "raw": null, "min": 0, "max": 100}}}),
    )
}

fn on_ac(core: &mut Core) -> Value {
    send(core, &json!({"type": "power", "on_battery": false}))
}

fn lid_closed(core: &mut Core) -> Value {
    send(
        core,
        &json!({"type": "builtin_display", "available": false, "brightness": null,
                "calibrating": false}),
    )
}

// One reading of the desk sensor, on a connected server.
fn reading(core: &mut Core, at_ms: u64, value: Value) -> Value {
    send(
        core,
        &json!({"type": "sensor_state", "at_ms": at_ms, "connection": "connected", "error": null,
                "values": [value]}),
    )
}

// The desk sensor says someone is here, or that it is absent. Both are live messages.
fn present(core: &mut Core, at_ms: u64) -> Value {
    reading(
        core,
        at_ms,
        json!({"id": DESK, "status": "ok", "value": true, "live": true,
                                "received_at_ms": at_ms}),
    )
}

fn absent(core: &mut Core, at_ms: u64) -> Value {
    reading(
        core,
        at_ms,
        json!({"id": DESK, "status": "ok", "value": false, "live": true,
                                "received_at_ms": at_ms}),
    )
}

// The desk sensor's status without a value: offline, invalid or waiting.
fn without_value(core: &mut Core, at_ms: u64, status: &str) -> Value {
    reading(
        core,
        at_ms,
        json!({"id": DESK, "status": status, "value": null, "live": false,
                                "received_at_ms": null}),
    )
}

// The server connection is lost, so the desk sensor cannot be read.
fn lost(core: &mut Core, at_ms: u64) -> Value {
    send(
        core,
        &json!({"type": "sensor_state", "at_ms": at_ms, "connection": "disconnected",
                "error": "closed", "values": []}),
    )
}

fn tick(core: &mut Core, at_ms: u64) -> Value {
    send(core, &json!({"type": "sensor_tick", "at_ms": at_ms}))
}

fn set_session(core: &mut Core, active: bool) -> Value {
    send(
        core,
        &json!({"type": "keep_awake_session", "active": active}),
    )
}

fn lock_result(core: &mut Core, token: u64, ok: bool) -> Value {
    send(
        core,
        &json!({"type": "lock_result", "token": token, "ok": ok}),
    )
}

fn monitor<'a>(snapshot: &'a Value, id: &str) -> &'a Value {
    snapshot["monitors"]
        .as_array()
        .unwrap()
        .iter()
        .find(|m| m["id"] == id)
        .expect("monitor is connected")
}

fn dimmed(snapshot: &Value, id: &str) -> bool {
    monitor(snapshot, id)["presence_dimmed"] == true
}

fn presence_state(snapshot: &Value) -> &str {
    snapshot["presence"]["state"].as_str().unwrap()
}

fn lock_stage(snapshot: &Value) -> &str {
    snapshot["lock"]["stage"].as_str().unwrap()
}

fn lock_requested(snapshot: &Value) -> bool {
    snapshot["lock"]["requested"] == true
}

fn keep_awake_requested(snapshot: &Value) -> bool {
    snapshot["keep_awake"]["requested"] == true
}

// The shell acknowledges every pending brightness action, as the monitor would, so the queue ends
// empty and the readbacks match the written levels.
fn acknowledge(core: &mut Core) {
    for _ in 0..50 {
        let snapshot = core.snapshot_value().unwrap();
        let pending = snapshot["pending_actions"].as_array().unwrap().clone();
        if pending.is_empty() {
            return;
        }
        for action in pending {
            let value = if action["kind"] == "read_brightness" {
                monitor(&snapshot, action["monitor_id"].as_str().unwrap())["brightness"]["raw"]
                    .clone()
            } else {
                action["value"].clone()
            };
            send(
                core,
                &json!({"type": "hardware_result", "action_id": action["id"],
                        "generation": action["generation"], "ok": true, "value": value}),
            );
        }
    }
    panic!("the shell never acknowledged its actions");
}

// Presence samples carry the current camera generation, as the shell tags them.
fn camera_sample(core: &mut Core, status: &str, offset_ms: u64) -> Value {
    let generation = core.snapshot_value().unwrap()["camera"]["generation"].clone();
    send(
        core,
        &json!({"type": "presence_observation", "status": status,
                "captured_at_ms": capture_time(offset_ms), "camera_generation": generation}),
    )
}

// A minute in the past, so the offsets stay ordered and inside the accepted window.
fn capture_time(offset_ms: u64) -> u64 {
    let now_ms = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap()
        .as_millis() as u64;
    now_ms - 60_000 + offset_ms
}

#[test]
fn the_sensor_source_never_opens_the_camera_even_with_protection_and_keep_awake_on() {
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    on_ac(&mut core);
    update(&mut core, json!({"keep_awake_with_presence": true}));
    configure(&mut core, "sensor", 0);
    set_session(&mut core, true);
    present(&mut core, 1000);
    let snapshot = absent(&mut core, 2000);
    assert_eq!(snapshot["camera"]["mode"], "disabled");
    assert_eq!(snapshot["camera"]["display_status"], "disabled");
    assert_eq!(snapshot["camera"]["presence"], Value::Null);
    assert_eq!(snapshot["presence"]["source"], "sensor");
    assert_eq!(presence_state(&snapshot), "absent");
    assert!(dimmed(&snapshot, "m1"));
}

#[test]
fn battery_brightness_threshold_and_lid_do_not_stop_a_sensor_dim() {
    let mut core = new_core();
    // 5 percent is below the default 20 percent threshold, the lid is closed and the power is battery.
    discover(&mut core, "m1", 5.0);
    lid_closed(&mut core);
    send(&mut core, &json!({"type": "power", "on_battery": true}));
    configure(&mut core, "sensor", 0);
    present(&mut core, 1000);
    let snapshot = absent(&mut core, 2000);
    assert!(dimmed(&snapshot, "m1"));
    assert_eq!(presence_state(&snapshot), "absent");
}

#[test]
fn a_sensor_absence_dims_and_restores_including_a_monitor_connected_or_woken_during_it() {
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    on_ac(&mut core);
    configure(&mut core, "sensor", 0);
    present(&mut core, 1000);
    acknowledge(&mut core);
    assert!(!dimmed(&core.snapshot_value().unwrap(), "m1"));

    let snapshot = absent(&mut core, 2000);
    assert!(dimmed(&snapshot, "m1"));
    acknowledge(&mut core);

    // A monitor connected during the absence is dimmed too.
    let snapshot = discover(&mut core, "m2", 50.0);
    assert!(dimmed(&snapshot, "m2"));
    acknowledge(&mut core);

    // A monitor that sleeps and wakes during the absence is dimmed again when it wakes.
    let generation = monitor(&snapshot, "m1")["generation"].clone();
    send(
        &mut core,
        &json!({"type": "monitor_display_state", "monitor_id": "m1", "generation": generation,
                "state": "asleep"}),
    );
    let snapshot = send(
        &mut core,
        &json!({"type": "monitor_display_state", "monitor_id": "m1", "generation": generation,
                "state": "awake"}),
    );
    assert!(dimmed(&snapshot, "m1"));
    acknowledge(&mut core);

    let snapshot = present(&mut core, 3000);
    assert!(!dimmed(&snapshot, "m1"));
    assert!(!dimmed(&snapshot, "m2"));
    assert_eq!(presence_state(&snapshot), "present");
}

#[test]
fn lock_and_screensaver_timing_follow_the_ticks() {
    for action in ["lock", "screensaver"] {
        let mut core = new_core();
        discover(&mut core, "m1", 50.0);
        on_ac(&mut core);
        update(
            &mut core,
            json!({"lock_on_absence": true, "lock_delay_s": 5.0, "absence_action": action}),
        );
        configure(&mut core, "sensor", 0);
        present(&mut core, 1000);
        absent(&mut core, 2000);
        acknowledge(&mut core);
        assert_eq!(
            lock_stage(&core.snapshot_value().unwrap()),
            "armed",
            "{action}"
        );

        let snapshot = tick(&mut core, 6_999);
        assert_eq!(lock_stage(&snapshot), "armed", "{action}");
        assert!(!lock_requested(&snapshot), "{action}");

        let snapshot = tick(&mut core, 7_000);
        assert_eq!(lock_stage(&snapshot), "requested", "{action}");
        assert!(lock_requested(&snapshot), "{action}");
        assert_eq!(snapshot["lock"]["action"], action);
        assert_eq!(snapshot["lock"]["token"], 1);
    }
}

#[test]
fn a_sensor_stuck_on_absent_does_not_lock_the_user_out_again_after_an_unlock() {
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    on_ac(&mut core);
    update(
        &mut core,
        json!({"lock_on_absence": true, "lock_delay_s": 5.0}),
    );
    configure(&mut core, "sensor", 0);
    set_session(&mut core, true);
    present(&mut core, 1000);
    absent(&mut core, 2000);
    acknowledge(&mut core);
    let snapshot = tick(&mut core, 7_000);
    assert!(lock_requested(&snapshot));
    lock_result(&mut core, 1, true);

    set_session(&mut core, false);
    let snapshot = set_session(&mut core, true);
    assert_eq!(lock_stage(&snapshot), "idle");
    assert_eq!(presence_state(&snapshot), "unknown");
    assert!(!dimmed(&snapshot, "m1"));

    // The sensor still reports the old absence, live, for minutes: it never counts again.
    for at_ms in [8_000, 20_000, 60_000, 600_000] {
        let snapshot = absent(&mut core, at_ms);
        assert_eq!(presence_state(&snapshot), "unknown", "at {at_ms}");
        assert_eq!(lock_stage(&snapshot), "idle", "at {at_ms}");
        assert!(!lock_requested(&snapshot), "at {at_ms}");
        assert!(!dimmed(&snapshot, "m1"), "at {at_ms}");
    }

    // Real presence counts again, and a genuine absence locks once more.
    present(&mut core, 700_000);
    absent(&mut core, 701_000);
    acknowledge(&mut core);
    let snapshot = tick(&mut core, 706_000);
    assert!(lock_requested(&snapshot));
    assert_eq!(snapshot["lock"]["token"], 2);
}

#[test]
fn the_end_of_a_screensaver_is_also_proof_of_presence() {
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    on_ac(&mut core);
    configure(&mut core, "sensor", 0);
    present(&mut core, 1000);
    absent(&mut core, 2000);
    acknowledge(&mut core);
    assert!(dimmed(&core.snapshot_value().unwrap(), "m1"));

    send(
        &mut core,
        &json!({"type": "screensaver", "state": "active"}),
    );
    let snapshot = send(
        &mut core,
        &json!({"type": "screensaver", "state": "inactive"}),
    );
    assert_eq!(presence_state(&snapshot), "unknown");
    assert!(!dimmed(&snapshot, "m1"));
    let snapshot = absent(&mut core, 60_000);
    assert_eq!(presence_state(&snapshot), "unknown");
    assert!(!dimmed(&snapshot, "m1"));
}

#[test]
fn keep_awake_is_held_by_presence_and_released_by_an_absence_or_the_session_ending() {
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    on_ac(&mut core);
    update(&mut core, json!({"keep_awake_with_presence": true}));
    configure(&mut core, "sensor", 0);
    set_session(&mut core, true);
    let snapshot = present(&mut core, 1000);
    assert!(keep_awake_requested(&snapshot));
    assert!(snapshot["sensors"]["next_tick_in_ms"].as_u64().unwrap() <= 10_000);

    // Renewed on the ticks, while the sensor keeps saying present.
    let snapshot = tick(&mut core, 5_000);
    assert!(keep_awake_requested(&snapshot));
    // A change of camera generation (a power report) drops the lease; presence renews it at once.
    let snapshot = on_ac(&mut core);
    assert!(keep_awake_requested(&snapshot));

    let snapshot = absent(&mut core, 20_000);
    assert!(!keep_awake_requested(&snapshot));
    let snapshot = present(&mut core, 21_000);
    assert!(keep_awake_requested(&snapshot));

    let snapshot = set_session(&mut core, false);
    assert!(!keep_awake_requested(&snapshot));
    assert_eq!(snapshot["keep_awake"]["reason"], "session_inactive");
}

#[test]
fn losing_the_value_or_the_connection_never_dims_locks_or_starts_the_screensaver() {
    // (wait in seconds, how the sensor is lost after an absence or a presence)
    let scenarios: [(u64, &str); 5] = [
        (0, "connection"),
        (600, "connection"),
        (0, "offline"),
        (0, "invalid"),
        (0, "waiting"),
    ];
    for (wait_s, how) in scenarios {
        let mut core = new_core();
        discover(&mut core, "m1", 50.0);
        on_ac(&mut core);
        update(
            &mut core,
            json!({"lock_on_absence": true, "lock_delay_s": 5.0, "keep_awake_with_presence": true,
                   "absence_action": "screensaver"}),
        );
        configure(&mut core, "sensor", wait_s);
        set_session(&mut core, true);
        present(&mut core, 1000);
        absent(&mut core, 2000);
        acknowledge(&mut core);
        let snapshot = match how {
            "connection" => lost(&mut core, 3000),
            other => without_value(&mut core, 3000, other),
        };
        assert_eq!(
            presence_state(&snapshot),
            "unknown",
            "{how} after {wait_s} s"
        );
        assert!(!dimmed(&snapshot, "m1"), "{how} after {wait_s} s");
        assert!(!keep_awake_requested(&snapshot), "{how} after {wait_s} s");
        for at_ms in [10_000, 100_000, 700_000] {
            let snapshot = tick(&mut core, at_ms);
            assert!(!dimmed(&snapshot, "m1"), "{how} at {at_ms}");
            assert!(!lock_requested(&snapshot), "{how} at {at_ms}");
            assert_eq!(lock_stage(&snapshot), "idle", "{how} at {at_ms}");
            assert_eq!(snapshot["camera"]["mode"], "disabled");
        }
    }
    // A sensor that never reported stays unknown, however long it waits.
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    configure(&mut core, "sensor", 0);
    let snapshot = tick(&mut core, 700_000);
    assert_eq!(presence_state(&snapshot), "unknown");
    assert!(!dimmed(&snapshot, "m1"));
    assert!(!lock_requested(&snapshot));
}

#[test]
fn every_cell_of_the_combined_table_decides_as_the_contract_says() {
    // Rows: the sensor present, waiting, absent, unknown. Columns: the camera present, checking,
    // absent, unknown (contracts.md, Combined verdict). "keep" keeps the state reported before.
    let table = [
        ["present", "present", "present", "present"],
        ["present", "keep", "keep", "keep"],
        ["present", "keep", "absent", "absent"],
        ["present", "keep", "absent", "unknown"],
    ];
    for (row, sensor) in ["present", "waiting", "absent", "unknown"]
        .into_iter()
        .enumerate()
    {
        for (column, camera) in ["present", "checking", "absent", "unknown"]
            .into_iter()
            .enumerate()
        {
            let mut core = new_core();
            discover(&mut core, "m1", 50.0);
            on_ac(&mut core);
            configure(&mut core, "camera_and_sensor", 600);
            // The camera part first, while the sensor cannot be read, so the camera is not suspended.
            lost(&mut core, 1000);
            match camera {
                "present" => {
                    camera_sample(&mut core, "present", 1_000);
                }
                "absent" => {
                    camera_sample(&mut core, "present", 1_000);
                    for offset in [1_250, 1_500, 1_750, 2_000] {
                        camera_sample(&mut core, "absent", offset);
                    }
                }
                "unknown" => {
                    send(
                        &mut core,
                        &json!({"type": "camera_status", "status": "busy"}),
                    );
                }
                _ => {}
            }
            // The state after the camera part and before the sensor part: a "keep" cell keeps it.
            let before = presence_state(&core.snapshot_value().unwrap()).to_owned();
            // The sensor part last.
            match sensor {
                "present" => {
                    present(&mut core, 2000);
                }
                "waiting" => {
                    absent(&mut core, 2000);
                }
                "absent" => {
                    absent(&mut core, 2000);
                    tick(&mut core, 602_000);
                }
                _ => {}
            }
            let snapshot = core.snapshot_value().unwrap();
            let want = match table[row][column] {
                "keep" => match before.as_str() {
                    "present" | "absent" => before.clone(),
                    _ => "waiting".to_owned(),
                },
                word => word.to_owned(),
            };
            let label = format!("sensor {sensor}, camera {camera}");
            assert_eq!(presence_state(&snapshot), want, "{label}");
            assert_eq!(dimmed(&snapshot, "m1"), want == "absent", "{label}");
        }
    }
}

#[test]
fn a_camera_keeps_its_confirmed_absence_when_the_sensor_only_moves_within_the_wait() {
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    on_ac(&mut core);
    configure(&mut core, "camera_and_sensor", 600);
    lost(&mut core, 1000);
    camera_sample(&mut core, "present", 1_000);
    for offset in [1_250, 1_500, 1_750, 2_000] {
        camera_sample(&mut core, "absent", offset);
    }
    assert!(dimmed(&core.snapshot_value().unwrap(), "m1"));
    // The sensor starts waiting, and the camera is not restarted, so the absence still stands.
    let snapshot = absent(&mut core, 3_000);
    assert_eq!(
        snapshot["camera"]["generation"],
        core.snapshot_value().unwrap()["camera"]["generation"]
    );
    assert_eq!(presence_state(&snapshot), "absent");
    assert!(dimmed(&snapshot, "m1"));
}

#[test]
fn the_camera_is_suspended_while_the_sensor_says_present_and_resumes_after() {
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    on_ac(&mut core);
    configure(&mut core, "camera_and_sensor", 0);
    let snapshot = present(&mut core, 1000);
    assert_eq!(snapshot["camera"]["mode"], "suspended");
    assert_eq!(
        snapshot["camera"]["display_status"],
        "suspended_sensor_present"
    );

    // Absent at once, but the camera is starting: it counts as checking, so nothing dims yet.
    let snapshot = absent(&mut core, 2000);
    assert_eq!(snapshot["camera"]["mode"], "face");
    assert_eq!(snapshot["camera"]["display_status"], "checking");
    assert_eq!(presence_state(&snapshot), "present");
    assert!(!dimmed(&snapshot, "m1"));

    // The camera confirms the absence with its own samples, and the sensor agrees.
    camera_sample(&mut core, "present", 10_000);
    for offset in [10_250, 10_500, 10_750, 11_000] {
        camera_sample(&mut core, "absent", offset);
    }
    let snapshot = core.snapshot_value().unwrap();
    assert_eq!(presence_state(&snapshot), "absent");
    assert!(dimmed(&snapshot, "m1"));
}

#[test]
fn no_oscillation_below_the_brightness_threshold_while_the_sensor_is_absent_or_waiting() {
    let mut core = new_core();
    // 5 percent is below the threshold, so the camera alone would stop here.
    discover(&mut core, "m1", 5.0);
    on_ac(&mut core);
    configure(&mut core, "camera_and_sensor", 600);
    lost(&mut core, 1000);
    let snapshot = core.snapshot_value().unwrap();
    assert_eq!(snapshot["camera"]["mode"], "suspended");
    assert_eq!(
        snapshot["camera"]["display_status"],
        "suspended_low_brightness"
    );

    let snapshot = absent(&mut core, 2000);
    assert_eq!(snapshot["camera"]["mode"], "face");
    let generation = snapshot["camera"]["generation"].clone();
    for at_ms in [3_000, 4_000, 5_000, 100_000] {
        let snapshot = tick(&mut core, at_ms);
        assert_eq!(snapshot["camera"]["mode"], "face", "at {at_ms}");
        assert_eq!(snapshot["camera"]["generation"], generation, "at {at_ms}");
        assert!(!dimmed(&snapshot, "m1"), "at {at_ms}");
    }
}

#[test]
fn camera_failure_battery_and_low_light_leave_the_sensor_deciding() {
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    on_ac(&mut core);
    configure(&mut core, "camera_and_sensor", 0);
    send(
        &mut core,
        &json!({"type": "camera_status", "status": "busy"}),
    );
    let snapshot = absent(&mut core, 1000);
    assert!(dimmed(&snapshot, "m1"));
    assert_eq!(presence_state(&snapshot), "absent");
    acknowledge(&mut core);

    // A camera permission failure does not clear the dim the sensor caused.
    let snapshot = send(
        &mut core,
        &json!({"type": "camera_status", "status": "permission"}),
    );
    assert!(dimmed(&snapshot, "m1"));
    assert_eq!(presence_state(&snapshot), "absent");

    // Battery power suspends the camera, and the dim stays.
    let snapshot = send(&mut core, &json!({"type": "power", "on_battery": true}));
    assert!(dimmed(&snapshot, "m1"));
    assert_eq!(presence_state(&snapshot), "absent");

    // Low light on the camera, on AC power again: the camera says nothing useful, the sensor decides.
    send(&mut core, &json!({"type": "power", "on_battery": false}));
    send(
        &mut core,
        &json!({"type": "camera_status", "status": "unknown"}),
    );
    let generation = core.snapshot_value().unwrap()["camera"]["generation"].clone();
    let snapshot = send(
        &mut core,
        &json!({"type": "presence_observation", "status": "insufficient_light",
                "captured_at_ms": capture_time(30_000), "camera_generation": generation}),
    );
    assert_eq!(snapshot["camera"]["mode"], "light_only");
    assert!(dimmed(&snapshot, "m1"));
    assert_eq!(presence_state(&snapshot), "absent");

    let snapshot = present(&mut core, 2000);
    assert!(!dimmed(&snapshot, "m1"));
    assert_eq!(presence_state(&snapshot), "present");
}

#[test]
fn a_sensor_that_is_lost_leaves_the_camera_deciding() {
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    on_ac(&mut core);
    configure(&mut core, "camera_and_sensor", 0);
    lost(&mut core, 1000);
    let snapshot = camera_sample(&mut core, "present", 1_000);
    assert_eq!(presence_state(&snapshot), "present");
    assert_eq!(snapshot["presence"]["by"], "camera");
    assert_eq!(snapshot["presence"]["problem"], "server_disconnected");

    for offset in [1_250, 1_500, 1_750, 2_000] {
        camera_sample(&mut core, "absent", offset);
    }
    let snapshot = core.snapshot_value().unwrap();
    assert_eq!(presence_state(&snapshot), "absent");
    assert_eq!(snapshot["presence"]["by"], "camera");
    assert!(dimmed(&snapshot, "m1"));
}

#[test]
fn the_presence_block_names_the_source_state_and_problem() {
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    let snapshot = core.snapshot_value().unwrap();
    assert_eq!(
        snapshot["presence"],
        json!({"source": "camera", "state": "off", "by": null, "problem": null})
    );

    update(&mut core, json!({"presence_protection_enabled": true}));
    let snapshot = core.snapshot_value().unwrap();
    assert_eq!(snapshot["presence"]["source"], "camera");
    assert_eq!(snapshot["presence"]["problem"], Value::Null);

    configure(&mut core, "sensor", 0);
    let snapshot = core.snapshot_value().unwrap();
    assert_eq!(snapshot["presence"]["source"], "sensor");
    assert_eq!(snapshot["presence"]["problem"], "server_disconnected");
    assert_eq!(snapshot["presence"]["by"], Value::Null);

    let snapshot = without_value(&mut core, 1000, "waiting");
    assert_eq!(snapshot["presence"]["problem"], "sensor_waiting");
    let snapshot = present(&mut core, 2000);
    assert_eq!(
        snapshot["presence"],
        json!({"source": "sensor", "state": "present", "by": "sensor", "problem": null})
    );

    update(
        &mut core,
        json!({"sensors": {"items": [], "presence_source": "sensor", "absence_wait_s": 0}}),
    );
    let snapshot = core.snapshot_value().unwrap();
    assert_eq!(snapshot["presence"]["problem"], "no_sensor");

    update(
        &mut core,
        json!({"presence_protection_enabled": false, "keep_awake_with_presence": false}),
    );
    let snapshot = core.snapshot_value().unwrap();
    assert_eq!(
        snapshot["presence"],
        json!({"source": "sensor", "state": "off", "by": null, "problem": null})
    );
}

#[test]
fn the_next_tick_covers_the_wait_the_armed_lock_and_the_keep_awake_renewal() {
    // The remaining wait of an absence.
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    configure(&mut core, "sensor", 5);
    present(&mut core, 1000);
    let snapshot = absent(&mut core, 2000);
    assert_eq!(presence_state(&snapshot), "waiting");
    assert_eq!(snapshot["sensors"]["next_tick_in_ms"], 5000);
    let snapshot = tick(&mut core, 4000);
    assert_eq!(snapshot["sensors"]["next_tick_in_ms"], 3000);

    // An armed lock stage needs a tick each second.
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    on_ac(&mut core);
    update(
        &mut core,
        json!({"lock_on_absence": true, "lock_delay_s": 5.0}),
    );
    configure(&mut core, "sensor", 0);
    present(&mut core, 1000);
    let snapshot = absent(&mut core, 2000);
    assert_eq!(lock_stage(&snapshot), "armed");
    assert_eq!(snapshot["sensors"]["next_tick_in_ms"], 1000);

    // Keep awake needs a renewal at most every 10 seconds while the sensor says present.
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    update(&mut core, json!({"keep_awake_with_presence": true}));
    configure(&mut core, "sensor", 0);
    set_session(&mut core, true);
    let snapshot = present(&mut core, 1000);
    assert_eq!(snapshot["sensors"]["next_tick_in_ms"], 10_000);
}

#[test]
fn presence_changes_are_logged_once_per_change_without_names_or_values() {
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    configure(&mut core, "sensor", 0);
    core.drain_diagnostics();
    present(&mut core, 1000);
    present(&mut core, 1500);
    absent(&mut core, 2000);
    let lines = core.drain_diagnostics();
    let presence: Vec<&String> = lines
        .iter()
        .filter(|line| line.starts_with("sensor_presence"))
        .collect();
    assert_eq!(
        presence,
        vec![
            "sensor_presence state=present problem=none",
            "sensor_presence state=absent problem=none",
        ]
    );
    assert!(lines.iter().all(|line| !line.contains("desk")
        && !line.contains("Desk")
        && !line.contains("binary_sensor")));
}

#[test]
fn a_sensor_stuck_on_absent_with_dims_does_not_grow_the_queue_on_ticks() {
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    on_ac(&mut core);
    update(
        &mut core,
        json!({"lock_on_absence": true, "lock_delay_s": 5.0}),
    );
    configure(&mut core, "sensor", 0);
    present(&mut core, 1000);
    absent(&mut core, 2000);
    acknowledge(&mut core);
    assert!(dimmed(&core.snapshot_value().unwrap(), "m1"));
    let before = core.snapshot_value().unwrap()["pending_actions"].clone();
    for at_ms in (3_000..=20_000).step_by(1_000) {
        let snapshot = tick(&mut core, at_ms);
        assert_eq!(snapshot["pending_actions"], before, "at {at_ms}");
    }
}

#[test]
fn an_unlock_does_not_dim_or_lock_again_for_an_absence_seen_before_the_lock() {
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    on_ac(&mut core);
    update(
        &mut core,
        json!({"lock_on_absence": true, "lock_delay_s": 5.0}),
    );
    configure(&mut core, "camera_and_sensor", 0);
    set_session(&mut core, true);
    // The sensor and the camera both confirm an absence.
    present(&mut core, 1000);
    absent(&mut core, 2000);
    camera_sample(&mut core, "present", 1_000);
    for offset in [1_250, 1_500, 1_750, 2_000] {
        camera_sample(&mut core, "absent", offset);
    }
    acknowledge(&mut core);
    // The absence came from the camera, so the lock waits for a sensor tick before it arms.
    let snapshot = core.snapshot_value().unwrap();
    assert!(dimmed(&snapshot, "m1"));
    assert_eq!(lock_stage(&snapshot), "idle");
    let snapshot = tick(&mut core, 3_000);
    assert_eq!(lock_stage(&snapshot), "armed");
    acknowledge(&mut core);
    let snapshot = tick(&mut core, 8_000);
    assert!(lock_requested(&snapshot));
    lock_result(&mut core, 1, true);

    set_session(&mut core, false);
    let snapshot = set_session(&mut core, true);
    assert_eq!(lock_stage(&snapshot), "idle");
    assert!(!dimmed(&snapshot, "m1"));

    // Sixty seconds later the sensor ticks: the absence from before the lock never counts again.
    let snapshot = tick(&mut core, 68_000);
    assert_eq!(lock_stage(&snapshot), "idle");
    assert!(!lock_requested(&snapshot));
    assert!(!dimmed(&snapshot, "m1"));
    assert_ne!(presence_state(&snapshot), "absent");
}

#[test]
fn the_end_of_a_screensaver_lock_does_not_dim_or_lock_again_for_an_absence_seen_before_it() {
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    on_ac(&mut core);
    update(
        &mut core,
        json!({"lock_on_absence": true, "lock_delay_s": 5.0, "absence_action": "screensaver"}),
    );
    configure(&mut core, "camera_and_sensor", 0);
    set_session(&mut core, true);
    present(&mut core, 1000);
    absent(&mut core, 2000);
    camera_sample(&mut core, "present", 1_000);
    for offset in [1_250, 1_500, 1_750, 2_000] {
        camera_sample(&mut core, "absent", offset);
    }
    acknowledge(&mut core);
    let snapshot = tick(&mut core, 3_000);
    assert_eq!(lock_stage(&snapshot), "armed");
    acknowledge(&mut core);
    let snapshot = tick(&mut core, 8_000);
    assert!(lock_requested(&snapshot));
    assert_eq!(snapshot["lock"]["action"], "screensaver");
    lock_result(&mut core, 1, true);

    send(
        &mut core,
        &json!({"type": "screensaver", "state": "active"}),
    );
    let snapshot = send(
        &mut core,
        &json!({"type": "screensaver", "state": "inactive"}),
    );
    assert_eq!(lock_stage(&snapshot), "idle");
    assert!(!dimmed(&snapshot, "m1"));

    let snapshot = tick(&mut core, 68_000);
    assert_eq!(lock_stage(&snapshot), "idle");
    assert!(!lock_requested(&snapshot));
    assert!(!dimmed(&snapshot, "m1"));
    assert_ne!(presence_state(&snapshot), "absent");
}

#[test]
fn a_camera_absence_long_after_the_last_sensor_command_waits_the_full_lock_delay() {
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    on_ac(&mut core);
    update(
        &mut core,
        json!({"lock_on_absence": true, "lock_delay_s": 5.0}),
    );
    configure(&mut core, "camera_and_sensor", 0);
    set_session(&mut core, true);
    // The last sensor command is at 1 s. The camera alone confirms the absence afterwards.
    lost(&mut core, 1_000);
    camera_sample(&mut core, "present", 1_000);
    for offset in [1_250, 1_500, 1_750, 2_000] {
        camera_sample(&mut core, "absent", offset);
    }
    let snapshot = core.snapshot_value().unwrap();
    assert!(dimmed(&snapshot, "m1"));
    assert_eq!(lock_stage(&snapshot), "idle");
    assert_eq!(snapshot["sensors"]["next_tick_in_ms"], 1);
    acknowledge(&mut core);

    let snapshot = tick(&mut core, 60_000);
    assert_eq!(lock_stage(&snapshot), "armed");
    assert!(!lock_requested(&snapshot));
    acknowledge(&mut core);
    let snapshot = tick(&mut core, 64_999);
    assert_eq!(lock_stage(&snapshot), "armed");
    assert!(!lock_requested(&snapshot));
    let snapshot = tick(&mut core, 65_000);
    assert!(lock_requested(&snapshot));
    assert_eq!(snapshot["lock"]["token"], 1);
}

#[test]
fn an_armed_lock_from_the_sensor_restarts_when_the_presence_source_changes_to_the_camera() {
    // T011: the sensor arms the lock on the sensor clock, and the camera samples carry wall-clock
    // times. An armed stage that survives the source change would compare the two clocks, so one
    // camera absence inside the delay would request the lock at once.
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    on_ac(&mut core);
    update(
        &mut core,
        json!({"lock_on_absence": true, "lock_delay_s": 5.0}),
    );
    configure(&mut core, "sensor", 0);
    present(&mut core, 1000);
    let snapshot = absent(&mut core, 2000);
    assert_eq!(lock_stage(&snapshot), "armed");
    acknowledge(&mut core);

    // Within the delay the source moves to the camera, and the camera reports one absence.
    configure(&mut core, "camera", 0);
    let snapshot = camera_sample(&mut core, "absent", 1_000);
    assert!(!lock_requested(&snapshot));
    assert_eq!(lock_stage(&snapshot), "armed");
}

#[test]
fn a_sensor_source_without_a_chosen_sensor_releases_its_dims() {
    let desk = json!({"id": DESK, "name": "Desk", "kind": "boolean",
                      "entity_id": "binary_sensor.desk"});

    // The sensor is still listed, and the choice of it is set to none.
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    on_ac(&mut core);
    configure(&mut core, "sensor", 0);
    present(&mut core, 1000);
    absent(&mut core, 2000);
    acknowledge(&mut core);
    assert!(dimmed(&core.snapshot_value().unwrap(), "m1"));
    let snapshot = update(
        &mut core,
        json!({"sensors": {"items": [desk], "presence_source": "sensor",
                           "presence_sensor_id": null, "absence_wait_s": 0}}),
    );
    assert!(!dimmed(&snapshot, "m1"));

    // The sensor is removed from the list, and its choice goes with it.
    let mut core = new_core();
    discover(&mut core, "m1", 50.0);
    on_ac(&mut core);
    configure(&mut core, "sensor", 0);
    present(&mut core, 1000);
    absent(&mut core, 2000);
    acknowledge(&mut core);
    assert!(dimmed(&core.snapshot_value().unwrap(), "m1"));
    let snapshot = update(
        &mut core,
        json!({"sensors": {"items": [], "presence_source": "sensor",
                           "presence_sensor_id": null, "absence_wait_s": 0}}),
    );
    assert!(!dimmed(&snapshot, "m1"));
}

//! Contract tests for monitors that follow a light sensor, through the public `Core` API. The rules
//! follow specs/archived/home-assistant-sensors/contracts.md and spec.md (FR-018, FR-019, US-005).

use serde_json::{json, Value};
use telaviva_core::{Core, CoreOptions};

// Lux to percent: 0 lux is 10 percent, 1000 lux is 90 percent, so 500 lux is 50 percent.
const CURVE: [(f64, f64); 2] = [(0.0, 10.0), (1000.0, 90.0)];

fn core() -> Core {
    Core::new(CoreOptions::default()).expect("a core without a settings file")
}

fn send(core: &mut Core, command: &Value) -> Value {
    core.submit_json(&serde_json::to_vec(command).unwrap())
        .expect("the command is accepted");
    core.snapshot_value().unwrap()
}

fn points(points: &[(f64, f64)]) -> Value {
    Value::Array(
        points
            .iter()
            .map(|(value, brightness)| json!({"value": value, "brightness": brightness}))
            .collect(),
    )
}

/// A monitor that the core can control: stable identity, brightness 0 to 100 at `raw`.
fn discover(core: &mut Core, id: &str, raw: f64) -> Value {
    send(
        core,
        &json!({"type":"monitor_discovered","monitor":{
            "id":id,"name":id,"identity_status":"stable","connection_path":"usb",
            "brightness":{"supported":true,"value":raw,"raw":raw,"min":0,"max":100},
            "volume":{"supported":false,"value":null,"raw":null,"min":0,"max":100}}}),
    )
}

/// A monitor id, the sensor it follows, and that sensor's curve.
type Binding<'a> = (&'a str, &'a str, &'a [(f64, f64)]);

/// Sets the numeric sensors and binds each monitor to one sensor and its curve.
fn configure(core: &mut Core, sensors: &[&str], bindings: &[Binding]) -> Value {
    let items: Vec<Value> = sensors
        .iter()
        .map(|id| {
            json!({"id": id, "name": id, "kind": "numeric",
                   "entity_id": format!("sensor.{}", id.replace('-', "_"))})
        })
        .collect();
    let mut monitors = serde_json::Map::new();
    for (monitor, sensor, curve) in bindings {
        monitors.insert(
            (*monitor).to_owned(),
            json!({"sensor_id": sensor, "curves": {(*sensor): points(curve)}}),
        );
    }
    send(
        core,
        &json!({"type":"update_settings","settings":{"sensors":{
            "items": items, "brightness_enabled": true, "monitors": monitors}}}),
    )
}

/// Sends a sensor_state. `readings` lists (sensor id, value); None is a sensor that is waiting.
fn state(core: &mut Core, at_ms: u64, connection: &str, readings: &[(&str, Option<f64>)]) -> Value {
    let values: Vec<Value> = readings
        .iter()
        .map(|(id, value)| match value {
            Some(v) => json!({"id": id, "status": "ok", "value": v, "live": true,
                              "received_at_ms": at_ms}),
            None => json!({"id": id, "status": "waiting", "value": null, "live": false,
                           "received_at_ms": null}),
        })
        .collect();
    let error = if connection == "connected" {
        Value::Null
    } else {
        json!("closed")
    };
    send(
        core,
        &json!({"type":"sensor_state","at_ms":at_ms,"connection":connection,
                "error":error,"values":values}),
    )
}

fn connected(core: &mut Core, at_ms: u64, readings: &[(&str, Option<f64>)]) -> Value {
    state(core, at_ms, "connected", readings)
}

fn tick(core: &mut Core, at_ms: u64) -> Value {
    send(core, &json!({"type":"sensor_tick","at_ms":at_ms}))
}

/// Acknowledges every pending action of the shell the way the monitor would, and returns the
/// brightness writes (monitor id, raw value) in order. A readback reports the monitor's current raw
/// value, so an ownership check passes as it does on hardware.
fn take_writes(core: &mut Core) -> Vec<(String, f64)> {
    let mut written = Vec::new();
    for _ in 0..100 {
        let snapshot = core.snapshot_value().unwrap();
        let pending: Vec<Value> = snapshot["pending_actions"]
            .as_array()
            .unwrap()
            .iter()
            .filter(|a| a["kind"] == "set_brightness" || a["kind"] == "read_brightness")
            .cloned()
            .collect();
        if pending.is_empty() {
            return written;
        }
        for action in pending {
            let value = if action["kind"] == "set_brightness" {
                let value = action["value"].as_f64().unwrap();
                written.push((action["monitor_id"].as_str().unwrap().to_owned(), value));
                value
            } else {
                let snapshot = core.snapshot_value().unwrap();
                let current = monitor(&snapshot, action["monitor_id"].as_str().unwrap()).unwrap()
                    ["brightness"]["raw"]
                    .as_f64()
                    .unwrap();
                current
            };
            send(
                core,
                &json!({"type":"hardware_result","action_id":action["id"],
                        "generation":action["generation"],"ok":true,"value":value}),
            );
        }
    }
    panic!("the shell never acknowledged its actions");
}

fn writes_to(writes: &[(String, f64)], monitor: &str) -> Vec<f64> {
    writes
        .iter()
        .filter(|(id, _)| id == monitor)
        .map(|(_, value)| *value)
        .collect()
}

fn monitor<'a>(snapshot: &'a Value, id: &str) -> Option<&'a Value> {
    snapshot["monitors"]
        .as_array()
        .unwrap()
        .iter()
        .find(|m| m["id"] == id)
}

fn sensor_follow(snapshot: &Value, id: &str) -> String {
    monitor(snapshot, id).expect("monitor is connected")["sensor_follow"]
        .as_str()
        .unwrap()
        .to_owned()
}

fn follow_active(snapshot: &Value, id: &str) -> String {
    monitor(snapshot, id).expect("monitor is connected")["follow_active"]
        .as_str()
        .unwrap()
        .to_owned()
}

fn builtin(core: &mut Core, available: bool, brightness: Value) -> Value {
    send(
        core,
        &json!({"type":"builtin_display","available":available,"brightness":brightness,
                "calibrating":false}),
    )
}

/// Ambient follow on, with a laptop curve that maps the built-in level to the same percent.
fn enable_laptop_follow(core: &mut Core, monitor_id: &str) -> Value {
    send(
        core,
        &json!({"type":"update_settings","settings":{"ambient_follow_enabled":true,
            "ambient_curves":{(monitor_id): {"points":[
                {"monitor":10.0,"builtin":10.0},{"monitor":90.0,"builtin":90.0}]}}}}),
    )
}

fn set_brightness(core: &mut Core, monitor_id: &str, value: f64) -> Value {
    send(
        core,
        &json!({"type":"set_brightness","monitor_id":monitor_id,"value":value}),
    )
}

#[test]
fn a_monitor_follows_its_sensor_without_a_built_in_display() {
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-1"], &[("ext", "s-1", &CURVE)]);
    let snapshot = connected(&mut core, 1000, &[("s-1", Some(500.0))]);
    assert_eq!(take_writes(&mut core), vec![("ext".to_owned(), 50.0)]);
    assert_eq!(sensor_follow(&snapshot, "ext"), "following");
    assert_eq!(follow_active(&snapshot, "ext"), "sensor");
}

#[test]
fn a_closed_lid_or_an_absent_built_in_screen_does_not_stop_the_sensor_source() {
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-1"], &[("ext", "s-1", &CURVE)]);
    builtin(&mut core, false, Value::Null);
    connected(&mut core, 1000, &[("s-1", Some(500.0))]);
    assert_eq!(take_writes(&mut core), vec![("ext".to_owned(), 50.0)]);
    connected(&mut core, 2000, &[("s-1", Some(1000.0))]);
    tick(&mut core, 3000);
    assert!(take_writes(&mut core).iter().all(|(id, _)| id == "ext"));
    let snapshot = tick(&mut core, 30_000);
    assert_eq!(sensor_follow(&snapshot, "ext"), "following");
}

#[test]
fn two_monitors_on_two_sensors_change_independently() {
    let mut core = core();
    discover(&mut core, "m-1", 30.0);
    discover(&mut core, "m-2", 60.0);
    configure(
        &mut core,
        &["s-1", "s-2"],
        &[("m-1", "s-1", &CURVE), ("m-2", "s-2", &CURVE)],
    );
    connected(
        &mut core,
        1000,
        &[("s-1", Some(500.0)), ("s-2", Some(200.0))],
    );
    let writes = take_writes(&mut core);
    assert_eq!(writes_to(&writes, "m-1"), vec![50.0]);
    assert_eq!(writes_to(&writes, "m-2"), vec![26.0]);
    connected(
        &mut core,
        2000,
        &[("s-1", Some(500.0)), ("s-2", Some(800.0))],
    );
    let mut moved = Vec::new();
    for at_ms in (3000..=20_000).step_by(1000) {
        tick(&mut core, at_ms);
        moved.extend(take_writes(&mut core));
    }
    assert!(!moved.is_empty());
    assert!(writes_to(&moved, "m-1").is_empty());
    assert!((writes_to(&moved, "m-2").last().unwrap() - 74.0).abs() <= 1.0);
}

#[test]
fn a_value_of_zero_keeps_the_first_point_brightness() {
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(
        &mut core,
        &["s-1"],
        &[("ext", "s-1", &[(5.0, 12.0), (800.0, 85.0)])],
    );
    connected(&mut core, 1000, &[("s-1", Some(0.0))]);
    assert_eq!(take_writes(&mut core), vec![("ext".to_owned(), 12.0)]);
}

#[test]
fn a_noise_of_five_percent_for_ten_minutes_writes_nothing_after_the_first_value() {
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-1"], &[("ext", "s-1", &CURVE)]);
    let mut writes = Vec::new();
    for second in 1..=600u64 {
        let wobble = ((second * 37 % 21) as f64 - 10.0) / 10.0;
        let lux = 500.0 * (1.0 + 0.05 * wobble);
        connected(&mut core, second * 1000, &[("s-1", Some(lux))]);
        writes.extend(take_writes(&mut core));
    }
    assert_eq!(writes, vec![("ext".to_owned(), writes[0].1)]);
}

#[test]
fn a_full_range_step_reaches_the_mapped_value_within_ten_seconds_with_one_write_a_second() {
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-1"], &[("ext", "s-1", &CURVE)]);
    connected(&mut core, 1000, &[("s-1", Some(0.0))]);
    take_writes(&mut core);
    connected(&mut core, 2000, &[("s-1", Some(1000.0))]);
    let mut written = Vec::new();
    for at_ms in (3000..=14_000).step_by(1000) {
        tick(&mut core, at_ms);
        let writes = take_writes(&mut core);
        assert!(writes.len() <= 1, "at {at_ms} ms: {writes:?}");
        written.push((at_ms, writes));
    }
    let reached = written
        .iter()
        .filter_map(|(at_ms, writes)| writes.first().map(|(_, v)| (*at_ms, *v)))
        .find(|(_, value)| (value - 90.0).abs() <= 1.0);
    let (at_ms, _) = reached.expect("the monitor reaches 90 percent");
    assert!(at_ms <= 12_000, "reached at {at_ms} ms");
}

#[test]
fn a_manual_change_holds_until_the_light_moves_ten_points() {
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-1"], &[("ext", "s-1", &CURVE)]);
    connected(&mut core, 1000, &[("s-1", Some(500.0))]);
    take_writes(&mut core);
    let snapshot = set_brightness(&mut core, "ext", 20.0);
    assert_eq!(sensor_follow(&snapshot, "ext"), "held");
    assert_eq!(follow_active(&snapshot, "ext"), "none");
    assert_eq!(take_writes(&mut core), vec![("ext".to_owned(), 20.0)]);
    connected(&mut core, 2000, &[("s-1", Some(800.0))]);
    tick(&mut core, 3000);
    assert!(take_writes(&mut core).is_empty());
    assert_eq!(
        sensor_follow(&core.snapshot_value().unwrap(), "ext"),
        "held"
    );
    tick(&mut core, 4000);
    let snapshot = core.snapshot_value().unwrap();
    assert_eq!(sensor_follow(&snapshot, "ext"), "following");
    let mut written = Vec::new();
    for at_ms in (5000..=20_000).step_by(1000) {
        tick(&mut core, at_ms);
        written.extend(take_writes(&mut core));
    }
    assert!((writes_to(&written, "ext").last().unwrap() - 74.0).abs() <= 1.0);
}

#[test]
fn a_short_loss_waits_keeps_the_target_and_resumes_without_a_jump() {
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-1"], &[("ext", "s-1", &CURVE)]);
    connected(&mut core, 1000, &[("s-1", Some(500.0))]);
    take_writes(&mut core);
    let snapshot = state(&mut core, 2000, "disconnected", &[("s-1", None)]);
    assert_eq!(sensor_follow(&snapshot, "ext"), "waiting");
    assert_eq!(follow_active(&snapshot, "ext"), "sensor");
    tick(&mut core, 31_000);
    assert_eq!(
        sensor_follow(&core.snapshot_value().unwrap(), "ext"),
        "waiting"
    );
    let snapshot = connected(&mut core, 31_500, &[("s-1", Some(500.0))]);
    assert_eq!(sensor_follow(&snapshot, "ext"), "following");
    assert!(take_writes(&mut core).is_empty());
}

#[test]
fn a_loss_of_thirty_seconds_falls_back_to_the_laptop_screen_when_it_is_enabled() {
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-1"], &[("ext", "s-1", &CURVE)]);
    enable_laptop_follow(&mut core, "ext");
    builtin(&mut core, true, json!(50.0));
    connected(&mut core, 1000, &[("s-1", Some(500.0))]);
    take_writes(&mut core);
    state(&mut core, 2000, "disconnected", &[("s-1", None)]);
    builtin(&mut core, true, json!(70.0));
    assert!(take_writes(&mut core).is_empty());
    let snapshot = tick(&mut core, 32_000);
    assert_eq!(sensor_follow(&snapshot, "ext"), "fallback");
    assert_eq!(follow_active(&snapshot, "ext"), "laptop");
    assert_eq!(take_writes(&mut core), vec![("ext".to_owned(), 70.0)]);
    let snapshot = connected(&mut core, 40_000, &[("s-1", Some(800.0))]);
    assert_eq!(sensor_follow(&snapshot, "ext"), "following");
    assert_eq!(take_writes(&mut core), vec![("ext".to_owned(), 74.0)]);
}

#[test]
fn a_loss_of_thirty_seconds_keeps_manual_control_when_the_laptop_source_is_not_enabled() {
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-1"], &[("ext", "s-1", &CURVE)]);
    builtin(&mut core, true, json!(70.0));
    connected(&mut core, 1000, &[("s-1", Some(500.0))]);
    take_writes(&mut core);
    state(&mut core, 2000, "disconnected", &[("s-1", None)]);
    let snapshot = tick(&mut core, 32_000);
    assert_eq!(sensor_follow(&snapshot, "ext"), "fallback");
    assert_eq!(follow_active(&snapshot, "ext"), "none");
    assert!(take_writes(&mut core).is_empty());
}

#[test]
fn a_monitor_in_protection_takes_the_light_as_it_is_and_restores_the_new_value() {
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-1"], &[("ext", "s-1", &CURVE)]);
    send(
        &mut core,
        &json!({"type":"update_settings","settings":{"screensaver_protection_enabled":true}}),
    );
    connected(&mut core, 1000, &[("s-1", Some(500.0))]);
    take_writes(&mut core);
    send(&mut core, &json!({"type":"screensaver","state":"active"}));
    assert_eq!(take_writes(&mut core), vec![("ext".to_owned(), 1.0)]);
    connected(&mut core, 2000, &[("s-1", Some(800.0))]);
    tick(&mut core, 3000);
    assert!(take_writes(&mut core).is_empty());
    send(&mut core, &json!({"type":"screensaver","state":"inactive"}));
    assert_eq!(take_writes(&mut core), vec![("ext".to_owned(), 74.0)]);
}

#[test]
fn a_calibrating_monitor_is_left_alone_and_follows_again_at_once_when_calibration_ends() {
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-1"], &[("ext", "s-1", &CURVE)]);
    connected(&mut core, 1000, &[("s-1", Some(500.0))]);
    take_writes(&mut core);
    let snapshot = send(
        &mut core,
        &json!({"type":"sensor_calibration","monitor_id":"ext","active":true}),
    );
    assert_eq!(sensor_follow(&snapshot, "ext"), "calibrating");
    assert_eq!(follow_active(&snapshot, "ext"), "none");
    connected(&mut core, 2000, &[("s-1", Some(800.0))]);
    tick(&mut core, 3000);
    assert!(take_writes(&mut core).is_empty());
    let snapshot = send(
        &mut core,
        &json!({"type":"sensor_calibration","monitor_id":"ext","active":false}),
    );
    assert_eq!(sensor_follow(&snapshot, "ext"), "following");
    assert_eq!(take_writes(&mut core), vec![("ext".to_owned(), 74.0)]);
}

#[test]
fn a_disconnected_monitor_keeps_no_follower_and_a_rediscovered_one_starts_fresh() {
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-1"], &[("ext", "s-1", &CURVE)]);
    connected(&mut core, 1000, &[("s-1", Some(500.0))]);
    take_writes(&mut core);
    send(
        &mut core,
        &json!({"type":"monitor_disconnected","monitor_id":"ext"}),
    );
    connected(&mut core, 2000, &[("s-1", Some(800.0))]);
    assert!(take_writes(&mut core).is_empty());
    let snapshot = discover(&mut core, "ext", 30.0);
    assert_eq!(sensor_follow(&snapshot, "ext"), "following");
    assert_eq!(take_writes(&mut core), vec![("ext".to_owned(), 74.0)]);
}

#[test]
fn every_row_of_the_source_table_gives_its_state_and_target() {
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    discover(&mut core, "no-sensor", 30.0);
    discover(&mut core, "one-point", 30.0);
    configure(
        &mut core,
        &["s-1", "s-2"],
        &[("ext", "s-1", &CURVE), ("one-point", "s-2", &[(0.0, 10.0)])],
    );
    enable_laptop_follow(&mut core, "no-sensor");
    builtin(&mut core, true, json!(60.0));
    let snapshot = connected(
        &mut core,
        1000,
        &[("s-1", Some(500.0)), ("s-2", Some(500.0))],
    );
    assert_eq!(sensor_follow(&snapshot, "ext"), "following");
    assert_eq!(sensor_follow(&snapshot, "no-sensor"), "not_configured");
    // T001: a monitor with no sensor follows the laptop screen while laptop following is on.
    assert_eq!(follow_active(&snapshot, "no-sensor"), "laptop");
    assert_eq!(sensor_follow(&snapshot, "one-point"), "not_configured");
    let writes = take_writes(&mut core);
    assert_eq!(writes_to(&writes, "ext"), vec![50.0]);
    assert_eq!(writes_to(&writes, "no-sensor"), vec![60.0]);
    assert!(writes_to(&writes, "one-point").is_empty());

    send(
        &mut core,
        &json!({"type":"update_settings","settings":{"sensors":{"brightness_enabled":false}}}),
    );
    let snapshot = core.snapshot_value().unwrap();
    assert_eq!(sensor_follow(&snapshot, "ext"), "off");
    assert_eq!(follow_active(&snapshot, "ext"), "none");
}

#[test]
fn with_the_source_off_the_laptop_screen_drives_the_monitor_as_before() {
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    enable_laptop_follow(&mut core, "ext");
    builtin(&mut core, true, json!(40.0));
    let snapshot = core.snapshot_value().unwrap();
    assert_eq!(sensor_follow(&snapshot, "ext"), "off");
    assert_eq!(follow_active(&snapshot, "ext"), "laptop");
    assert_eq!(take_writes(&mut core), vec![("ext".to_owned(), 40.0)]);
}

#[test]
fn while_the_sensor_works_laptop_following_does_not_drive_the_monitor() {
    // US-005 and FR-018: the laptop screen's automatic brightness is off for a monitor that follows
    // a working sensor, so only the sensor moves it.
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-1"], &[("ext", "s-1", &CURVE)]);
    enable_laptop_follow(&mut core, "ext");
    // The laptop screen may move the monitor before the sensor works; those writes are not checked.
    builtin(&mut core, true, json!(80.0));
    take_writes(&mut core);
    connected(&mut core, 1000, &[("s-1", Some(500.0))]);
    assert_eq!(take_writes(&mut core), vec![("ext".to_owned(), 50.0)]);
    let snapshot = builtin(&mut core, true, json!(20.0));
    assert_eq!(sensor_follow(&snapshot, "ext"), "following");
    assert_eq!(follow_active(&snapshot, "ext"), "sensor");
    assert!(take_writes(&mut core).is_empty());
    let snapshot = builtin(&mut core, true, json!(90.0));
    assert_eq!(follow_active(&snapshot, "ext"), "sensor");
    assert!(take_writes(&mut core).is_empty());
}

#[test]
fn next_tick_is_one_second_while_moving_the_remaining_time_while_lost_and_null_when_off() {
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-1"], &[("ext", "s-1", &CURVE)]);
    let snapshot = connected(&mut core, 1000, &[("s-1", Some(500.0))]);
    assert_eq!(snapshot["sensors"]["next_tick_in_ms"], Value::Null);
    let snapshot = connected(&mut core, 2000, &[("s-1", Some(800.0))]);
    assert_eq!(snapshot["sensors"]["next_tick_in_ms"], 1000);
    let snapshot = state(&mut core, 3000, "disconnected", &[("s-1", None)]);
    assert_eq!(snapshot["sensors"]["next_tick_in_ms"], 1000);
    let snapshot = tick(&mut core, 3000 + 1000);
    assert_eq!(snapshot["sensors"]["next_tick_in_ms"], 1000);
    let snapshot = send(
        &mut core,
        &json!({"type":"update_settings","settings":{"sensors":{"brightness_enabled":false}}}),
    );
    assert_eq!(snapshot["sensors"]["next_tick_in_ms"], Value::Null);
}

#[test]
fn the_remaining_time_of_a_loss_is_the_tick_while_no_monitor_moves() {
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-1"], &[("ext", "s-1", &CURVE)]);
    connected(&mut core, 1000, &[("s-1", Some(500.0))]);
    let snapshot = state(&mut core, 2000, "disconnected", &[("s-1", None)]);
    assert_eq!(snapshot["sensors"]["next_tick_in_ms"], 30_000);
}

#[test]
fn sensor_calibration_rejects_unknown_fields_and_bad_types_and_accepts_an_unknown_monitor() {
    let mut core = core();
    let before = core.snapshot_value().unwrap();
    for bad in [
        json!({"type":"sensor_calibration","monitor_id":"x","active":true,"extra":1}),
        json!({"type":"sensor_calibration","monitor_id":"x","active":"yes"}),
        json!({"type":"sensor_calibration","monitor_id":7,"active":true}),
        json!({"type":"sensor_calibration","active":true}),
    ] {
        assert!(core
            .submit_json(&serde_json::to_vec(&bad).unwrap())
            .is_err());
    }
    assert_eq!(
        core.snapshot_value().unwrap()["revision"],
        before["revision"]
    );
    send(
        &mut core,
        &json!({"type":"sensor_calibration","monitor_id":"nobody","active":true}),
    );
}

#[test]
fn a_change_of_sensor_follow_state_is_logged_once_without_sensor_names_or_values() {
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-secret"], &[("ext", "s-secret", &CURVE)]);
    // The entity ID of the sensor is sensor.s_secret, so "secret" must not reach the log either.
    core.drain_diagnostics();
    connected(&mut core, 1000, &[("s-secret", Some(500.0))]);
    let lines = |core: &mut Core| -> Vec<String> {
        core.drain_diagnostics()
            .into_iter()
            .filter(|line| line.starts_with("sensor_follow "))
            .collect()
    };
    let first = lines(&mut core);
    assert_eq!(first.len(), 1, "{first:?}");
    assert!(first[0].starts_with("sensor_follow monitor=id-"));
    assert!(first[0].ends_with(" state=following"));
    for line in &first {
        assert!(!line.contains("secret") && !line.contains("500") && !line.contains("ext"));
    }
    connected(&mut core, 2000, &[("s-secret", Some(500.0))]);
    assert!(lines(&mut core).is_empty());
    state(&mut core, 3000, "disconnected", &[("s-secret", None)]);
    let waiting = lines(&mut core);
    assert_eq!(waiting.len(), 1, "{waiting:?}");
    assert!(waiting[0].ends_with(" state=waiting"));
}

#[test]
fn a_monitor_whose_sensor_is_removed_returns_to_the_laptop_screen_while_the_source_stays_on() {
    // T001 and FR-019: the sensor source stays on, but the monitor has no sensor any more, so the
    // laptop screen drives it again while laptop following is on.
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-1"], &[("ext", "s-1", &CURVE)]);
    enable_laptop_follow(&mut core, "ext");
    builtin(&mut core, true, json!(50.0));
    connected(&mut core, 1000, &[("s-1", Some(500.0))]);
    assert_eq!(take_writes(&mut core), vec![("ext".to_owned(), 50.0)]);
    builtin(&mut core, true, json!(70.0));
    assert!(take_writes(&mut core).is_empty());
    let snapshot = configure(&mut core, &["s-1"], &[]);
    assert_eq!(sensor_follow(&snapshot, "ext"), "not_configured");
    assert_eq!(follow_active(&snapshot, "ext"), "laptop");
    assert_eq!(take_writes(&mut core), vec![("ext".to_owned(), 70.0)]);
}

#[test]
fn a_calibrating_monitor_without_a_sensor_is_not_driven_by_the_laptop_screen() {
    // T001: calibration gives no target, whether or not the monitor has a sensor.
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-1"], &[("ext", "s-1", &CURVE)]);
    enable_laptop_follow(&mut core, "ext");
    builtin(&mut core, true, json!(50.0));
    connected(&mut core, 1000, &[("s-1", Some(500.0))]);
    take_writes(&mut core);
    configure(&mut core, &["s-1"], &[]);
    take_writes(&mut core);
    let snapshot = send(
        &mut core,
        &json!({"type":"sensor_calibration","monitor_id":"ext","active":true}),
    );
    assert_eq!(follow_active(&snapshot, "ext"), "none");
    take_writes(&mut core);
    let snapshot = builtin(&mut core, true, json!(70.0));
    assert_eq!(follow_active(&snapshot, "ext"), "none");
    assert!(take_writes(&mut core).is_empty());
}

#[test]
fn laptop_following_does_not_drive_a_held_monitor() {
    // FR-018: a manual change holds the monitor, and the laptop screen may not move it meanwhile.
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-1"], &[("ext", "s-1", &CURVE)]);
    enable_laptop_follow(&mut core, "ext");
    builtin(&mut core, true, json!(50.0));
    connected(&mut core, 1000, &[("s-1", Some(500.0))]);
    take_writes(&mut core);
    let snapshot = set_brightness(&mut core, "ext", 20.0);
    assert_eq!(sensor_follow(&snapshot, "ext"), "held");
    take_writes(&mut core);
    let snapshot = builtin(&mut core, true, json!(80.0));
    assert_eq!(sensor_follow(&snapshot, "ext"), "held");
    assert_eq!(follow_active(&snapshot, "ext"), "none");
    assert!(take_writes(&mut core).is_empty());
}

#[test]
fn laptop_following_does_not_drive_a_calibrating_monitor_with_a_sensor() {
    let mut core = core();
    discover(&mut core, "ext", 30.0);
    configure(&mut core, &["s-1"], &[("ext", "s-1", &CURVE)]);
    enable_laptop_follow(&mut core, "ext");
    builtin(&mut core, true, json!(50.0));
    connected(&mut core, 1000, &[("s-1", Some(500.0))]);
    take_writes(&mut core);
    let snapshot = send(
        &mut core,
        &json!({"type":"sensor_calibration","monitor_id":"ext","active":true}),
    );
    assert_eq!(sensor_follow(&snapshot, "ext"), "calibrating");
    take_writes(&mut core);
    let snapshot = builtin(&mut core, true, json!(80.0));
    assert_eq!(follow_active(&snapshot, "ext"), "none");
    assert!(take_writes(&mut core).is_empty());
}

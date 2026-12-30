use serde_json::{json, Value};
use std::path::{Path, PathBuf};
use telaviva_core::{Core, CoreOptions};

fn send(core: &mut Core, event: Value) -> Value {
    core.submit_json(&serde_json::to_vec(&event).unwrap())
        .unwrap();
    core.snapshot_value().unwrap()
}

fn update_sensors(core: &mut Core, sensors: Value) -> Result<(), String> {
    core.submit_json(
        &serde_json::to_vec(&json!({"type": "update_settings", "settings": {"sensors": sensors}}))
            .unwrap(),
    )
}

fn snapshot_sensors(core: &Core) -> Value {
    core.snapshot_value().unwrap()["settings"]["sensors"].clone()
}

// The object as the snapshot shows it when nothing is configured.
fn default_sensors_object() -> Value {
    json!({
        "server": {"enabled": false, "host": "", "port": 1883, "username": "", "tls": false},
        "items": [],
        "brightness_enabled": false,
        "monitors": {},
        "presence_source": "camera",
        "presence_sensor_id": null,
        "absence_wait_s": 5
    })
}

// A valid object. Every rule test changes one part of it.
fn base_sensors() -> Value {
    json!({
        "server": {"enabled": true, "host": "192.168.1.10", "port": 1883, "username": "telaviva", "tls": false},
        "items": [
            {"id": "s-1f3a", "name": "Office light", "kind": "numeric", "topic": "zigbee2mqtt/office", "field": "/illuminance", "availability_topic": "zigbee2mqtt/office/availability"},
            {"id": "s-88c0", "name": "Desk radar", "kind": "boolean", "topic": "zigbee2mqtt/desk", "field": "/occupancy", "availability_topic": "", "present": "true", "absent": "false"}
        ],
        "brightness_enabled": true,
        "monitors": {"display-1": {"sensor_id": "s-1f3a", "curves": {"s-1f3a": [{"value": 5.0, "brightness": 12.0}, {"value": 800.0, "brightness": 85.0}]}}},
        "presence_source": "camera",
        "presence_sensor_id": null,
        "absence_wait_s": 5
    })
}

fn numeric_item(id: &str) -> Value {
    json!({"id": id, "name": "Light", "kind": "numeric", "topic": "zigbee2mqtt/light", "field": "/illuminance", "availability_topic": ""})
}

fn boolean_item(id: &str) -> Value {
    json!({"id": id, "name": "Radar", "kind": "boolean", "topic": "zigbee2mqtt/radar", "field": "/occupancy", "availability_topic": "", "present": "true", "absent": "false"})
}

// The base object with other items. Its monitors are empty so that only the item rule is tested.
fn with_items(items: Vec<Value>) -> Value {
    let mut sensors = base_sensors();
    sensors["items"] = Value::Array(items);
    sensors["monitors"] = json!({});
    sensors
}

// The base object with one changed key on the numeric item "s-1f3a".
fn with_item_value(key: &str, value: Value) -> Value {
    let mut item = numeric_item("s-1f3a");
    item[key] = value;
    with_items(vec![item])
}

fn with_monitors(monitors: Value) -> Value {
    let mut sensors = base_sensors();
    sensors["monitors"] = monitors;
    sensors
}

fn monitors_named(ids: impl Iterator<Item = String>) -> Value {
    Value::Object(
        ids.map(|id| (id, json!({"sensor_id": null, "curves": {}})))
            .collect(),
    )
}

fn curve() -> Value {
    json!([{"value": 1.0, "brightness": 10.0}, {"value": 2.0, "brightness": 20.0}])
}

// Points with ascending values and brightness 10.
fn points(count: usize) -> Value {
    Value::Array(
        (0..count)
            .map(|i| json!({"value": i as f64 * 1000.5 + 0.25, "brightness": 10.0}))
            .collect(),
    )
}

// Sixteen numeric items with the longest allowed topics, fields and availability topics, and a
// curve of `points_per_curve` points for each of them on `monitor_count` monitors.
fn long_sensors(points_per_curve: usize, monitor_count: usize) -> Value {
    let items: Vec<Value> = (0..16)
        .map(|i| {
            json!({
                "id": format!("n-{i:02}"),
                "name": "Light",
                "kind": "numeric",
                "topic": "a".repeat(256),
                "field": format!("/{}", "b".repeat(255)),
                "availability_topic": "c".repeat(256)
            })
        })
        .collect();
    let curves: serde_json::Map<String, Value> = (0..16)
        .map(|i| (format!("n-{i:02}"), points(points_per_curve)))
        .collect();
    let monitors: serde_json::Map<String, Value> = (0..monitor_count)
        .map(|m| {
            (
                format!("display-{m}"),
                json!({"sensor_id": null, "curves": curves.clone()}),
            )
        })
        .collect();
    let mut sensors = with_items(items);
    sensors["monitors"] = Value::Object(monitors);
    sensors
}

// The object is refused, and the stored sensors stay as they were.
fn assert_rejected(core: &mut Core, sensors: Value) {
    let before = snapshot_sensors(core);
    assert!(
        update_sensors(core, sensors.clone()).is_err(),
        "accepted: {sensors}"
    );
    assert_eq!(snapshot_sensors(core), before);
}

fn temp_root(name: &str) -> PathBuf {
    let root = std::env::temp_dir().join(format!("telaviva-sensors-{name}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&root);
    std::fs::create_dir_all(&root).unwrap();
    root
}

fn core_at(path: &Path) -> Core {
    Core::new(CoreOptions {
        config_path: Some(path.to_path_buf()),
        ..CoreOptions::default()
    })
    .unwrap()
}

fn read_settings_file(path: &Path) -> Value {
    serde_json::from_slice(&std::fs::read(path).unwrap()).unwrap()
}

#[test]
fn valid_sensors_object_is_accepted_and_returned_in_full() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    update_sensors(&mut core, base_sensors()).unwrap();
    assert_eq!(snapshot_sensors(&core), base_sensors());
}

#[test]
fn server_host_is_limited_to_253_bytes() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let mut sensors = base_sensors();
    sensors["server"]["host"] = json!("a".repeat(254));
    assert_rejected(&mut core, sensors.clone());
    sensors["server"]["host"] = json!("a".repeat(253));
    update_sensors(&mut core, sensors).unwrap();
}

#[test]
fn server_host_rejects_whitespace_slash_at_sign_and_scheme() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    for host in [
        "mqtt host",
        "192.168.1.10 ",
        "mqtt://192.168.1.10",
        "192.168.1.10/telaviva",
        "user@192.168.1.10",
    ] {
        let mut sensors = base_sensors();
        sensors["server"]["host"] = json!(host);
        assert_rejected(&mut core, sensors);
    }
}

#[test]
fn server_host_is_required_when_the_server_is_enabled() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let mut sensors = base_sensors();
    sensors["server"]["host"] = json!("");
    assert_rejected(&mut core, sensors.clone());
    sensors["server"]["enabled"] = json!(false);
    update_sensors(&mut core, sensors).unwrap();
}

#[test]
fn server_port_must_be_1_to_65535() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    for port in [0, 65536] {
        let mut sensors = base_sensors();
        sensors["server"]["port"] = json!(port);
        assert_rejected(&mut core, sensors);
    }
    let mut sensors = base_sensors();
    sensors["server"]["port"] = json!(65535);
    update_sensors(&mut core, sensors).unwrap();
}

#[test]
fn server_username_is_limited_to_128_bytes_without_nul() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let mut sensors = base_sensors();
    sensors["server"]["username"] = json!("a".repeat(129));
    assert_rejected(&mut core, sensors.clone());
    sensors["server"]["username"] = json!("ab\u{0}cd");
    assert_rejected(&mut core, sensors.clone());
    sensors["server"]["username"] = json!("a".repeat(128));
    update_sensors(&mut core, sensors).unwrap();
}

#[test]
fn server_flags_must_be_booleans() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    for field in ["enabled", "tls"] {
        let mut sensors = base_sensors();
        sensors["server"][field] = json!("yes");
        assert_rejected(&mut core, sensors);
    }
    let mut sensors = base_sensors();
    sensors["brightness_enabled"] = json!("yes");
    assert_rejected(&mut core, sensors);
}

#[test]
fn password_is_not_part_of_the_sensors_object() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let mut sensors = base_sensors();
    sensors["server"]["password"] = json!("secret");
    assert_rejected(&mut core, sensors);
}

#[test]
fn items_are_limited_to_32_with_unique_ids() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let items: Vec<Value> = (0..33).map(|i| numeric_item(&format!("n-{i}"))).collect();
    assert_rejected(&mut core, with_items(items));
    assert_rejected(
        &mut core,
        with_items(vec![numeric_item("n-1"), numeric_item("n-1")]),
    );
    let items: Vec<Value> = (0..32).map(|i| numeric_item(&format!("n-{i}"))).collect();
    update_sensors(&mut core, with_items(items)).unwrap();
}

#[test]
fn item_id_must_be_a_lowercase_slug_of_1_to_32_characters() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    for id in ["", "S1", "a_b"] {
        assert_rejected(&mut core, with_items(vec![numeric_item(id)]));
    }
    let long = "a".repeat(33);
    assert_rejected(&mut core, with_items(vec![numeric_item(&long)]));
    let max = "a".repeat(32);
    update_sensors(&mut core, with_items(vec![numeric_item(&max)])).unwrap();
}

#[test]
fn item_name_is_1_to_64_characters_without_control_characters() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    for name in ["", "   ", "Desk\tLight"] {
        assert_rejected(&mut core, with_item_value("name", json!(name)));
    }
    assert_rejected(&mut core, with_item_value("name", json!("a".repeat(65))));
    update_sensors(&mut core, with_item_value("name", json!("a".repeat(64)))).unwrap();
}

#[test]
fn item_kind_must_be_numeric_or_boolean() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    assert_rejected(&mut core, with_item_value("kind", json!("analog")));
}

#[test]
fn item_topic_is_required_and_limited_to_256_bytes_without_wildcards_or_nul() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    for topic in ["", "zigbee2mqtt/#", "zigbee2mqtt/+/state", "zig\u{0}bee"] {
        assert_rejected(&mut core, with_item_value("topic", json!(topic)));
    }
    assert_rejected(&mut core, with_item_value("topic", json!("a".repeat(257))));
    update_sensors(&mut core, with_item_value("topic", json!("a".repeat(256)))).unwrap();
}

#[test]
fn availability_topic_may_be_empty_but_follows_the_topic_rules() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    for topic in ["zigbee2mqtt/#", "zigbee2mqtt/+"] {
        assert_rejected(
            &mut core,
            with_item_value("availability_topic", json!(topic)),
        );
    }
    assert_rejected(
        &mut core,
        with_item_value("availability_topic", json!("a".repeat(257))),
    );
    update_sensors(&mut core, with_item_value("availability_topic", json!(""))).unwrap();
}

#[test]
fn item_field_must_be_empty_or_a_json_pointer_of_256_bytes() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    // Without a leading slash, or with a "~" that is not escaped as "~0" or "~1".
    for field in ["illuminance", "/a~2", "/a~"] {
        assert_rejected(&mut core, with_item_value("field", json!(field)));
    }
    assert_rejected(
        &mut core,
        with_item_value("field", json!(format!("/{}", "b".repeat(256)))),
    );
    for field in ["", "/", "/a~0/b~1"] {
        update_sensors(&mut core, with_item_value("field", json!(field))).unwrap();
    }
    let longest = format!("/{}", "b".repeat(255));
    update_sensors(&mut core, with_item_value("field", json!(longest))).unwrap();
}

fn boolean_with_states(present: Value, absent: Value) -> Value {
    let mut item = boolean_item("s-88c0");
    item["present"] = present;
    item["absent"] = absent;
    with_items(vec![item])
}

#[test]
fn boolean_sensor_needs_distinct_present_and_absent_values_of_1_to_64_characters() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let mut item = boolean_item("s-88c0");
    item.as_object_mut().unwrap().remove("present");
    assert_rejected(&mut core, with_items(vec![item]));
    let mut item = boolean_item("s-88c0");
    item.as_object_mut().unwrap().remove("absent");
    assert_rejected(&mut core, with_items(vec![item]));
    assert_rejected(&mut core, boolean_with_states(json!(""), json!("false")));
    assert_rejected(&mut core, boolean_with_states(json!("true"), json!("True")));
    assert_rejected(
        &mut core,
        boolean_with_states(json!("a".repeat(65)), json!("off")),
    );
    update_sensors(&mut core, boolean_with_states(json!("1"), json!("0"))).unwrap();
    update_sensors(
        &mut core,
        boolean_with_states(json!("a".repeat(64)), json!("b")),
    )
    .unwrap();
}

#[test]
fn numeric_sensor_forbids_present_and_absent_values() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let mut item = numeric_item("s-1f3a");
    item["present"] = json!("true");
    assert_rejected(&mut core, with_items(vec![item]));
    let mut item = numeric_item("s-1f3a");
    item["absent"] = json!("false");
    assert_rejected(&mut core, with_items(vec![item]));
    update_sensors(&mut core, with_items(vec![numeric_item("s-1f3a")])).unwrap();
}

#[test]
fn monitors_are_limited_to_128_entries_with_1_to_512_byte_ids() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    assert_rejected(
        &mut core,
        with_monitors(monitors_named((0..129).map(|i| format!("display-{i}")))),
    );
    update_sensors(
        &mut core,
        with_monitors(monitors_named((0..128).map(|i| format!("display-{i}")))),
    )
    .unwrap();
    assert_rejected(
        &mut core,
        with_monitors(monitors_named(std::iter::once(String::new()))),
    );
    assert_rejected(
        &mut core,
        with_monitors(monitors_named(std::iter::once("a".repeat(513)))),
    );
    update_sensors(
        &mut core,
        with_monitors(monitors_named(std::iter::once("a".repeat(512)))),
    )
    .unwrap();
}

#[test]
fn monitor_sensor_must_name_a_numeric_item_or_be_null() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    for sensor_id in ["s-88c0", "missing"] {
        let monitors = json!({"display-1": {"sensor_id": sensor_id, "curves": {}}});
        assert_rejected(&mut core, with_monitors(monitors));
    }
    let monitors = json!({"display-1": {"sensor_id": null, "curves": {}}});
    update_sensors(&mut core, with_monitors(monitors)).unwrap();
}

#[test]
fn curves_are_limited_to_16_per_monitor_and_keyed_by_numeric_items() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let items: Vec<Value> = (0..17).map(|i| numeric_item(&format!("n-{i}"))).collect();
    let curves_of = |ids: std::ops::Range<usize>| -> Value {
        Value::Object(ids.map(|i| (format!("n-{i}"), curve())).collect())
    };
    let monitor_with = |curves: Value| json!({"display-1": {"sensor_id": null, "curves": curves}});
    let mut sensors = with_items(items);
    sensors["monitors"] = monitor_with(curves_of(0..17));
    assert_rejected(&mut core, sensors.clone());
    sensors["monitors"] = monitor_with(curves_of(0..16));
    update_sensors(&mut core, sensors.clone()).unwrap();

    let mut sensors = with_items(vec![numeric_item("n-0"), boolean_item("b-0")]);
    sensors["monitors"] = json!({"display-1": {"sensor_id": null, "curves": {"b-0": curve()}}});
    assert_rejected(&mut core, sensors.clone());
    sensors["monitors"] = json!({"display-1": {"sensor_id": null, "curves": {"missing": curve()}}});
    assert_rejected(&mut core, sensors);
}

#[test]
fn curve_points_are_at_most_32_strictly_ascending_with_brightness_1_to_100() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let with_curve = |curve: Value| {
        with_monitors(json!({"display-1": {"sensor_id": "s-1f3a", "curves": {"s-1f3a": curve}}}))
    };
    assert_rejected(&mut core, with_curve(points(33)));
    update_sensors(&mut core, with_curve(points(32))).unwrap();

    let descending =
        json!([{"value": 2.0, "brightness": 10.0}, {"value": 1.0, "brightness": 20.0}]);
    assert_rejected(&mut core, with_curve(descending));
    let repeated = json!([{"value": 1.0, "brightness": 10.0}, {"value": 1.0, "brightness": 20.0}]);
    assert_rejected(&mut core, with_curve(repeated));
    for brightness in [0.0, 100.5] {
        let curve = json!([{"value": 1.0, "brightness": brightness}, {"value": 2.0, "brightness": brightness}]);
        assert_rejected(&mut core, with_curve(curve));
    }
    // Only the value must ascend; the brightness may fall. 1 and 100 are the bounds.
    let falling = json!([{"value": 1.0, "brightness": 90.0}, {"value": 2.0, "brightness": 10.0}]);
    update_sensors(&mut core, with_curve(falling)).unwrap();
    let bounds = json!([{"value": 1.0, "brightness": 1.0}, {"value": 2.0, "brightness": 100.0}]);
    update_sensors(&mut core, with_curve(bounds)).unwrap();
}

#[test]
fn presence_source_must_be_camera_sensor_or_camera_and_sensor() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let mut sensors = base_sensors();
    sensors["presence_source"] = json!("both");
    assert_rejected(&mut core, sensors.clone());
    sensors["presence_source"] = json!("camera_and_sensor");
    sensors["presence_sensor_id"] = json!("s-88c0");
    update_sensors(&mut core, sensors.clone()).unwrap();
    sensors["presence_source"] = json!("sensor");
    update_sensors(&mut core, sensors).unwrap();
}

#[test]
fn presence_sensor_must_name_a_boolean_item_or_be_null() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    for sensor_id in ["s-1f3a", "missing"] {
        let mut sensors = base_sensors();
        sensors["presence_sensor_id"] = json!(sensor_id);
        assert_rejected(&mut core, sensors);
    }
    let mut sensors = base_sensors();
    sensors["presence_sensor_id"] = json!("s-88c0");
    update_sensors(&mut core, sensors).unwrap();
}

#[test]
fn absence_wait_must_be_a_whole_number_from_0_to_600() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    for wait in [json!(601), json!(-1), json!(1.5)] {
        let mut sensors = base_sensors();
        sensors["absence_wait_s"] = wait;
        assert_rejected(&mut core, sensors);
    }
    for wait in [0, 600] {
        let mut sensors = base_sensors();
        sensors["absence_wait_s"] = json!(wait);
        update_sensors(&mut core, sensors).unwrap();
    }
}

#[test]
fn serialized_sensors_object_is_limited_to_48_kib() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let sensors = long_sensors(32, 2);
    let size = serde_json::to_vec(&sensors).unwrap().len();
    // The fixture must be over the limit, and the whole command must still fit in 64 KiB, so the
    // rejection below is caused by the size rule alone.
    assert!(
        size > 48 * 1024 && size < 60 * 1024,
        "fixture is {size} bytes"
    );
    assert_rejected(&mut core, sensors);
    update_sensors(&mut core, long_sensors(2, 2)).unwrap();
}

#[test]
fn sensor_errors_never_echo_the_host_user_topics_or_names() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let mut sensors = base_sensors();
    sensors["server"]["host"] = json!("secret-host name");
    let err = update_sensors(&mut core, sensors).unwrap_err();
    assert!(!err.contains("secret-host"), "{err}");

    let mut sensors = base_sensors();
    sensors["server"]["username"] = json!("secret-user\u{0}");
    let err = update_sensors(&mut core, sensors).unwrap_err();
    assert!(!err.contains("secret-user"), "{err}");

    // A type error from serde would echo the value, so the message is fixed instead.
    let mut sensors = base_sensors();
    sensors["items"] = json!("secret-topic/x");
    let err = update_sensors(&mut core, sensors).unwrap_err();
    assert!(!err.contains("secret-topic"), "{err}");

    let err = update_sensors(
        &mut core,
        with_item_value("name", json!("Secret Name\u{7}")),
    )
    .unwrap_err();
    assert!(!err.contains("Secret"), "{err}");

    let err = update_sensors(&mut core, with_item_value("topic", json!("secret/#"))).unwrap_err();
    assert!(!err.contains("secret"), "{err}");
}

#[test]
fn default_sensors_object_is_not_written_after_an_unrelated_update() {
    let root = temp_root("omit-default");
    let path = root.join("settings.json");
    let mut core = core_at(&path);
    send(
        &mut core,
        json!({"type": "update_settings", "settings": {"locale": "en-US"}}),
    );
    assert!(read_settings_file(&path).get("sensors").is_none());
    let _ = std::fs::remove_dir_all(root);
}

#[test]
fn non_default_sensors_object_is_written_and_survives_a_restart() {
    let root = temp_root("write-sensors");
    let path = root.join("settings.json");
    let mut core = core_at(&path);
    update_sensors(&mut core, base_sensors()).unwrap();
    assert_eq!(read_settings_file(&path)["sensors"], base_sensors());
    let reloaded = core_at(&path);
    assert_eq!(snapshot_sensors(&reloaded), base_sensors());
    let _ = std::fs::remove_dir_all(root);
}

#[test]
fn snapshot_always_carries_the_sensors_object_even_when_default() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    assert_eq!(snapshot_sensors(&core), default_sensors_object());
    update_sensors(&mut core, base_sensors()).unwrap();
    assert_eq!(snapshot_sensors(&core), base_sensors());
}

#[test]
fn invalid_or_mistyped_sensors_in_file_load_as_default_and_keep_other_settings() {
    let mut invalid_wait = base_sensors();
    invalid_wait["absence_wait_s"] = json!(601);
    let mut unknown_field = base_sensors();
    unknown_field["extra"] = json!(true);
    let cases = [
        json!("not an object"),
        json!(null),
        unknown_field,
        invalid_wait,
    ];
    for (index, sensors) in cases.into_iter().enumerate() {
        let root = temp_root(&format!("mistyped-{index}"));
        let path = root.join("settings.json");
        std::fs::write(
            &path,
            serde_json::to_vec(
                &json!({"schema_version": 1, "locale": "pt-BR", "sensors": sensors}),
            )
            .unwrap(),
        )
        .unwrap();
        let core = core_at(&path);
        let settings = core.snapshot_value().unwrap()["settings"].clone();
        assert_eq!(settings["locale"], "pt-BR");
        assert_eq!(settings["sensors"], default_sensors_object());
        assert!(!root.join("settings.json.corrupt").exists());
        let _ = std::fs::remove_dir_all(root);
    }
}

#[test]
fn settings_file_without_sensors_loads_unchanged() {
    let root = temp_root("no-sensors-key");
    let path = root.join("settings.json");
    std::fs::write(
        &path,
        br#"{"schema_version":1,"locale":"pt-BR","presence_protection_enabled":true,"absence_action":"screensaver"}"#,
    )
    .unwrap();
    let core = core_at(&path);
    let settings = core.snapshot_value().unwrap()["settings"].clone();
    assert_eq!(settings["locale"], "pt-BR");
    assert_eq!(settings["presence_protection_enabled"], true);
    assert_eq!(settings["absence_action"], "screensaver");
    assert_eq!(settings["sensors"], default_sensors_object());
    assert!(!root.join("settings.json.corrupt").exists());
    let _ = std::fs::remove_dir_all(root);
}

#[test]
fn sensor_items_keep_the_camera_generation_but_presence_fields_change_it() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let before = send(
        &mut core,
        json!({"type": "update_settings", "settings": {"sensors": base_sensors()}}),
    );
    let generation = before["camera"]["generation"].as_u64().unwrap();

    let mut sensors = base_sensors();
    sensors["items"][0]["name"] = json!("Hall light");
    sensors["items"][1]["topic"] = json!("zigbee2mqtt/hall");
    sensors["brightness_enabled"] = json!(false);
    let after = send(
        &mut core,
        json!({"type": "update_settings", "settings": {"sensors": sensors.clone()}}),
    );
    assert_eq!(
        after["settings"]["sensors"]["items"][0]["name"],
        "Hall light"
    );
    assert_eq!(after["camera"]["generation"].as_u64(), Some(generation));

    sensors["presence_source"] = json!("camera_and_sensor");
    sensors["presence_sensor_id"] = json!("s-88c0");
    let changed = send(
        &mut core,
        json!({"type": "update_settings", "settings": {"sensors": sensors.clone()}}),
    );
    let changed_generation = changed["camera"]["generation"].as_u64().unwrap();
    assert!(changed_generation > generation);

    sensors["absence_wait_s"] = json!(10);
    let waited = send(
        &mut core,
        json!({"type": "update_settings", "settings": {"sensors": sensors}}),
    );
    assert!(waited["camera"]["generation"].as_u64().unwrap() > changed_generation);
}

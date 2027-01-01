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
        "server": {"enabled": false, "url": ""},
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
        "server": {"enabled": true, "url": "http://homeassistant.local:8123"},
        "items": [
            {"id": "s-1f3a", "name": "Office light", "kind": "numeric", "entity_id": "sensor.office_illuminance"},
            {"id": "s-88c0", "name": "Desk radar", "kind": "boolean", "entity_id": "binary_sensor.desk_occupancy"}
        ],
        "brightness_enabled": true,
        "monitors": {"display-1": {"sensor_id": "s-1f3a", "curves": {"s-1f3a": [{"value": 5.0, "brightness": 12.0}, {"value": 800.0, "brightness": 85.0}]}}},
        "presence_source": "camera",
        "presence_sensor_id": null,
        "absence_wait_s": 5
    })
}

fn numeric_item(id: &str) -> Value {
    json!({"id": id, "name": "Light", "kind": "numeric", "entity_id": "sensor.light"})
}

fn boolean_item(id: &str) -> Value {
    json!({"id": id, "name": "Radar", "kind": "boolean", "entity_id": "binary_sensor.radar"})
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

// Sixteen numeric items with the longest allowed entity IDs, and a curve of `points_per_curve`
// points for each of them on `monitor_count` monitors.
fn long_sensors(points_per_curve: usize, monitor_count: usize) -> Value {
    let long_entity = format!("sensor.{}", "a".repeat(248));
    let items: Vec<Value> = (0..16)
        .map(|i| {
            json!({
                "id": format!("n-{i:02}"),
                "name": "Light",
                "kind": "numeric",
                "entity_id": long_entity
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
fn server_url_must_be_in_the_normalized_form() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    for url in [
        "homeassistant.local:8123",
        " http://homeassistant.local:8123",
        "HTTP://homeassistant.local:8123",
        "http://homeassistant.local:8123/",
        "http://homeassistant.local:80",
        "https://homeassistant.local:443",
        "ws://homeassistant.local:8123",
        "http://homeassistant.local/api",
        "http://user@homeassistant.local:8123",
        "http://homeassistant.local:8123?x=1",
        "http://homeassistant.local:8123#top",
        "http://bad host",
    ] {
        let mut sensors = base_sensors();
        sensors["server"]["url"] = json!(url);
        assert_rejected(&mut core, sensors);
    }
    for url in [
        "http://192.168.1.10",
        "https://ha.example.com:8443",
        "http://[::1]:8123",
    ] {
        let mut sensors = base_sensors();
        sensors["server"]["url"] = json!(url);
        update_sensors(&mut core, sensors).unwrap();
    }
}

#[test]
fn server_url_is_required_when_the_server_is_enabled() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let mut sensors = base_sensors();
    sensors["server"]["url"] = json!("");
    assert_rejected(&mut core, sensors.clone());
    sensors["server"]["enabled"] = json!(false);
    update_sensors(&mut core, sensors).unwrap();
}

#[test]
fn server_and_brightness_flags_must_be_booleans() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let mut sensors = base_sensors();
    sensors["server"]["enabled"] = json!("yes");
    assert_rejected(&mut core, sensors);
    let mut sensors = base_sensors();
    sensors["brightness_enabled"] = json!("yes");
    assert_rejected(&mut core, sensors);
}

#[test]
fn the_token_and_the_removed_mqtt_fields_are_not_part_of_the_sensors_object() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    // The token lives in the credential store; the host, port, user name and TLS settings were MQTT's.
    for (key, value) in [
        ("password", json!("secret")),
        ("token", json!("secret")),
        ("host", json!("192.168.1.10")),
        ("port", json!(8123)),
        ("username", json!("telaviva")),
        ("tls", json!(false)),
    ] {
        let mut sensors = base_sensors();
        sensors["server"][key] = value;
        assert_rejected(&mut core, sensors);
    }
    for key in ["topic", "field", "availability_topic", "present", "absent"] {
        let mut item = numeric_item("s-1f3a");
        item[key] = json!("x");
        assert_rejected(&mut core, with_items(vec![item]));
    }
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
fn item_entity_id_is_domain_dot_object_in_lowercase_letters_digits_and_underscores() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    for entity_id in [
        "",
        "sensor",
        "sensor.",
        ".office",
        "Sensor.office",
        "sensor.Office",
        "sensor.office-light",
        "sensor.office light",
        "sensor.a.b",
        "sensor.office/lux",
        "sensor.café",
    ] {
        assert_rejected(&mut core, with_item_value("entity_id", json!(entity_id)));
    }
    // 255 bytes is the longest: "sensor." plus 248 characters.
    let too_long = format!("sensor.{}", "a".repeat(249));
    assert_rejected(&mut core, with_item_value("entity_id", json!(too_long)));
    let longest = format!("sensor.{}", "a".repeat(248));
    update_sensors(&mut core, with_item_value("entity_id", json!(longest))).unwrap();
}

#[test]
fn item_domain_must_match_its_kind() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    // Numeric: sensor, number, input_number. Boolean: binary_sensor, input_boolean, person,
    // device_tracker. Other domains are never allowed.
    for (kind, entity_id) in [
        ("numeric", "binary_sensor.desk"),
        ("numeric", "person.ana"),
        ("numeric", "device_tracker.phone"),
        ("boolean", "sensor.office_illuminance"),
        ("boolean", "number.setpoint"),
        ("numeric", "light.kitchen"),
        ("boolean", "switch.fan"),
        ("boolean", "climate.office"),
    ] {
        let mut item = numeric_item("s-1f3a");
        item["kind"] = json!(kind);
        item["entity_id"] = json!(entity_id);
        assert_rejected(&mut core, with_items(vec![item]));
    }
    for (kind, entity_id) in [
        ("numeric", "sensor.a"),
        ("numeric", "number.a"),
        ("numeric", "input_number.a"),
        ("boolean", "binary_sensor.a"),
        ("boolean", "input_boolean.a"),
        ("boolean", "person.a"),
        ("boolean", "device_tracker.a"),
    ] {
        let mut item = numeric_item("s-1f3a");
        item["kind"] = json!(kind);
        item["entity_id"] = json!(entity_id);
        update_sensors(&mut core, with_items(vec![item])).unwrap();
    }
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
    let sensors = long_sensors(27, 3);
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
fn sensor_errors_never_echo_the_address_entity_ids_or_names() {
    let mut core = Core::new(CoreOptions::default()).unwrap();
    let mut sensors = base_sensors();
    sensors["server"]["url"] = json!("http://secret-host name");
    let err = update_sensors(&mut core, sensors).unwrap_err();
    assert!(!err.contains("secret-host"), "{err}");

    // A type error from serde would echo the value, so the message is fixed instead.
    let mut sensors = base_sensors();
    sensors["items"] = json!("secret-entity/x");
    let err = update_sensors(&mut core, sensors).unwrap_err();
    assert!(!err.contains("secret-entity"), "{err}");

    let err = update_sensors(
        &mut core,
        with_item_value("name", json!("Secret Name\u{7}")),
    )
    .unwrap_err();
    assert!(!err.contains("Secret"), "{err}");

    let err = update_sensors(
        &mut core,
        with_item_value("entity_id", json!("sensor.secret-entity")),
    )
    .unwrap_err();
    assert!(!err.contains("secret"), "{err}");

    // An unknown field is refused without echoing its value, which here would be a token.
    let mut sensors = base_sensors();
    sensors["server"]["password"] = json!("secret-token");
    let err = update_sensors(&mut core, sensors).unwrap_err();
    assert!(!err.contains("secret-token"), "{err}");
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
fn an_mqtt_shaped_sensors_object_in_a_file_loads_as_the_default_and_other_settings_survive() {
    // The MQTT version was never published, but a settings file written by a development build may
    // still hold its object. That object loads as the default, and the other settings are kept.
    let mqtt_sensors = json!({
        "server": {"enabled": true, "host": "192.168.1.10", "port": 1883, "username": "telaviva", "tls": false},
        "items": [{"id": "s-1f3a", "name": "Office light", "kind": "numeric", "topic": "zigbee2mqtt/office",
                   "field": "/illuminance", "availability_topic": "zigbee2mqtt/office/availability"}],
        "brightness_enabled": true,
        "monitors": {"display-1": {"sensor_id": "s-1f3a", "curves": {"s-1f3a": [{"value": 5.0, "brightness": 12.0}, {"value": 800.0, "brightness": 85.0}]}}},
        "presence_source": "camera",
        "presence_sensor_id": null,
        "absence_wait_s": 5
    });
    let root = temp_root("mqtt-shaped");
    let path = root.join("settings.json");
    std::fs::write(
        &path,
        serde_json::to_vec(&json!({
            "schema_version": 1,
            "locale": "pt-BR",
            "presence_protection_enabled": true,
            "absence_action": "screensaver",
            "sensors": mqtt_sensors
        }))
        .unwrap(),
    )
    .unwrap();
    let core = core_at(&path);
    let settings = core.snapshot_value().unwrap()["settings"].clone();
    assert_eq!(settings["sensors"], default_sensors_object());
    assert_eq!(settings["locale"], "pt-BR");
    assert_eq!(settings["presence_protection_enabled"], true);
    assert_eq!(settings["absence_action"], "screensaver");
    assert!(!root.join("settings.json.corrupt").exists());
    let _ = std::fs::remove_dir_all(root);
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
    sensors["items"][1]["entity_id"] = json!("binary_sensor.hall");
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

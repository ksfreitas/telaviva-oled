//! Contract tests for the `sensor_state` and `sensor_tick` commands and the `sensors` key of the
//! snapshot, through the public `Core` API. The rules follow
//! specs/archived/home-assistant-sensors/contracts.md; the sensor_state rules are those of the
//! archived MQTT contracts, which the replacement keeps.

use serde_json::{json, Value};
use telaviva_core::{Core, CoreOptions};

// The connection error codes of the Home Assistant contract. The MQTT code `rejected` is gone.
const ERROR_CODES: [&str; 9] = [
    "unreachable",
    "host_not_found",
    "local_network_denied",
    "tls_untrusted",
    "tls_failed",
    "auth",
    "subscribe_denied",
    "protocol",
    "closed",
];

fn core() -> Core {
    Core::new(CoreOptions::default()).expect("a core without a settings file")
}

fn send(core: &mut Core, command: &Value) -> Result<(), String> {
    core.submit_json(&serde_json::to_vec(command).unwrap())
}

/// Configures the sensors. The Home Assistant server stays disabled.
fn configure(core: &mut Core, items: Vec<Value>) {
    send(
        core,
        &json!({"type": "update_settings", "settings": {"sensors": {"items": items}}}),
    )
    .expect("the items are valid");
}

fn sensors_of(core: &Core) -> Value {
    core.snapshot_value().unwrap()["sensors"].clone()
}

fn numeric(id: &str, name: &str, entity_id: &str) -> Value {
    json!({"id": id, "name": name, "kind": "numeric", "entity_id": entity_id})
}

fn boolean(id: &str) -> Value {
    json!({"id": id, "name": "Radar", "kind": "boolean", "entity_id": "binary_sensor.radar"})
}

fn reading(id: &str, status: &str, value: Value, live: bool, received_at_ms: Value) -> Value {
    json!({"id": id, "status": status, "value": value, "live": live,
           "received_at_ms": received_at_ms})
}

fn state(at_ms: u64, connection: &str, error: Value, values: Vec<Value>) -> Value {
    json!({"type": "sensor_state", "at_ms": at_ms, "connection": connection,
           "error": error, "values": values})
}

/// The `sensor_connection` lines that the core has logged since the last call.
fn connection_lines(core: &mut Core) -> Vec<String> {
    core.drain_diagnostics()
        .into_iter()
        .filter(|line| line.starts_with("sensor_connection"))
        .collect()
}

#[test]
fn before_any_state_the_snapshot_reports_a_disabled_connection_and_waiting_sensors() {
    let mut core = core();
    assert_eq!(
        sensors_of(&core),
        json!({"connection": "disabled", "error": null, "next_tick_in_ms": null, "values": []})
    );
    configure(
        &mut core,
        vec![
            numeric("s-1", "Office", "sensor.office_illuminance"),
            boolean("s-2"),
        ],
    );
    assert_eq!(
        sensors_of(&core),
        json!({
            "connection": "disabled", "error": null, "next_tick_in_ms": null,
            "values": [
                reading("s-1", "waiting", Value::Null, false, Value::Null),
                reading("s-2", "waiting", Value::Null, false, Value::Null),
            ]
        })
    );
    assert_eq!(core.snapshot_value().unwrap()["sensors"], sensors_of(&core));
}

#[test]
fn a_state_fills_the_configured_sensors_in_settings_order() {
    let mut core = core();
    configure(
        &mut core,
        vec![
            numeric("s-1", "Office", "sensor.office_illuminance"),
            boolean("s-2"),
            numeric("s-3", "Desk", "sensor.desk_illuminance"),
        ],
    );
    send(
        &mut core,
        &state(
            1_000,
            "connected",
            Value::Null,
            vec![
                reading("s-2", "ok", json!(true), true, json!(900)),
                reading("s-1", "ok", json!(142.0), false, json!(800)),
                // Not configured: ignored.
                reading("unknown", "ok", json!(1.0), true, json!(1)),
            ],
        ),
    )
    .unwrap();
    let sensors = sensors_of(&core);
    assert_eq!(sensors["connection"], "connected");
    assert_eq!(sensors["error"], Value::Null);
    // s-3 is not listed, so it counts as waiting.
    assert_eq!(
        sensors["values"],
        json!([
            reading("s-1", "ok", json!(142.0), false, json!(800)),
            reading("s-2", "ok", json!(true), true, json!(900)),
            reading("s-3", "waiting", Value::Null, false, Value::Null),
        ])
    );
}

#[test]
fn every_connection_error_code_is_accepted_and_reported() {
    let mut core = core();
    configure(
        &mut core,
        vec![numeric("s-1", "Office", "sensor.office_illuminance")],
    );
    for code in ERROR_CODES {
        send(
            &mut core,
            &state(1_000, "disconnected", json!(code), vec![]),
        )
        .unwrap_or_else(|error| panic!("{code} is rejected: {error}"));
        assert_eq!(sensors_of(&core)["error"], code);
    }
}

#[test]
fn a_state_may_list_up_to_32_values() {
    let mut core = core();
    let values: Vec<Value> = (0..32)
        .map(|n| {
            reading(
                &format!("x-{n}"),
                "waiting",
                Value::Null,
                false,
                Value::Null,
            )
        })
        .collect();
    send(&mut core, &state(1_000, "connected", Value::Null, values)).unwrap();
}

#[test]
fn a_rejected_command_changes_nothing() {
    let mut core = core();
    configure(
        &mut core,
        vec![numeric("s-1", "Office", "sensor.office_illuminance")],
    );
    send(
        &mut core,
        &state(
            1_000,
            "connected",
            Value::Null,
            vec![reading("s-1", "ok", json!(142.0), true, json!(900))],
        ),
    )
    .unwrap();
    connection_lines(&mut core);
    let sensors_before = sensors_of(&core);
    let revision_before = core.revision();

    let one_value = |value: Value| state(2_000, "disconnected", json!("closed"), vec![value]);
    let mut rejected = Vec::new();

    // Top level: unknown field, missing field, wrong types, unknown enum words, too many values,
    // duplicate ids.
    let mut extra = state(2_000, "disconnected", json!("closed"), vec![]);
    extra["note"] = json!("extra");
    rejected.push(extra);
    let mut missing = state(2_000, "disconnected", json!("closed"), vec![]);
    missing.as_object_mut().unwrap().remove("error");
    rejected.push(missing);
    rejected.push(
        json!({"type": "sensor_state", "at_ms": "2000", "connection": "disconnected",
                         "error": "closed", "values": []}),
    );
    rejected.push(
        json!({"type": "sensor_state", "at_ms": -1, "connection": "disconnected",
                         "error": "closed", "values": []}),
    );
    rejected.push(state(2_000, "online", Value::Null, vec![]));
    rejected.push(state(2_000, "disconnected", json!("timeout"), vec![]));
    // The MQTT code that the Home Assistant contract removed.
    rejected.push(state(2_000, "disconnected", json!("rejected"), vec![]));
    rejected.push(state(2_000, "disconnected", json!(1), vec![]));
    rejected.push(
        json!({"type": "sensor_state", "at_ms": 2000, "connection": "disconnected",
                         "error": "closed", "values": {}}),
    );
    rejected.push(state(
        2_000,
        "disconnected",
        json!("closed"),
        (0..33)
            .map(|n| {
                reading(
                    &format!("x-{n}"),
                    "waiting",
                    Value::Null,
                    false,
                    Value::Null,
                )
            })
            .collect(),
    ));
    rejected.push(state(
        2_000,
        "disconnected",
        json!("closed"),
        vec![
            reading("s-1", "offline", Value::Null, false, json!(1_500)),
            reading("s-1", "waiting", Value::Null, false, Value::Null),
        ],
    ));

    // Inside a value: unknown field, missing field, wrong types and combinations.
    let mut unknown = reading("s-1", "offline", Value::Null, false, json!(1_500));
    unknown["entity_id"] = json!("sensor.office_illuminance");
    rejected.push(one_value(unknown));
    let mut no_receipt = reading("s-1", "offline", Value::Null, false, json!(1_500));
    no_receipt.as_object_mut().unwrap().remove("received_at_ms");
    rejected.push(one_value(no_receipt));
    rejected.push(one_value(reading(
        "s-1",
        "ready",
        Value::Null,
        false,
        json!(1_500),
    )));
    rejected.push(one_value(reading(
        "s-1",
        "ok",
        Value::Null,
        true,
        json!(1_500),
    )));
    rejected.push(one_value(reading(
        "s-1",
        "waiting",
        json!(1.0),
        false,
        Value::Null,
    )));
    rejected.push(one_value(reading(
        "s-1",
        "ok",
        json!("142"),
        true,
        json!(1_500),
    )));
    rejected.push(one_value(
        json!({"id": "s-1", "status": "offline", "value": null,
                                   "live": "no", "received_at_ms": 1_500}),
    ));
    rejected.push(one_value(
        json!({"id": "s-1", "status": "offline", "value": null,
                                   "live": false, "received_at_ms": "1500"}),
    ));
    rejected.push(one_value(
        json!({"id": "s-1", "status": "offline", "value": null,
                                   "live": false, "received_at_ms": -1}),
    ));
    rejected.push(one_value(
        json!({"id": 7, "status": "offline", "value": null,
                                   "live": false, "received_at_ms": 1_500}),
    ));
    rejected.push(state(
        2_000,
        "disconnected",
        json!("closed"),
        vec![json!("s-1")],
    ));

    // sensor_tick: unknown field, missing field, wrong type.
    rejected.push(json!({"type": "sensor_tick", "at_ms": 3_000, "extra": 1}));
    rejected.push(json!({"type": "sensor_tick"}));
    rejected.push(json!({"type": "sensor_tick", "at_ms": "3000"}));

    for command in &rejected {
        assert!(send(&mut core, command).is_err(), "accepted: {command}");
    }
    assert_eq!(sensors_of(&core), sensors_before);
    assert_eq!(core.revision(), revision_before);
    assert!(connection_lines(&mut core).is_empty());
}

#[test]
fn a_clock_that_goes_backward_counts_as_equal_and_a_tick_changes_no_value() {
    let mut core = core();
    configure(
        &mut core,
        vec![numeric("s-1", "Office", "sensor.office_illuminance")],
    );
    let value = reading("s-1", "ok", json!(142.0), true, json!(4_900));
    send(
        &mut core,
        &state(5_000, "connected", Value::Null, vec![value.clone()]),
    )
    .unwrap();
    let before = sensors_of(&core);
    send(&mut core, &json!({"type": "sensor_tick", "at_ms": 6_000})).unwrap();
    send(&mut core, &json!({"type": "sensor_tick", "at_ms": 1_000})).unwrap();
    send(
        &mut core,
        &state(1_000, "connected", Value::Null, vec![value]),
    )
    .unwrap();
    assert_eq!(sensors_of(&core), before);
}

#[test]
fn connection_and_error_changes_are_logged_without_names_ids_entity_ids_or_values() {
    let mut core = core();
    configure(
        &mut core,
        vec![numeric("secret-id", "Secret name", "sensor.secret_entity")],
    );
    connection_lines(&mut core);
    send(
        &mut core,
        &state(
            1_000,
            "connecting",
            Value::Null,
            vec![reading(
                "secret-id",
                "waiting",
                Value::Null,
                false,
                Value::Null,
            )],
        ),
    )
    .unwrap();
    // Nothing that the log covers changes here.
    send(
        &mut core,
        &state(
            1_100,
            "connecting",
            Value::Null,
            vec![reading(
                "secret-id",
                "waiting",
                Value::Null,
                false,
                Value::Null,
            )],
        ),
    )
    .unwrap();
    send(
        &mut core,
        &state(
            1_200,
            "connected",
            Value::Null,
            vec![reading("secret-id", "ok", json!(142.5), true, json!(1_150))],
        ),
    )
    .unwrap();
    send(
        &mut core,
        &state(
            1_300,
            "connected",
            json!("subscribe_denied"),
            vec![reading(
                "secret-id",
                "invalid",
                Value::Null,
                false,
                json!(1_250),
            )],
        ),
    )
    .unwrap();
    let lines = connection_lines(&mut core);
    assert_eq!(
        lines,
        vec![
            "sensor_connection state=connecting error=none",
            "sensor_connection state=connected error=none",
            "sensor_connection state=connected error=subscribe_denied",
        ]
    );
    assert!(lines
        .iter()
        .all(|line| !line.contains("secret") && !line.contains("142")));
}

#[test]
fn update_settings_drops_the_value_of_a_removed_or_changed_sensor_and_keeps_a_renamed_one() {
    let mut core = core();
    configure(
        &mut core,
        vec![
            numeric("s-1", "Office", "sensor.office_illuminance"),
            numeric("s-2", "Desk", "sensor.desk_illuminance"),
        ],
    );
    send(
        &mut core,
        &state(
            1_000,
            "connected",
            Value::Null,
            vec![
                reading("s-1", "ok", json!(142.0), true, json!(900)),
                reading("s-2", "ok", json!(7.0), true, json!(950)),
            ],
        ),
    )
    .unwrap();

    // Unchanged items keep their values.
    configure(
        &mut core,
        vec![
            numeric("s-1", "Office", "sensor.office_illuminance"),
            numeric("s-2", "Desk", "sensor.desk_illuminance"),
        ],
    );
    assert_eq!(sensors_of(&core)["values"][1]["status"], "ok");

    // A new name keeps the value.
    configure(
        &mut core,
        vec![
            numeric("s-1", "Desk lamp", "sensor.office_illuminance"),
            numeric("s-2", "Desk", "sensor.desk_illuminance"),
        ],
    );
    assert_eq!(
        sensors_of(&core)["values"],
        json!([
            reading("s-1", "ok", json!(142.0), true, json!(900)),
            reading("s-2", "ok", json!(7.0), true, json!(950)),
        ])
    );

    // A new entity ID drops the value of that sensor only.
    configure(
        &mut core,
        vec![
            numeric("s-1", "Desk lamp", "sensor.office_illuminance"),
            numeric("s-2", "Desk", "sensor.desk_lux"),
        ],
    );
    assert_eq!(
        sensors_of(&core)["values"],
        json!([
            reading("s-1", "ok", json!(142.0), true, json!(900)),
            reading("s-2", "waiting", Value::Null, false, Value::Null),
        ])
    );

    // A removed sensor loses its value, so it is waiting when it comes back.
    configure(&mut core, vec![numeric("s-2", "Desk", "sensor.desk_lux")]);
    configure(
        &mut core,
        vec![
            numeric("s-1", "Desk lamp", "sensor.office_illuminance"),
            numeric("s-2", "Desk", "sensor.desk_lux"),
        ],
    );
    assert_eq!(
        sensors_of(&core)["values"],
        json!([
            reading("s-1", "waiting", Value::Null, false, Value::Null),
            reading("s-2", "waiting", Value::Null, false, Value::Null),
        ])
    );
}

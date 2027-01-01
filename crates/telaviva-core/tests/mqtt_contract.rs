//! Contract tests for the MQTT handle's C ABI: `tv_mqtt_create`, `tv_mqtt_step`,
//! `tv_mqtt_receive` and `tv_mqtt_destroy`. The result shapes follow
//! specs/archived/mqtt-sensor-sources/contracts.md.

use serde_json::{json, Value};
use std::ptr;
use telaviva_core::ffi::{self, TvBuffer, TvMqtt};
use telaviva_core::mqtt::{MAX_DATA_BYTES, MAX_EVENT_BYTES};

const HOST: &str = "broker.test";
const PASSWORD: &str = "pw-secret";
const CONNACK_ACCEPTED: [u8; 4] = [0x20, 0x02, 0x00, 0x00];
const PINGRESP: [u8; 2] = [0xD0, 0x00];

fn empty_buffer() -> TvBuffer {
    TvBuffer {
        data: ptr::null_mut(),
        len: 0,
    }
}

/// Copies a written buffer into a Vec and frees it, checking that the free zeroes it.
fn take(buffer: &mut TvBuffer) -> Vec<u8> {
    assert!(!buffer.data.is_null(), "a buffer was written");
    let bytes = unsafe { std::slice::from_raw_parts(buffer.data, buffer.len) }.to_vec();
    unsafe { ffi::tv_buffer_free(buffer) };
    assert!(buffer.data.is_null());
    assert_eq!(buffer.len, 0);
    bytes
}

fn create() -> *mut TvMqtt {
    let mut mqtt: *mut TvMqtt = ptr::null_mut();
    let status = unsafe { ffi::tv_mqtt_create(ffi::ABI_VERSION, &mut mqtt) };
    assert_eq!(status, ffi::TV_OK);
    assert!(!mqtt.is_null());
    mqtt
}

fn step(mqtt: *mut TvMqtt, event: &Value) -> Value {
    let bytes = serde_json::to_vec(event).unwrap();
    let mut buffer = empty_buffer();
    let status = unsafe { ffi::tv_mqtt_step(mqtt, bytes.as_ptr(), bytes.len(), &mut buffer) };
    assert_eq!(status, ffi::TV_OK, "event {event}");
    serde_json::from_slice(&take(&mut buffer)).expect("the result is JSON")
}

fn receive(mqtt: *mut TvMqtt, connection: u64, now_ms: u64, data: &[u8]) -> Value {
    let mut buffer = empty_buffer();
    let status = unsafe {
        ffi::tv_mqtt_receive(
            mqtt,
            connection,
            now_ms,
            data.as_ptr(),
            data.len(),
            &mut buffer,
        )
    };
    assert_eq!(status, ffi::TV_OK);
    serde_json::from_slice(&take(&mut buffer)).expect("the result is JSON")
}

fn destroy(mqtt: *mut TvMqtt) {
    unsafe { ffi::tv_mqtt_destroy(mqtt) };
}

fn server(enabled: bool, host: &str) -> Value {
    json!({"enabled": enabled, "host": host, "port": 1883, "username": "telaviva", "tls": false})
}

fn configure(now_ms: u64, server: Value) -> Value {
    json!({
        "type": "configure", "now_ms": now_ms, "server": server, "password": PASSWORD,
        "items": [{
            "id": "s-1", "name": "Office", "kind": "numeric", "topic": "zigbee/office",
            "field": "/illuminance", "availability_topic": "zigbee/office/availability"
        }]
    })
}

/// A PUBLISH packet at QoS 0 that the server sends.
fn publish(topic: &str, payload: &[u8]) -> Vec<u8> {
    let mut body = (topic.len() as u16).to_be_bytes().to_vec();
    body.extend_from_slice(topic.as_bytes());
    body.extend_from_slice(payload);
    assert!(body.len() < 128, "the test packet has a one-byte length");
    let mut packet = vec![0x30, body.len() as u8];
    packet.extend(body);
    packet
}

/// Every effect of the given type, in order.
fn effects_of_type(result: &Value, kind: &str) -> Vec<Value> {
    result["effects"]
        .as_array()
        .expect("effects is an array")
        .iter()
        .filter(|effect| effect["type"] == kind)
        .cloned()
        .collect()
}

#[test]
fn results_carry_effects_next_deadline_and_browse() {
    let mqtt = create();
    let result = step(mqtt, &configure(0, server(true, HOST)));
    assert_eq!(result["browse"], Value::Null);
    assert_eq!(result["next_deadline_ms"], 15_000);
    let open = &effects_of_type(&result, "open")[0];
    assert_eq!(open["host"], HOST);
    assert_eq!(open["port"], 1883);
    assert_eq!(open["tls"], false);
    let connection = open["connection"].as_u64().expect("a connection number");
    let state = &effects_of_type(&result, "submit_command")[0];
    let command: Value = serde_json::from_str(state["command_json"].as_str().unwrap()).unwrap();
    assert_eq!(command["type"], "sensor_state");
    assert_eq!(command["connection"], "connecting");

    let result = step(
        mqtt,
        &json!({"type": "opened", "now_ms": 0, "connection": connection}),
    );
    let send = &effects_of_type(&result, "send")[0];
    assert_eq!(send["connection"], connection);
    assert!(send["hex"].as_str().unwrap().starts_with("10"), "CONNECT");

    let result = step(mqtt, &json!({"type": "browse_list", "now_ms": 0}));
    assert_eq!(result["browse"]["state"], "disabled");
    assert_eq!(result["browse"]["error"], Value::Null);
    assert_eq!(result["browse"]["truncated"], false);
    assert_eq!(result["browse"]["topics"], json!([]));
    destroy(mqtt);
}

#[test]
fn null_and_invalid_arguments_are_rejected_without_writing() {
    unsafe {
        assert_eq!(
            ffi::tv_mqtt_create(ffi::ABI_VERSION, ptr::null_mut()),
            ffi::TV_INVALID_ARGUMENT
        );
        let mut mqtt: *mut TvMqtt = ptr::null_mut();
        assert_eq!(
            ffi::tv_mqtt_create(ffi::ABI_VERSION + 1, &mut mqtt),
            ffi::TV_ABI_MISMATCH
        );
        assert!(mqtt.is_null());

        let mqtt = create();
        let event = br#"{"type":"tick","now_ms":0}"#;
        let mut buffer = empty_buffer();
        assert_eq!(
            ffi::tv_mqtt_step(ptr::null_mut(), event.as_ptr(), event.len(), &mut buffer),
            ffi::TV_INVALID_ARGUMENT
        );
        assert_eq!(
            ffi::tv_mqtt_step(mqtt, event.as_ptr(), event.len(), ptr::null_mut()),
            ffi::TV_INVALID_ARGUMENT
        );
        assert_eq!(
            ffi::tv_mqtt_step(mqtt, ptr::null(), 1, &mut buffer),
            ffi::TV_INVALID_ARGUMENT
        );
        assert_eq!(
            ffi::tv_mqtt_receive(ptr::null_mut(), 1, 0, ptr::null(), 0, &mut buffer),
            ffi::TV_INVALID_ARGUMENT
        );
        assert_eq!(
            ffi::tv_mqtt_receive(mqtt, 1, 0, ptr::null(), 2, &mut buffer),
            ffi::TV_INVALID_ARGUMENT
        );
        let packet = PINGRESP;
        assert_eq!(
            ffi::tv_mqtt_receive(mqtt, 1, 0, packet.as_ptr(), packet.len(), ptr::null_mut()),
            ffi::TV_INVALID_ARGUMENT
        );
        assert!(buffer.data.is_null());
        assert_eq!(buffer.len, 0);
        ffi::tv_mqtt_destroy(mqtt);
        ffi::tv_mqtt_destroy(ptr::null_mut());
    }
}

#[test]
fn a_tls_server_opens_with_tls_true() {
    let mqtt = create();
    let mut tls_server = server(true, HOST);
    tls_server["tls"] = json!(true);
    let result = step(mqtt, &configure(0, tls_server));
    let open = &effects_of_type(&result, "open")[0];
    assert_eq!(open["host"], HOST);
    assert_eq!(open["tls"], true);
    destroy(mqtt);
}

#[test]
fn a_default_or_disabled_server_opens_nothing() {
    let mqtt = create();
    let result = step(
        mqtt,
        &json!({"type": "configure", "now_ms": 0, "server": {}, "password": "", "items": []}),
    );
    assert!(effects_of_type(&result, "open").is_empty());
    let result = step(mqtt, &configure(0, server(false, HOST)));
    assert!(effects_of_type(&result, "open").is_empty());
    destroy(mqtt);
}

#[test]
fn rejected_events_and_oversized_input_write_no_buffer() {
    let mqtt = create();
    // A sentinel proves that a failed call does not write to the out buffer.
    let mut sentinel = TvBuffer {
        data: 1usize as *mut u8,
        len: 42,
    };
    let oversized = vec![b' '; MAX_EVENT_BYTES + 1];
    let malformed = br#"{"type":"tick","now_ms":0"#;
    let unknown_field = br#"{"type":"tick","now_ms":0,"extra":1}"#;
    let long_password = serde_json::to_vec(&json!({
        "type": "browse_start", "now_ms": 0, "server": server(true, HOST),
        "password": "x".repeat(513)
    }))
    .unwrap();
    unsafe {
        for (event, status) in [
            (&oversized[..], ffi::TV_SIZE_LIMIT),
            (&malformed[..], ffi::TV_INVALID_ARGUMENT),
            (&unknown_field[..], ffi::TV_INVALID_ARGUMENT),
            (&long_password[..], ffi::TV_SIZE_LIMIT),
        ] {
            assert_eq!(
                ffi::tv_mqtt_step(mqtt, event.as_ptr(), event.len(), &mut sentinel),
                status
            );
            assert_eq!(sentinel.data, 1usize as *mut u8);
            assert_eq!(sentinel.len, 42);
        }
        let oversized_data = vec![0u8; MAX_DATA_BYTES + 1];
        assert_eq!(
            ffi::tv_mqtt_receive(
                mqtt,
                1,
                0,
                oversized_data.as_ptr(),
                oversized_data.len(),
                &mut sentinel
            ),
            ffi::TV_SIZE_LIMIT
        );
        assert_eq!(sentinel.data, 1usize as *mut u8);
        assert_eq!(sentinel.len, 42);
    }
    destroy(mqtt);
}

#[test]
fn a_full_run_sends_connect_subscribe_pings_and_disconnect_and_never_publish() {
    let mqtt = create();
    let mut results = Vec::new();
    let configured = step(mqtt, &configure(0, server(true, HOST)));
    let connection = effects_of_type(&configured, "open")[0]["connection"]
        .as_u64()
        .expect("a connection number");
    results.push(configured);
    results.push(step(
        mqtt,
        &json!({"type": "opened", "now_ms": 0, "connection": connection}),
    ));
    results.push(receive(mqtt, connection, 0, &CONNACK_ACCEPTED));
    results.push(receive(
        mqtt,
        connection,
        1_000,
        &publish("zigbee/office", br#"{"illuminance": 142}"#),
    ));
    results.push(step(mqtt, &json!({"type": "tick", "now_ms": 25_000})));
    results.push(receive(mqtt, connection, 26_000, &PINGRESP));
    results.push(step(mqtt, &json!({"type": "suspend", "now_ms": 30_000})));
    destroy(mqtt);

    let sent: Vec<String> = results
        .iter()
        .flat_map(|result| effects_of_type(result, "send"))
        .map(|effect| effect["hex"].as_str().unwrap().to_owned())
        .collect();
    assert!(sent.iter().any(|hex| hex.starts_with("10")), "CONNECT");
    assert!(sent.iter().any(|hex| hex.starts_with("82")), "SUBSCRIBE");
    assert!(sent.iter().any(|hex| hex == "c000"), "PINGREQ");
    assert!(sent.iter().any(|hex| hex == "e000"), "DISCONNECT");
    assert!(
        sent.iter().all(|hex| !hex.starts_with('3')),
        "no PUBLISH is ever sent: {sent:?}"
    );
}

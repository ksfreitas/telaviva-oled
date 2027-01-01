//! Contract tests for the Home Assistant handle's C ABI: `tv_ha_create`, `tv_ha_step`,
//! `tv_ha_receive` and `tv_ha_destroy`. The rules are in
//! specs/archived/home-assistant-sensors/contracts.md. The tests act as a shell does: they report
//! socket events, pass the time in and read back the effects. No socket and no clock are involved.

use serde_json::{json, Value};
use std::ptr;
use telaviva_core::ffi::{self, TvBuffer, TvHa};
use telaviva_core::ha::{MAX_DATA_BYTES, MAX_EVENT_BYTES};

const URL: &str = "http://ha.test:8123";
const WS: &str = "ws://ha.test:8123/api/websocket";
// Distinctive, so that a search for the token finds it wherever it is written.
const TOKEN: &str = "token-s3cret-value";
const WRONG_TOKEN: &str = "token-wrong-value";

// The limits of the contract, pinned as numbers and checked against the module's constants below.
const EVENT_LIMIT: usize = 64 * 1024;
const MESSAGE_LIMIT: usize = 16 * 1024 * 1024;
const TOKEN_LIMIT: usize = 2048;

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

fn parse(text: &str) -> Value {
    serde_json::from_str(text).expect("the text is JSON")
}

fn create() -> *mut TvHa {
    let mut ha: *mut TvHa = ptr::null_mut();
    let status = unsafe { ffi::tv_ha_create(ffi::ABI_VERSION, &mut ha) };
    assert_eq!(status, ffi::TV_OK);
    assert!(!ha.is_null());
    ha
}

fn destroy(ha: *mut TvHa) {
    unsafe { ffi::tv_ha_destroy(ha) };
}

/// Applies one event. The call must succeed.
fn step(ha: *mut TvHa, event: &Value) -> Value {
    let bytes = serde_json::to_vec(event).unwrap();
    let mut buffer = empty_buffer();
    let status = unsafe { ffi::tv_ha_step(ha, bytes.as_ptr(), bytes.len(), &mut buffer) };
    assert_eq!(status, ffi::TV_OK, "event {event}");
    parse(&String::from_utf8(take(&mut buffer)).unwrap())
}

/// The status of one event. A call that succeeds returns its buffer, which is freed here; a call
/// that is refused must leave the buffer unwritten.
fn step_status(ha: *mut TvHa, event: &Value) -> i32 {
    let bytes = serde_json::to_vec(event).unwrap();
    let mut buffer = empty_buffer();
    let status = unsafe { ffi::tv_ha_step(ha, bytes.as_ptr(), bytes.len(), &mut buffer) };
    if status == ffi::TV_OK {
        take(&mut buffer);
    } else {
        assert!(buffer.data.is_null(), "a refused event writes no buffer");
    }
    status
}

/// Feeds one WebSocket text message received on a connection. The call must succeed.
fn receive(ha: *mut TvHa, connection: u64, now_ms: u64, message: &Value) -> Value {
    let data = message.to_string();
    let mut buffer = empty_buffer();
    let status = unsafe {
        ffi::tv_ha_receive(
            ha,
            connection,
            now_ms,
            data.as_ptr(),
            data.len(),
            &mut buffer,
        )
    };
    assert_eq!(status, ffi::TV_OK, "message {message}");
    parse(&String::from_utf8(take(&mut buffer)).unwrap())
}

fn effects_of(out: &Value) -> Vec<Value> {
    out["effects"]
        .as_array()
        .expect("effects is an array")
        .clone()
}

fn of_type(out: &Value, kind: &str) -> Vec<Value> {
    effects_of(out)
        .into_iter()
        .filter(|effect| effect["type"] == kind)
        .collect()
}

fn opens(out: &Value) -> Vec<u64> {
    of_type(out, "open")
        .iter()
        .map(|effect| effect["connection"].as_u64().expect("a connection number"))
        .collect()
}

fn closes(out: &Value) -> Vec<u64> {
    of_type(out, "close")
        .iter()
        .map(|effect| effect["connection"].as_u64().expect("a connection number"))
        .collect()
}

/// The parsed text of every message that the result sends, in order.
fn sent(out: &Value) -> Vec<Value> {
    of_type(out, "send")
        .iter()
        .map(|effect| parse(effect["text"].as_str().expect("a send has text")))
        .collect()
}

fn sent_types(out: &Value) -> Vec<String> {
    sent(out)
        .iter()
        .map(|message| message["type"].as_str().unwrap_or_default().to_owned())
        .collect()
}

fn deadline(out: &Value) -> Option<u64> {
    out["next_deadline_ms"].as_u64()
}

/// The sensor_state that the result submitted, if it submitted one.
fn last_state(out: &Value) -> Option<Value> {
    of_type(out, "submit_command").last().map(|effect| {
        parse(
            effect["command_json"]
                .as_str()
                .expect("a command has command_json"),
        )
    })
}

/// The reading of one sensor in the sensor_state that the result submitted.
fn reading(out: &Value, id: &str) -> Value {
    last_state(out).map_or(Value::Null, |state| {
        state["values"]
            .as_array()
            .expect("values is an array")
            .iter()
            .find(|value| value["id"] == id)
            .cloned()
            .unwrap_or(Value::Null)
    })
}

/// The result as text, without the auth message. That message is the one place the token may be.
fn text_without_auth(out: &Value) -> String {
    let mut copy = out.clone();
    if let Some(items) = copy["effects"].as_array_mut() {
        items.retain(|effect| {
            !(effect["type"] == "send"
                && parse(effect["text"].as_str().unwrap_or_default())["type"] == "auth")
        });
    }
    copy.to_string()
}

fn sensor(id: &str, name: &str, kind: &str, entity_id: &str) -> Value {
    json!({"id": id, "name": name, "kind": kind, "entity_id": entity_id})
}

fn lux() -> Vec<Value> {
    vec![sensor(
        "s-1",
        "Office light",
        "numeric",
        "sensor.office_illuminance",
    )]
}

fn configure(now_ms: u64, url: &str, token: &str, items: &[Value]) -> Value {
    json!({"type": "configure", "now_ms": now_ms,
           "server": {"enabled": true, "url": url}, "token": token, "items": items})
}

fn browse_start(now_ms: u64, url: &str, token: &str) -> Value {
    json!({"type": "browse_start", "now_ms": now_ms, "url": url, "token": token})
}

fn tick(now_ms: u64) -> Value {
    json!({"type": "tick", "now_ms": now_ms})
}

fn opened(now_ms: u64, connection: u64) -> Value {
    json!({"type": "opened", "now_ms": now_ms, "connection": connection})
}

fn closed(now_ms: u64, connection: u64, error: Option<&str>) -> Value {
    json!({"type": "closed", "now_ms": now_ms, "connection": connection, "error": error})
}

fn auth_required() -> Value {
    json!({"type": "auth_required", "ha_version": "2027.1.0"})
}

fn auth_ok() -> Value {
    json!({"type": "auth_ok", "ha_version": "2027.1.0"})
}

fn auth_invalid() -> Value {
    json!({"type": "auth_invalid", "message": "Invalid access token"})
}

fn result_ok(id: u64, result: Value) -> Value {
    json!({"id": id, "type": "result", "success": true, "result": result})
}

/// A subscription event message, as the server sends it for the subscription with ID `id`.
fn event(id: u64, payload: Value) -> Value {
    json!({"id": id, "type": "event", "event": payload})
}

/// Configures the main session and answers its open request. Returns the connection number.
fn open_main(ha: *mut TvHa, now_ms: u64, items: &[Value]) -> u64 {
    let out = step(ha, &configure(now_ms, URL, TOKEN, items));
    let connection = opens(&out)[0];
    step(ha, &opened(now_ms, connection));
    connection
}

/// Opens the main session and completes its handshake and, with items, its subscription.
fn connect_main(ha: *mut TvHa, now_ms: u64, items: &[Value]) -> u64 {
    let connection = open_main(ha, now_ms, items);
    receive(ha, connection, now_ms, &auth_required());
    receive(ha, connection, now_ms, &auth_ok());
    if !items.is_empty() {
        receive(ha, connection, now_ms, &result_ok(1, Value::Null));
    }
    connection
}

/// Runs one browse session to its end with the given get_states answer, and returns its list.
fn browse_with(ha: *mut TvHa, states: Value) -> Value {
    let test = opens(&step(ha, &browse_start(0, URL, TOKEN)))[0];
    step(ha, &opened(0, test));
    receive(ha, test, 0, &auth_required());
    receive(ha, test, 0, &auth_ok());
    let out = receive(ha, test, 10, &result_ok(1, states));
    assert_eq!(closes(&out), vec![test]);
    step(ha, &json!({"type": "browse_list", "now_ms": 20}))["browse"].clone()
}

fn entities(browse: &Value) -> Vec<Value> {
    browse["entities"].as_array().cloned().unwrap_or_default()
}

/// The wait after each of `failures` failures with the same code, in milliseconds.
fn waits_after(code: &str, failures: usize) -> Vec<u64> {
    let ha = create();
    let mut connection = open_main(ha, 0, &lux());
    let mut now = 0;
    let mut waits = Vec::new();
    for _ in 0..failures {
        let out = step(ha, &closed(now, connection, Some(code)));
        let due = deadline(&out).expect("a retry is pending");
        waits.push(due - now);
        now = due;
        connection = opens(&step(ha, &tick(now)))[0];
        step(ha, &opened(now, connection));
    }
    destroy(ha);
    waits
}

#[test]
fn abi_mismatch_and_null_arguments_are_refused_without_writing() {
    unsafe {
        let mut ha: *mut TvHa = ptr::null_mut();
        assert_eq!(
            ffi::tv_ha_create(ffi::ABI_VERSION + 1, &mut ha),
            ffi::TV_ABI_MISMATCH
        );
        assert!(ha.is_null());
        assert_eq!(
            ffi::tv_ha_create(ffi::ABI_VERSION, ptr::null_mut()),
            ffi::TV_INVALID_ARGUMENT
        );
    }
    let ha = create();
    let event = br#"{"type":"tick","now_ms":0}"#;
    let mut sentinel = TvBuffer {
        data: 1usize as *mut u8,
        len: 42,
    };
    unsafe {
        assert_eq!(
            ffi::tv_ha_step(ptr::null_mut(), event.as_ptr(), event.len(), &mut sentinel),
            ffi::TV_INVALID_ARGUMENT
        );
        assert_eq!(
            ffi::tv_ha_step(ha, event.as_ptr(), event.len(), ptr::null_mut()),
            ffi::TV_INVALID_ARGUMENT
        );
        assert_eq!(
            ffi::tv_ha_step(ha, ptr::null(), 1, &mut sentinel),
            ffi::TV_INVALID_ARGUMENT
        );
        assert_eq!(
            ffi::tv_ha_receive(ptr::null_mut(), 1, 0, ptr::null(), 0, &mut sentinel),
            ffi::TV_INVALID_ARGUMENT
        );
        assert_eq!(
            ffi::tv_ha_receive(ha, 1, 0, ptr::null(), 2, &mut sentinel),
            ffi::TV_INVALID_ARGUMENT
        );
        assert_eq!(
            ffi::tv_ha_receive(ha, 1, 0, b" ".as_ptr(), 1, ptr::null_mut()),
            ffi::TV_INVALID_ARGUMENT
        );
    }
    assert_eq!(sentinel.data, 1usize as *mut u8);
    assert_eq!(sentinel.len, 42);
    destroy(ha);
    destroy(ptr::null_mut());
}

#[test]
fn oversized_events_and_tokens_are_size_limited_and_write_nothing() {
    assert_eq!(MAX_EVENT_BYTES, EVENT_LIMIT);
    assert_eq!(MAX_DATA_BYTES, MESSAGE_LIMIT);
    let ha = create();
    let mut sentinel = TvBuffer {
        data: 1usize as *mut u8,
        len: 42,
    };
    let oversized = vec![b' '; EVENT_LIMIT + 1];
    let malformed = br#"{"type":"tick","now_ms":0"#;
    let long_token = configure(0, URL, &"x".repeat(TOKEN_LIMIT + 1), &lux()).to_string();
    unsafe {
        for (event, status) in [
            (&oversized[..], ffi::TV_SIZE_LIMIT),
            (&malformed[..], ffi::TV_INVALID_ARGUMENT),
            (long_token.as_bytes(), ffi::TV_SIZE_LIMIT),
        ] {
            assert_eq!(
                ffi::tv_ha_step(ha, event.as_ptr(), event.len(), &mut sentinel),
                status
            );
            assert_eq!(sentinel.data, 1usize as *mut u8);
            assert_eq!(sentinel.len, 42);
        }
    }
    // The longest token is accepted.
    let longest = configure(0, URL, &"x".repeat(TOKEN_LIMIT), &[]);
    assert_eq!(step_status(ha, &longest), ffi::TV_OK);
    destroy(ha);
}

#[test]
fn normalize_url_follows_the_address_rules_of_the_contract() {
    let ha = create();
    let cases: [(&str, Option<&str>); 23] = [
        (
            "homeassistant.local",
            Some("http://homeassistant.local:8123"),
        ),
        (
            " HTTP://HomeAssistant.Local:8123/ ",
            Some("http://homeassistant.local:8123"),
        ),
        ("http://host", Some("http://host")),
        ("https://host", Some("https://host")),
        ("https://host:443", Some("https://host")),
        ("http://host:80", Some("http://host")),
        ("host:80", Some("http://host")),
        ("https://host:80", Some("https://host:80")),
        ("[::1]", Some("http://[::1]:8123")),
        ("http://[0:0:0:0:0:0:0:1]:8123", Some("http://[::1]:8123")),
        ("ws://host", None),
        ("wss://host", None),
        ("ftp://host", None),
        ("http://host/path", None),
        ("http://host?x=1", None),
        ("http://host#top", None),
        ("http://user@host", None),
        ("http://host:0", None),
        ("http://host:65536", None),
        ("::1", None),
        ("", None),
        ("/", None),
        ("http://host//", None),
    ];
    for (text, expected) in cases {
        let out = step(
            ha,
            &json!({"type": "normalize_url", "now_ms": 0, "text": text}),
        );
        assert_eq!(out["url"].as_str(), expected, "{text:?}");
    }
    // A browse test takes only an address that is already normalized.
    for url in ["http://host/", "HTTP://host", "host"] {
        assert_eq!(
            step_status(ha, &browse_start(0, url, TOKEN)),
            ffi::TV_INVALID_ARGUMENT,
            "{url}"
        );
    }
    destroy(ha);
}

#[test]
fn a_disabled_server_opens_nothing() {
    let ha = create();
    let out = step(
        ha,
        &json!({"type": "configure", "now_ms": 0,
                "server": {"enabled": false, "url": URL}, "token": TOKEN, "items": lux()}),
    );
    assert!(opens(&out).is_empty());
    assert_eq!(last_state(&out).expect("a state")["connection"], "disabled");
    assert!(closes(&step(ha, &tick(1_000))).is_empty());
    destroy(ha);
}

#[test]
fn configure_opens_the_websocket_and_subscribes_to_exactly_the_chosen_entities() {
    let ha = create();
    let items = vec![
        sensor(
            "s-1",
            "Office light",
            "numeric",
            "sensor.office_illuminance",
        ),
        sensor(
            "s-2",
            "Desk radar",
            "boolean",
            "binary_sensor.desk_occupancy",
        ),
        sensor("s-3", "Ana", "boolean", "person.ana"),
        sensor(
            "s-4",
            "Office again",
            "numeric",
            "sensor.office_illuminance",
        ),
    ];
    let out = step(ha, &configure(0, URL, TOKEN, &items));
    let connection = opens(&out)[0];
    assert_eq!(of_type(&out, "open")[0]["url"], WS);
    assert_eq!(
        last_state(&out).expect("a state")["connection"],
        "connecting"
    );

    let out = step(ha, &opened(0, connection));
    assert!(sent(&out).is_empty(), "the server speaks first");

    let out = receive(ha, connection, 0, &auth_required());
    assert_eq!(
        sent(&out),
        vec![json!({"type": "auth", "access_token": TOKEN})]
    );

    let out = receive(ha, connection, 0, &auth_ok());
    assert_eq!(
        sent(&out),
        vec![
            json!({"id": 1, "type": "subscribe_entities", "entity_ids": [
                "binary_sensor.desk_occupancy", "person.ana", "sensor.office_illuminance"
            ]})
        ]
    );
    assert_eq!(
        last_state(&out).expect("a state")["connection"],
        "connected"
    );
    destroy(ha);
}

#[test]
fn without_items_the_session_never_subscribes() {
    let ha = create();
    let connection = open_main(ha, 0, &[]);
    let mut types = sent_types(&receive(ha, connection, 0, &auth_required()));
    let out = receive(ha, connection, 0, &auth_ok());
    types.extend(sent_types(&out));
    assert_eq!(types, vec!["auth"]);
    assert_eq!(
        last_state(&out).expect("a state")["connection"],
        "connected"
    );
    destroy(ha);
}

#[test]
fn only_auth_subscribe_get_states_and_ping_are_ever_sent() {
    let ha = create();
    let mut outputs = Vec::new();
    let items = vec![
        sensor(
            "s-1",
            "Office light",
            "numeric",
            "sensor.office_illuminance",
        ),
        sensor("s-2", "Ana", "boolean", "person.ana"),
    ];
    let main = open_main(ha, 0, &items);
    outputs.push(receive(ha, main, 0, &auth_required()));
    outputs.push(receive(ha, main, 0, &auth_ok()));
    outputs.push(receive(ha, main, 0, &result_ok(1, Value::Null)));
    outputs.push(receive(
        ha,
        main,
        1_000,
        &event(
            1,
            json!({"a": {"sensor.office_illuminance": {"s": "142"}, "person.ana": {"s": "home"}},
                   "c": {}, "r": []}),
        ),
    ));
    // The event at 1 s moved the keep-alive to 31 s.
    outputs.push(step(ha, &tick(31_000)));
    outputs.push(receive(ha, main, 31_500, &json!({"id": 2, "type": "pong"})));
    outputs.push(step(ha, &browse_start(32_000, URL, TOKEN)));
    let test = opens(outputs.last().expect("a result"))[0];
    outputs.push(step(ha, &opened(32_000, test)));
    outputs.push(receive(ha, test, 32_000, &auth_required()));
    outputs.push(receive(ha, test, 32_000, &auth_ok()));
    outputs.push(receive(
        ha,
        test,
        32_100,
        &result_ok(
            1,
            json!([{"entity_id": "sensor.office_illuminance", "state": "142",
                    "attributes": {"unit_of_measurement": "lx"}}]),
        ),
    ));
    outputs.push(step(ha, &json!({"type": "suspend", "now_ms": 33_000})));
    outputs.push(step(ha, &json!({"type": "resume", "now_ms": 34_000})));
    let again = opens(outputs.last().expect("a result"))[0];
    outputs.push(step(ha, &opened(34_000, again)));
    outputs.push(receive(ha, again, 34_000, &auth_required()));
    outputs.push(receive(ha, again, 34_000, &auth_ok()));
    outputs.push(receive(ha, again, 34_000, &result_ok(1, Value::Null)));

    let types: Vec<String> = outputs.iter().flat_map(sent_types).collect();
    for kind in ["auth", "subscribe_entities", "get_states", "ping"] {
        assert!(types.iter().any(|sent| sent == kind), "{kind} is sent");
    }
    for kind in &types {
        assert!(
            ["auth", "subscribe_entities", "get_states", "ping"].contains(&kind.as_str()),
            "{kind} is never sent"
        );
    }
    for out in &outputs {
        for message in sent(out) {
            assert!(!message.to_string().contains("call_service"));
        }
    }
    destroy(ha);
}

#[test]
fn a_snapshot_is_not_live_and_a_later_change_is_live() {
    let ha = create();
    let items = vec![
        sensor(
            "s-1",
            "Office light",
            "numeric",
            "sensor.office_illuminance",
        ),
        sensor(
            "s-2",
            "Desk radar",
            "boolean",
            "binary_sensor.desk_occupancy",
        ),
    ];
    let main = connect_main(ha, 0, &items);
    let out = receive(
        ha,
        main,
        1_000,
        &event(
            1,
            json!({"a": {"sensor.office_illuminance": {"s": "142", "a": {}},
                         "binary_sensor.desk_occupancy": {"s": "on", "a": {}}},
                   "c": {}, "r": []}),
        ),
    );
    let office = reading(&out, "s-1");
    assert_eq!(office["status"], "ok");
    assert_eq!(office["value"], 142.0);
    assert_eq!(office["live"], false);
    assert_eq!(office["received_at_ms"], 1_000);
    let desk = reading(&out, "s-2");
    assert_eq!(desk["value"], true);
    assert_eq!(desk["live"], false);

    let out = receive(
        ha,
        main,
        2_000,
        &event(
            1,
            json!({"c": {"sensor.office_illuminance": {"+": {"s": "150"}},
                         "binary_sensor.desk_occupancy": {"+": {"s": "off"}}}}),
        ),
    );
    let office = reading(&out, "s-1");
    assert_eq!(office["value"], 150.0);
    assert_eq!(office["live"], true);
    assert_eq!(office["received_at_ms"], 2_000);
    let desk = reading(&out, "s-2");
    assert_eq!(desk["value"], false);
    assert_eq!(desk["live"], true);

    // The same state again is not a change: the entity is not live, and its time moves.
    let out = receive(
        ha,
        main,
        3_000,
        &event(
            1,
            json!({"c": {"sensor.office_illuminance": {"+": {"s": "150"}},
                         "binary_sensor.desk_occupancy": {"+": {"s": "off"}}}}),
        ),
    );
    assert_eq!(reading(&out, "s-1")["live"], false);
    assert_eq!(reading(&out, "s-1")["received_at_ms"], 3_000);
    assert_eq!(reading(&out, "s-2")["live"], false);
    destroy(ha);
}

#[test]
fn unavailable_unknown_missing_and_removed_states_have_the_contract_status() {
    let ha = create();
    let items = vec![
        sensor(
            "s-1",
            "Office light",
            "numeric",
            "sensor.office_illuminance",
        ),
        sensor("s-2", "Hall lux", "numeric", "sensor.hall_lux"),
        sensor("s-3", "Missing", "numeric", "sensor.missing_lux"),
        sensor(
            "s-4",
            "Desk radar",
            "boolean",
            "binary_sensor.desk_occupancy",
        ),
    ];
    let main = connect_main(ha, 0, &items);
    // The first event lists three entities; sensor.missing_lux is not listed at all.
    let out = receive(
        ha,
        main,
        1_000,
        &event(
            1,
            json!({"a": {"sensor.office_illuminance": {"s": "142"},
                         "sensor.hall_lux": {"s": "5"},
                         "binary_sensor.desk_occupancy": {"s": "on"}},
                   "c": {}, "r": []}),
        ),
    );
    assert_eq!(reading(&out, "s-2")["status"], "ok");
    assert_eq!(reading(&out, "s-3")["status"], "offline");
    assert_eq!(reading(&out, "s-3")["received_at_ms"], Value::Null);

    let out = receive(
        ha,
        main,
        2_000,
        &event(
            1,
            json!({"c": {"sensor.office_illuminance": {"+": {"s": "unavailable"}}}}),
        ),
    );
    assert_eq!(reading(&out, "s-1")["status"], "offline");
    assert_eq!(reading(&out, "s-1")["value"], Value::Null);

    let out = receive(
        ha,
        main,
        3_000,
        &event(
            1,
            json!({"c": {"sensor.office_illuminance": {"+": {"s": "unknown"}}}}),
        ),
    );
    assert_eq!(reading(&out, "s-1")["status"], "waiting");

    let out = receive(
        ha,
        main,
        4_000,
        &event(
            1,
            json!({"c": {"binary_sensor.desk_occupancy": {"+": {"s": "unknown"}}}}),
        ),
    );
    assert_eq!(reading(&out, "s-4")["status"], "waiting");

    // An entity that the server removes is offline.
    let out = receive(
        ha,
        main,
        5_000,
        &event(1, json!({"r": ["sensor.hall_lux"]})),
    );
    assert_eq!(reading(&out, "s-2")["status"], "offline");
    assert_eq!(reading(&out, "s-2")["value"], Value::Null);
    destroy(ha);
}

#[test]
fn a_person_or_tracker_is_present_only_at_home() {
    let ha = create();
    let items = vec![
        sensor("s-1", "Ana", "boolean", "person.ana"),
        sensor("s-2", "Phone", "boolean", "device_tracker.phone"),
    ];
    let main = connect_main(ha, 0, &items);
    let out = receive(
        ha,
        main,
        1_000,
        &event(
            1,
            json!({"a": {"person.ana": {"s": "not_home"},
                         "device_tracker.phone": {"s": "home"}},
                   "c": {}, "r": []}),
        ),
    );
    assert_eq!(reading(&out, "s-1")["value"], false);
    assert_eq!(reading(&out, "s-2")["value"], true);

    // Each change flips the value, so each one is reported at once.
    let mut now = 1_000;
    let changes = [
        ("person.ana", "home", true),
        ("person.ana", "zone", false),
        ("person.ana", "home", true),
        ("person.ana", "not_home", false),
        ("device_tracker.phone", "not_home", false),
        ("device_tracker.phone", "home", true),
        ("device_tracker.phone", "zone", false),
    ];
    for (entity, text, expected) in changes {
        now += 1_000;
        let out = receive(
            ha,
            main,
            now,
            &event(1, json!({"c": {entity: {"+": {"s": text}}}})),
        );
        let id = if entity.starts_with("person") {
            "s-1"
        } else {
            "s-2"
        };
        assert_eq!(reading(&out, id)["status"], "ok", "{entity} = {text}");
        assert_eq!(reading(&out, id)["value"], expected, "{entity} = {text}");
    }
    destroy(ha);
}

#[test]
fn a_refused_token_never_retries_and_a_successful_browse_test_lifts_the_refusal() {
    let ha = create();
    let main = open_main(ha, 0, &lux());
    receive(ha, main, 0, &auth_required());
    let out = receive(ha, main, 0, &auth_invalid());
    assert_eq!(closes(&out), vec![main]);
    assert_eq!(last_state(&out).expect("a state")["error"], "auth");
    assert_eq!(deadline(&out), None);

    // No retry by time or by resume.
    assert!(opens(&step(ha, &tick(600_000))).is_empty());
    assert!(opens(&step(ha, &json!({"type": "resume", "now_ms": 600_001}))).is_empty());

    // A test that the server refuses changes nothing for the main session.
    let test = opens(&step(ha, &browse_start(600_100, URL, WRONG_TOKEN)))[0];
    step(ha, &opened(600_100, test));
    receive(ha, test, 600_100, &auth_required());
    let out = receive(ha, test, 600_100, &auth_invalid());
    assert!(opens(&out).is_empty());
    assert!(opens(&step(ha, &tick(900_000))).is_empty());

    // A test that the server accepts, with the same address and token, lifts the refusal.
    let test = opens(&step(ha, &browse_start(900_001, URL, TOKEN)))[0];
    step(ha, &opened(900_001, test));
    receive(ha, test, 900_001, &auth_required());
    let out = receive(ha, test, 900_001, &auth_ok());
    assert_eq!(opens(&out).len(), 1, "the main session connects again");
    assert_ne!(opens(&out)[0], test);
    destroy(ha);
}

#[test]
fn a_refused_subscription_closes_and_waits_five_minutes() {
    let ha = create();
    let main = open_main(ha, 0, &lux());
    receive(ha, main, 0, &auth_required());
    receive(ha, main, 0, &auth_ok());
    let out = receive(
        ha,
        main,
        0,
        &json!({"id": 1, "type": "result", "success": false,
                "error": {"code": "unauthorized", "message": "no access"}}),
    );
    assert_eq!(closes(&out), vec![main]);
    assert_eq!(
        last_state(&out).expect("a state")["error"],
        "subscribe_denied"
    );
    assert_eq!(deadline(&out), Some(300_000));
    destroy(ha);
}

#[test]
fn keep_alive_pings_after_30_seconds_and_a_missed_pong_closes_10_seconds_later() {
    let ha = create();
    let main = connect_main(ha, 0, &lux());
    let out = step(ha, &tick(29_999));
    assert!(sent(&out).is_empty());
    assert_eq!(deadline(&out), Some(30_000));

    let out = step(ha, &tick(30_000));
    assert_eq!(sent(&out), vec![json!({"id": 2, "type": "ping"})]);
    assert_eq!(deadline(&out), Some(40_000));

    assert!(closes(&step(ha, &tick(39_999))).is_empty());
    let out = step(ha, &tick(40_000));
    assert_eq!(closes(&out), vec![main]);
    assert_eq!(last_state(&out).expect("a state")["error"], "closed");
    // The first retry waits one second.
    assert_eq!(deadline(&out), Some(41_000));
    destroy(ha);
}

#[test]
fn an_answered_ping_keeps_the_connection_open() {
    let ha = create();
    let main = connect_main(ha, 0, &lux());
    step(ha, &tick(30_000));
    let out = receive(ha, main, 30_500, &json!({"id": 2, "type": "pong"}));
    assert!(closes(&out).is_empty());
    assert_eq!(deadline(&out), Some(60_500));
    assert!(closes(&step(ha, &tick(40_000))).is_empty());
    assert_eq!(
        sent(&step(ha, &tick(60_500))),
        vec![json!({"id": 3, "type": "ping"})]
    );
    destroy(ha);
}

#[test]
fn a_socket_not_open_in_15_seconds_and_a_handshake_without_auth_ok_in_10_seconds_are_closed() {
    let ha = create();
    let out = step(ha, &configure(0, URL, TOKEN, &lux()));
    let connection = opens(&out)[0];
    assert_eq!(deadline(&out), Some(15_000));
    assert!(closes(&step(ha, &tick(14_999))).is_empty());
    let out = step(ha, &tick(15_000));
    assert_eq!(closes(&out), vec![connection]);
    assert_eq!(last_state(&out).expect("a state")["error"], "unreachable");

    // The socket opens, but the server never sends auth_ok.
    let out = step(ha, &configure(20_000, URL, "other-token", &lux()));
    let second = opens(&out)[0];
    let out = step(ha, &opened(20_000, second));
    assert_eq!(deadline(&out), Some(30_000));
    assert!(closes(&step(ha, &tick(29_999))).is_empty());
    let out = step(ha, &tick(30_000));
    assert_eq!(closes(&out), vec![second]);
    assert_eq!(last_state(&out).expect("a state")["error"], "closed");
    destroy(ha);
}

#[test]
fn retries_wait_1_2_5_10_20_then_30_seconds_and_the_tls_and_transport_codes_have_their_waits() {
    assert_eq!(
        waits_after("unreachable", 7),
        vec![1_000, 2_000, 5_000, 10_000, 20_000, 30_000, 30_000]
    );
    assert_eq!(waits_after("host_not_found", 1), vec![1_000]);
    assert_eq!(waits_after("local_network_denied", 1), vec![1_000]);
    assert_eq!(waits_after("tls_untrusted", 2), vec![300_000, 300_000]);
    assert_eq!(waits_after("tls_failed", 1), vec![300_000]);
}

#[test]
fn the_browse_list_keeps_the_relevant_entities_first_then_orders_by_name_ignoring_case() {
    let ha = create();
    let states = json!([
        {"entity_id": "light.kitchen", "state": "on", "attributes": {"friendly_name": "Kitchen"}},
        {"entity_id": "sensor.office_illuminance", "state": "52",
         "attributes": {"friendly_name": "Office light", "device_class": "illuminance",
                        "unit_of_measurement": "lx"}},
        {"entity_id": "sensor.fan_power", "state": "12",
         "attributes": {"friendly_name": "fan power", "unit_of_measurement": "W"}},
        {"entity_id": "sensor.text_only", "state": "Home", "attributes": {}},
        {"entity_id": "binary_sensor.desk_occupancy", "state": "on",
         "attributes": {"friendly_name": "Desk radar", "device_class": "occupancy"}},
        {"entity_id": "binary_sensor.door", "state": "off",
         "attributes": {"friendly_name": "Door", "device_class": "door"}},
        {"entity_id": "person.ana", "state": "home", "attributes": {"friendly_name": "Ana"}},
        {"entity_id": "input_boolean.guest", "state": "off",
         "attributes": {"friendly_name": "Guest mode"}},
        {"entity_id": "device_tracker.phone", "state": "home",
         "attributes": {"friendly_name": "Phone"}},
        {"entity_id": "switch.fan", "state": "off", "attributes": {}},
        {"entity_id": "number.setpoint", "state": "20", "attributes": {}}
    ]);
    let browse = browse_with(ha, states);
    assert_eq!(browse["state"], "connected");
    assert_eq!(browse["error"], Value::Null);
    assert_eq!(browse["truncated"], false);

    let ids: Vec<String> = entities(&browse)
        .iter()
        .map(|entity| entity["entity_id"].as_str().unwrap_or_default().to_owned())
        .collect();
    assert_eq!(
        ids,
        vec![
            "person.ana",
            "binary_sensor.desk_occupancy",
            "input_boolean.guest",
            "sensor.office_illuminance",
            "binary_sensor.door",
            "sensor.fan_power",
            "number.setpoint",
            "device_tracker.phone",
        ]
    );
    assert_eq!(
        entities(&browse)[3],
        json!({"entity_id": "sensor.office_illuminance", "name": "Office light",
               "kind": "numeric", "device_class": "illuminance", "unit": "lx",
               "text": "52", "relevant": true})
    );
    destroy(ha);
}

#[test]
fn the_browse_list_is_capped_at_1000_entities_and_says_so() {
    let ha = create();
    let mut states: Vec<Value> = (0..1000)
        .map(|index| {
            json!({"entity_id": format!("sensor.plain_{index:04}"), "state": "1",
                   "attributes": {"unit_of_measurement": "W"}})
        })
        .collect();
    states.push(json!({"entity_id": "sensor.zz_light", "state": "1",
                       "attributes": {"unit_of_measurement": "lx"}}));
    let browse = browse_with(ha, Value::Array(states));
    assert_eq!(browse["truncated"], true);
    let listed = entities(&browse);
    assert_eq!(listed.len(), 1000);
    // The relevant light sensor is kept first; the last plain sensor is the one left out.
    assert_eq!(listed[0]["entity_id"], "sensor.zz_light");
    assert_eq!(listed[0]["relevant"], true);
    let ids: Vec<&str> = listed
        .iter()
        .filter_map(|entity| entity["entity_id"].as_str())
        .collect();
    assert!(ids.contains(&"sensor.plain_0998"));
    assert!(!ids.contains(&"sensor.plain_0999"));
    destroy(ha);
}

#[test]
fn the_token_appears_only_in_the_auth_message() {
    let ha = create();
    let mut outputs = Vec::new();
    outputs.push(step(ha, &configure(0, URL, TOKEN, &lux())));
    let main = opens(&outputs[0])[0];
    outputs.push(step(ha, &opened(0, main)));
    let handshake = receive(ha, main, 0, &auth_required());
    assert_eq!(
        sent(&handshake),
        vec![json!({"type": "auth", "access_token": TOKEN})],
        "the auth message is the one place the token is sent"
    );
    outputs.push(handshake);
    outputs.push(receive(ha, main, 0, &auth_invalid()));
    outputs.push(step(
        ha,
        &json!({"type": "normalize_url", "now_ms": 1, "text": "http://ha.test"}),
    ));
    outputs.push(step(ha, &browse_start(1_000, URL, TOKEN)));
    let test = opens(outputs.last().expect("a result"))[0];
    outputs.push(step(ha, &opened(1_000, test)));
    outputs.push(receive(ha, test, 1_000, &auth_required()));
    outputs.push(receive(ha, test, 1_000, &auth_invalid()));
    outputs.push(step(ha, &json!({"type": "browse_list", "now_ms": 1_001})));
    outputs.push(step(ha, &tick(2_000)));
    outputs.push(step(ha, &json!({"type": "browse_stop", "now_ms": 2_001})));

    for out in &outputs {
        let text = text_without_auth(out);
        assert!(!text.contains(TOKEN), "the token is in {text}");
    }
    destroy(ha);
}

#[test]
fn a_message_over_16_mib_returns_size_limit_and_one_of_exactly_16_mib_is_read() {
    let ha = create();
    let mut sentinel = TvBuffer {
        data: 1usize as *mut u8,
        len: 42,
    };
    let too_big = vec![b' '; MESSAGE_LIMIT + 1];
    let status =
        unsafe { ffi::tv_ha_receive(ha, 1, 0, too_big.as_ptr(), too_big.len(), &mut sentinel) };
    assert_eq!(status, ffi::TV_SIZE_LIMIT);
    assert_eq!(sentinel.data, 1usize as *mut u8);
    assert_eq!(sentinel.len, 42);

    let limit = vec![b' '; MESSAGE_LIMIT];
    let mut buffer = empty_buffer();
    let status = unsafe { ffi::tv_ha_receive(ha, 1, 0, limit.as_ptr(), limit.len(), &mut buffer) };
    assert_eq!(status, ffi::TV_OK);
    take(&mut buffer);
    destroy(ha);
}

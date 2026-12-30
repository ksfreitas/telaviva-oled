//! MQTT sensors as brightness and presence sources. This module holds the `sensors` settings
//! object and the runtime state that the `sensor_state` and `sensor_tick` commands update.

pub(crate) mod settings;

use self::settings::SensorItem;
use serde_json::{json, Value};
use std::collections::BTreeMap;

// Limits and words of the sensor commands, from specs/mqtt-sensor-sources/contracts.md.
const MAX_STATE_VALUES: usize = 32;
const CONNECTIONS: [&str; 4] = ["disabled", "connecting", "connected", "disconnected"];
const STATUSES: [&str; 4] = ["ok", "waiting", "offline", "invalid"];
const ERROR_CODES: [&str; 10] = [
    "unreachable",
    "host_not_found",
    "local_network_denied",
    "tls_untrusted",
    "tls_failed",
    "auth",
    "rejected",
    "subscribe_denied",
    "protocol",
    "closed",
];
const VALUE_FIELDS: [&str; 5] = ["id", "status", "value", "live", "received_at_ms"];

/// The sensor state of the core: the clock of the sensor commands, the MQTT connection, and every
/// configured sensor with its last reported state, in settings order.
pub(crate) struct SensorRuntime {
    /// Latest accepted `at_ms`. It never moves backward.
    clock_ms: u64,
    connection: &'static str,
    error: Option<&'static str>,
    slots: Vec<Slot>,
}

/// One configured sensor and its last reported state.
struct Slot {
    item: SensorItem,
    reading: Reading,
}

/// What a sensor_state said about one sensor. A sensor that was not reported is waiting.
#[derive(Clone, Debug, PartialEq)]
struct Reading {
    status: &'static str,
    value: Option<SensorValue>,
    live: bool,
    received_at_ms: Option<u64>,
}

impl Default for Reading {
    fn default() -> Self {
        Self {
            status: "waiting",
            value: None,
            live: false,
            received_at_ms: None,
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq)]
enum SensorValue {
    Number(f64),
    Boolean(bool),
}

impl SensorValue {
    fn to_json(self) -> Value {
        match self {
            SensorValue::Number(number) => json!(number),
            SensorValue::Boolean(flag) => json!(flag),
        }
    }
}

/// A checked sensor_state command, with its values keyed by sensor id.
struct StateCommand {
    at_ms: u64,
    connection: &'static str,
    error: Option<&'static str>,
    values: BTreeMap<String, Reading>,
}

impl SensorRuntime {
    /// Idle: the connection is disabled, there is no error, and every configured sensor is waiting.
    pub(crate) fn new(items: &[SensorItem]) -> Self {
        let mut runtime = Self {
            clock_ms: 0,
            connection: "disabled",
            error: None,
            slots: Vec::new(),
        };
        runtime.configure(items);
        runtime
    }

    /// Replaces the configured sensors. A sensor that keeps its settings, apart from its name,
    /// keeps its reading. A new sensor, and one whose settings changed, starts as waiting; a
    /// removed sensor loses its reading.
    pub(crate) fn configure(&mut self, items: &[SensorItem]) {
        let previous = std::mem::take(&mut self.slots);
        self.slots = items
            .iter()
            .map(|item| {
                let reading = previous
                    .iter()
                    .find(|slot| same_sensor(&slot.item, item))
                    .map_or_else(Reading::default, |slot| slot.reading.clone());
                Slot {
                    item: item.clone(),
                    reading,
                }
            })
            .collect();
    }

    /// Applies one sensor_state. The whole command is checked before anything changes, so a
    /// rejected command changes nothing. Returns the fields of the `sensor_connection` diagnostic
    /// line when the connection or the error changed.
    pub(crate) fn apply_state(&mut self, command: &Value) -> Result<Option<String>, String> {
        let state = parse_state(command)?;
        self.clock_ms = self.clock_ms.max(state.at_ms);
        let changed = state.connection != self.connection || state.error != self.error;
        self.connection = state.connection;
        self.error = state.error;
        // A sensor that the command does not list counts as waiting.
        for slot in &mut self.slots {
            slot.reading = state.values.get(&slot.item.id).cloned().unwrap_or_default();
        }
        Ok(changed.then(|| {
            format!(
                "state={} error={}",
                self.connection,
                self.error.unwrap_or("none")
            )
        }))
    }

    /// Applies one sensor_tick. It moves the clock only, and no sensor value changes.
    pub(crate) fn tick(&mut self, command: &Value) -> Result<(), String> {
        let at_ms = at_ms_of(command)?;
        self.clock_ms = self.clock_ms.max(at_ms);
        Ok(())
    }

    /// The `sensors` object of the snapshot. `next_tick_in_ms` is null because no timer is
    /// scheduled yet.
    pub(crate) fn snapshot(&self) -> Value {
        let values: Vec<Value> = self
            .slots
            .iter()
            .map(|slot| {
                json!({
                    "id": slot.item.id,
                    "status": slot.reading.status,
                    "value": slot.reading.value.map(SensorValue::to_json),
                    "live": slot.reading.live,
                    "received_at_ms": slot.reading.received_at_ms,
                })
            })
            .collect();
        json!({
            "connection": self.connection,
            "error": self.error,
            "next_tick_in_ms": null,
            "values": values,
        })
    }
}

/// True when two configurations name the same sensor and differ in nothing but the name.
fn same_sensor(before: &SensorItem, after: &SensorItem) -> bool {
    before.id == after.id && without_name(before) == without_name(after)
}

fn without_name(item: &SensorItem) -> SensorItem {
    SensorItem {
        name: String::new(),
        ..item.clone()
    }
}

/// The entry of `allowed` that equals `text`, so that a stored word is always a listed name.
fn one_of(text: &str, allowed: &[&'static str]) -> Option<&'static str> {
    allowed.iter().copied().find(|name| *name == text)
}

fn at_ms_of(command: &Value) -> Result<u64, String> {
    let at_ms = command
        .get("at_ms")
        .and_then(Value::as_u64)
        .ok_or("at_ms must be an unsigned integer")?;
    Ok(at_ms)
}

/// Checks a sensor_state command. Messages are fixed text, so none of them echoes an input.
fn parse_state(command: &Value) -> Result<StateCommand, String> {
    let at_ms = at_ms_of(command)?;
    let connection = command
        .get("connection")
        .and_then(Value::as_str)
        .and_then(|text| one_of(text, &CONNECTIONS))
        .ok_or("connection must be disabled, connecting, connected or disconnected")?;
    let error_rule = "error must be null or a connection error code";
    let error = match command.get("error") {
        Some(Value::Null) => None,
        Some(Value::String(text)) => Some(one_of(text, &ERROR_CODES).ok_or(error_rule)?),
        _ => return Err(error_rule.into()),
    };
    let entries = command
        .get("values")
        .and_then(Value::as_array)
        .ok_or("values must be an array")?;
    if entries.len() > MAX_STATE_VALUES {
        return Err("a state lists at most 32 values".into());
    }
    let mut values = BTreeMap::new();
    for entry in entries {
        let (id, reading) = parse_reading(entry)?;
        if values.insert(id, reading).is_some() {
            return Err("sensor IDs must be unique in one state".into());
        }
    }
    Ok(StateCommand {
        at_ms,
        connection,
        error,
        values,
    })
}

/// Checks one entry of `values`. A value is set exactly when the status is `ok`.
fn parse_reading(entry: &Value) -> Result<(String, Reading), String> {
    let object = entry.as_object().ok_or("each value must be an object")?;
    if object
        .keys()
        .any(|key| !VALUE_FIELDS.contains(&key.as_str()))
    {
        return Err("a value has an unknown field".into());
    }
    let id = object
        .get("id")
        .and_then(Value::as_str)
        .ok_or("id must be a string")?;
    let status = object
        .get("status")
        .and_then(Value::as_str)
        .and_then(|text| one_of(text, &STATUSES))
        .ok_or("status must be ok, waiting, offline or invalid")?;
    let live = object
        .get("live")
        .and_then(Value::as_bool)
        .ok_or("live must be a boolean")?;
    let received_at_ms = match object.get("received_at_ms") {
        Some(Value::Null) => None,
        Some(number) => Some(
            number
                .as_u64()
                .ok_or("received_at_ms must be null or an unsigned integer")?,
        ),
        None => return Err("received_at_ms is required".into()),
    };
    let value = match object.get("value") {
        Some(Value::Null) => None,
        Some(Value::Bool(flag)) => Some(SensorValue::Boolean(*flag)),
        Some(Value::Number(number)) => Some(SensorValue::Number(
            number
                .as_f64()
                .filter(|n| n.is_finite())
                .ok_or("value must be a finite number")?,
        )),
        _ => return Err("value must be a number, a boolean or null".into()),
    };
    if (status == "ok") != value.is_some() {
        return Err("value must be set exactly when status is ok".into());
    }
    Ok((
        id.to_owned(),
        Reading {
            status,
            value,
            live,
            received_at_ms,
        },
    ))
}

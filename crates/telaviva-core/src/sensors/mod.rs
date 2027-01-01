//! Home Assistant sensors as brightness and presence sources. This module holds the `sensors`
//! settings object and the runtime state that the `sensor_state` and `sensor_tick` commands update.

pub(crate) mod follow;
pub(crate) mod presence;
pub(crate) mod settings;

use self::follow::{FollowState, Follower};
use self::settings::{SensorItem, SensorPoint, SensorSettings};
use serde_json::{json, Value};
use std::collections::{BTreeMap, BTreeSet};

// Limits and words of the sensor commands, from specs/archived/home-assistant-sensors/contracts.md.
// Their rules are unchanged from the archived MQTT contracts.
const MAX_STATE_VALUES: usize = 32;
// Monitors that may be calibrating at once. A calibration for another monitor is accepted, unstored.
const MAX_CALIBRATING: usize = 64;
const CONNECTIONS: [&str; 4] = ["disabled", "connecting", "connected", "disconnected"];
const STATUSES: [&str; 4] = ["ok", "waiting", "offline", "invalid"];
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
const VALUE_FIELDS: [&str; 5] = ["id", "status", "value", "live", "received_at_ms"];

/// The sensor state of the core: the clock of the sensor commands, the Home Assistant connection,
/// and every configured sensor with its last reported state, in settings order.
pub(crate) struct SensorRuntime {
    /// Latest accepted `at_ms`. It never moves backward.
    clock_ms: u64,
    /// False until the first sensor_state or sensor_tick: the clock means nothing before that.
    clock_known: bool,
    connection: &'static str,
    error: Option<&'static str>,
    slots: Vec<Slot>,
    /// One follower per monitor under the sensor source. Runtime only, never persisted.
    followers: BTreeMap<String, Follower>,
    /// Monitors that are calibrating. Runtime only, never persisted.
    calibrating: BTreeSet<String>,
    /// The `sensor_follow` state last logged for each monitor.
    reported: BTreeMap<String, &'static str>,
}

/// What the core knows about one monitor when the sensor source runs.
pub(crate) struct FollowSubject {
    pub(crate) id: String,
    /// Stable identity and supported brightness.
    pub(crate) eligible: bool,
    /// Protection holds the monitor now.
    pub(crate) protected: bool,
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

/// A value of a numeric or boolean sensor. Shared with the Home Assistant session, which reads
/// the values.
#[derive(Clone, Copy, Debug, PartialEq)]
pub(crate) enum SensorValue {
    Number(f64),
    Boolean(bool),
}

impl SensorValue {
    pub(crate) fn to_json(self) -> Value {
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
            clock_known: false,
            connection: "disabled",
            error: None,
            slots: Vec::new(),
            followers: BTreeMap::new(),
            calibrating: BTreeSet::new(),
            reported: BTreeMap::new(),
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
        self.clock_known = true;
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
        self.clock_known = true;
        Ok(())
    }

    /// The sensor clock: the latest accepted `at_ms`.
    pub(crate) fn clock_ms(&self) -> u64 {
        self.clock_ms
    }

    /// The Home Assistant connection state.
    pub(crate) fn connection(&self) -> &'static str {
        self.connection
    }

    /// The reading of a boolean sensor as (present, live), when the connection is up and the sensor's
    /// value is usable (status ok). None otherwise.
    pub(crate) fn presence_reading(&self, sensor_id: &str) -> Option<(bool, bool)> {
        if self.connection != "connected" {
            return None;
        }
        let slot = self.slots.iter().find(|slot| slot.item.id == sensor_id)?;
        if slot.reading.status != "ok" {
            return None;
        }
        match slot.reading.value {
            Some(SensorValue::Boolean(present)) => Some((present, slot.reading.live)),
            _ => None,
        }
    }

    /// The status of a configured sensor: a sensor that was not reported is waiting.
    pub(crate) fn sensor_status(&self, sensor_id: &str) -> &'static str {
        self.slots
            .iter()
            .find(|slot| slot.item.id == sensor_id)
            .map_or("waiting", |slot| slot.reading.status)
    }

    /// Brings the followers up to date with the settings and the monitors, then advances them to
    /// the sensor clock. With the sensor source off, every follower and calibration is dropped.
    pub(crate) fn advance_followers(
        &mut self,
        settings: &SensorSettings,
        subjects: &[FollowSubject],
    ) {
        if !settings.brightness_enabled {
            self.followers.clear();
            self.calibrating.clear();
            self.reported.clear();
            return;
        }
        self.followers
            .retain(|id, _| subjects.iter().any(|subject| subject.id == *id));
        for subject in subjects {
            match configured_source(settings, &subject.id).filter(|_| subject.eligible) {
                None => {
                    self.followers.remove(&subject.id);
                }
                Some((sensor_id, points)) => {
                    let current = self
                        .followers
                        .get(&subject.id)
                        .is_some_and(|follower| follower.matches(sensor_id, points));
                    if !current {
                        self.followers
                            .insert(subject.id.clone(), Follower::new(sensor_id, points));
                    }
                }
            }
        }
        if !self.clock_known {
            return;
        }
        let now = self.clock_ms;
        for subject in subjects {
            let raw = configured_source(settings, &subject.id)
                .and_then(|(sensor_id, _)| reading_value(&self.slots, self.connection, sensor_id));
            let calibrating = self.calibrating.contains(&subject.id);
            if let Some(follower) = self.followers.get_mut(&subject.id) {
                follower.step(now, raw, subject.protected, calibrating);
            }
        }
    }

    /// The sensor source of one monitor: its state, and the brightness percent it gives now.
    pub(crate) fn source(
        &self,
        settings: &SensorSettings,
        monitor_id: &str,
        eligible: bool,
    ) -> (FollowState, Option<f64>) {
        if !settings.brightness_enabled {
            return (FollowState::Off, None);
        }
        if !eligible || configured_source(settings, monitor_id).is_none() {
            return (FollowState::NotConfigured, None);
        }
        match self.followers.get(monitor_id) {
            Some(follower) => (follower.state(), follower.target()),
            None => (FollowState::Waiting, None),
        }
    }

    /// A manual brightness change on a monitor: holds its follower. True when it is held afterwards.
    pub(crate) fn hold(&mut self, monitor_id: &str) -> bool {
        let now = self.clock_ms;
        match self.followers.get_mut(monitor_id) {
            Some(follower) => {
                follower.hold(now);
                follower.held()
            }
            None => false,
        }
    }

    /// A sensor_calibration command. Any monitor id is accepted; the set of calibrating monitors is
    /// bounded.
    pub(crate) fn set_calibrating(&mut self, monitor_id: &str, active: bool) {
        if !active {
            self.calibrating.remove(monitor_id);
        } else if self.calibrating.len() < MAX_CALIBRATING || self.calibrating.contains(monitor_id)
        {
            self.calibrating.insert(monitor_id.to_owned());
        }
    }

    /// True while the monitor is calibrating, whether or not it has a sensor.
    pub(crate) fn is_calibrating(&self, monitor_id: &str) -> bool {
        self.calibrating.contains(monitor_id)
    }

    /// A monitor that is disconnected or discovered again starts without follow state.
    pub(crate) fn forget_monitor(&mut self, monitor_id: &str) {
        self.followers.remove(monitor_id);
        self.calibrating.remove(monitor_id);
        self.reported.remove(monitor_id);
    }

    /// Records the sensor state of a monitor for the diagnostics. True when it differs from the
    /// state last recorded.
    pub(crate) fn note_state(&mut self, monitor_id: &str, name: &'static str) -> bool {
        if self.reported.get(monitor_id) == Some(&name) {
            return false;
        }
        self.reported.insert(monitor_id.to_owned(), name);
        true
    }

    /// Milliseconds until the next sensor tick is due, while the sensor source is on.
    fn next_tick_in_ms(&self, enabled: bool) -> Option<u64> {
        if !enabled {
            return None;
        }
        self.followers
            .values()
            .filter_map(|follower| follower.next_tick_in(self.clock_ms))
            .min()
    }

    /// The `sensors` object of the snapshot. `next_tick_in_ms` is the earliest of the follow tick and
    /// `presence_tick_ms`, the presence tick the core asks for; null when neither needs one.
    pub(crate) fn snapshot(&self, enabled: bool, presence_tick_ms: Option<u64>) -> Value {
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
        let next_tick = [self.next_tick_in_ms(enabled), presence_tick_ms]
            .into_iter()
            .flatten()
            .min();
        json!({
            "connection": self.connection,
            "error": self.error,
            "next_tick_in_ms": next_tick,
            "values": values,
        })
    }
}

/// The sensor and curve that a monitor follows, when it has a sensor and a curve of at least two
/// points.
fn configured_source<'a>(
    settings: &'a SensorSettings,
    monitor_id: &str,
) -> Option<(&'a str, &'a [SensorPoint])> {
    let monitor = settings.monitors.get(monitor_id)?;
    let sensor_id = monitor.sensor_id.as_deref()?;
    let points = monitor.curves.get(sensor_id)?;
    (points.len() >= 2).then_some((sensor_id, points.as_slice()))
}

/// The numeric value of a sensor when it can drive a monitor: the Home Assistant connection is up
/// and the sensor's status is ok.
fn reading_value(slots: &[Slot], connection: &str, sensor_id: &str) -> Option<f64> {
    if connection != "connected" {
        return None;
    }
    let slot = slots.iter().find(|slot| slot.item.id == sensor_id)?;
    if slot.reading.status != "ok" {
        return None;
    }
    match slot.reading.value {
        Some(SensorValue::Number(number)) => Some(number),
        _ => None,
    }
}

/// True when two configurations name the same sensor and differ in nothing but the name.
fn same_sensor(before: &SensorItem, after: &SensorItem) -> bool {
    before.id == after.id && before.without_name() == after.without_name()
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

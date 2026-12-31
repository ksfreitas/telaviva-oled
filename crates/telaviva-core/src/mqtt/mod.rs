//! MQTT 3.1.1 support for sensor sources: the packet codec, the reading of values from
//! messages, the topic list of the browse session, and the session state machine that
//! turns events into effects. The machine does no I/O and reads no clock.

pub(crate) mod browse;
pub(crate) mod codec;
mod session;
pub(crate) mod value;

use self::browse::Browser;
use self::session::{Numbers, Purpose, SensorReading, Session, State};
use crate::sensors::settings::{SensorItem, SensorSettings, ServerSettings};
use crate::sensors::SensorValue;
use crate::strict_json::parse_object;
use serde::Deserialize;
use serde_json::{json, Value};
use std::collections::hash_map::RandomState;
use std::hash::{BuildHasher, Hasher};

pub use crate::strict_json::StepError;

/// Largest accepted event, in bytes.
pub const MAX_EVENT_BYTES: usize = 64 * 1024;
/// Largest accepted chunk of received bytes, in bytes.
pub const MAX_DATA_BYTES: usize = 1024 * 1024;
/// Least time between two sensor_state commands that differ only in received_at_ms.
const RECEIVED_AT_INTERVAL_MS: u64 = 1_000;

/// The per-handle state of the MQTT sensor sessions: the main session that reads the sensors,
/// and the optional browse session that lists topics. One instance backs one handle; the
/// caller serializes calls.
pub struct Mqtt {
    last_now: u64,
    numbers: Numbers,
    suspended: bool,
    /// True once a configure was accepted; sensor_state is reported from then on.
    configured: bool,
    browse_client_id: String,
    main: Session,
    browse: Option<Session>,
    last_emitted: Option<Emitted>,
}

impl Default for Mqtt {
    fn default() -> Self {
        Self::new()
    }
}

impl Mqtt {
    /// An idle handle: both sessions disabled, nothing configured, not suspended.
    pub fn new() -> Self {
        let main_id = random_client_id();
        let mut browse_id = random_client_id();
        while browse_id == main_id {
            browse_id = random_client_id();
        }
        Self {
            last_now: 0,
            numbers: Numbers::default(),
            suspended: false,
            configured: false,
            browse_client_id: browse_id,
            main: Session::new(main_id, Purpose::Sensors(Vec::new())),
            browse: None,
            last_emitted: None,
        }
    }

    /// Parses and validates one JSON event, applies it and renders the result. A rejected event
    /// changes nothing, including the clock.
    pub fn step(&mut self, event_json: &[u8]) -> Result<String, StepError> {
        let event = parse_event(event_json)?;
        let now = self.advance(event.now_ms());
        let wants_browse = matches!(event, Event::BrowseList { .. });
        let effects = self.apply(now, event);
        let browse = wants_browse.then(|| self.browse_json());
        Ok(self.render(now, effects, browse))
    }

    /// Feeds bytes received on one connection and renders the result.
    pub fn receive(
        &mut self,
        connection: u64,
        now_ms: u64,
        data: &[u8],
    ) -> Result<String, StepError> {
        if data.len() > MAX_DATA_BYTES {
            return Err(StepError::InputTooLarge {
                length: data.len(),
                limit: MAX_DATA_BYTES,
            });
        }
        let now = self.advance(now_ms);
        let effects = self.with_owner(connection, |session| session.receive(now, connection, data));
        Ok(self.render(now, effects, None))
    }

    /// Moves the clock forward only: a shell clock that runs backward is treated as no change.
    fn advance(&mut self, now_ms: u64) -> u64 {
        self.last_now = self.last_now.max(now_ms);
        self.last_now
    }

    fn apply(&mut self, now: u64, event: Event) -> Vec<Effect> {
        match event {
            Event::Configure {
                server,
                password,
                items,
                ..
            } => {
                self.configured = true;
                self.main.configure(
                    now,
                    &mut self.numbers,
                    self.suspended,
                    server,
                    password,
                    items,
                )
            }
            Event::BrowseStart {
                server, password, ..
            } => self.browse_start(now, server, password),
            Event::BrowseStop { .. } => self
                .browse
                .take()
                .map_or_else(Vec::new, |mut session| session.stop()),
            Event::BrowseList { .. } => Vec::new(),
            Event::Opened { connection, .. } => {
                self.with_owner(connection, |session| session.on_opened(now, connection))
            }
            Event::Closed {
                connection, error, ..
            } => self.with_owner(connection, |session| {
                session.on_closed(now, connection, error.as_deref());
                Vec::new()
            }),
            Event::Tick { .. } => self.tick(now),
            Event::Suspend { .. } => self.suspend(),
            Event::Resume { .. } => self.resume(now),
        }
    }

    /// The session that owns `connection`, if either does, and what it does with it.
    fn with_owner(
        &mut self,
        connection: u64,
        act: impl FnOnce(&mut Session) -> Vec<Effect>,
    ) -> Vec<Effect> {
        match self.owner_mut(connection) {
            Some(session) => act(session),
            None => Vec::new(),
        }
    }

    fn owner_mut(&mut self, connection: u64) -> Option<&mut Session> {
        if self.main.owns(connection) {
            return Some(&mut self.main);
        }
        self.browse
            .as_mut()
            .filter(|session| session.owns(connection))
    }

    /// Starts the browse session, or keeps the running one when the server and password match.
    /// Otherwise the old one stops, its list is cleared, and the new one opens.
    fn browse_start(&mut self, now: u64, server: ServerSettings, password: String) -> Vec<Effect> {
        if self
            .browse
            .as_ref()
            .is_some_and(|session| session.same_server(&server, &password))
        {
            return Vec::new();
        }
        let mut session = self.browse.take().unwrap_or_else(|| {
            Session::new(
                self.browse_client_id.clone(),
                Purpose::Browse(Browser::default()),
            )
        });
        session.clear_browser();
        session.install(server, password);
        let effects = session.restart(now, &mut self.numbers, self.suspended);
        self.browse = Some(session);
        effects
    }

    fn tick(&mut self, now: u64) -> Vec<Effect> {
        let mut effects = self.main.tick(now, &mut self.numbers, self.suspended);
        if let Some(browse) = self.browse.as_mut() {
            effects.extend(browse.tick(now, &mut self.numbers, self.suspended));
        }
        effects
    }

    fn suspend(&mut self) -> Vec<Effect> {
        self.suspended = true;
        let mut effects = self.main.suspend();
        if let Some(browse) = self.browse.as_mut() {
            effects.extend(browse.suspend());
        }
        effects
    }

    /// Wakes both sessions. Each one reconnects at once, with its failure history cleared.
    fn resume(&mut self, now: u64) -> Vec<Effect> {
        self.suspended = false;
        let mut effects = self.main.restart(now, &mut self.numbers, false);
        if let Some(browse) = self.browse.as_mut() {
            effects.extend(browse.restart(now, &mut self.numbers, false));
        }
        effects
    }

    /// The earliest deadline of either session, or of a sensor_state change that waits for its
    /// second.
    fn next_deadline(&self) -> Option<u64> {
        [
            self.main.next_deadline(),
            self.browse.as_ref().and_then(Session::next_deadline),
            self.sensor_state_deadline(),
        ]
        .into_iter()
        .flatten()
        .min()
    }

    fn browse_json(&self) -> Value {
        let (state, error, browser) = match &self.browse {
            Some(session) => (session.state(), session.error(), session.browser()),
            None => (State::Disabled, None, None),
        };
        let (truncated, topics) = browser.map_or((false, Vec::new()), |list| {
            (list.truncated(), list.topics())
        });
        json!({
            "state": state.as_str(),
            "error": error,
            "truncated": truncated,
            "topics": topics,
        })
    }

    /// Renders one result. The sensor_state is appended only when it changed.
    fn render(&mut self, now: u64, mut effects: Vec<Effect>, browse: Option<Value>) -> String {
        effects.extend(self.sensor_state(now));
        json!({
            "effects": effects.iter().map(Effect::render).collect::<Vec<Value>>(),
            "next_deadline_ms": self.next_deadline(),
            "browse": browse,
        })
        .to_string()
    }

    /// The sensor_state to submit now, if one is due. A change of the connection, the error, or a
    /// sensor's status, live flag or boolean value is due at once. A change of a numeric value, or
    /// of received_at_ms alone, is due only a second after the last emission.
    fn sensor_state(&mut self, now: u64) -> Option<Effect> {
        if !self.configured {
            return None;
        }
        let snapshot = self.snapshot();
        let due = match &self.last_emitted {
            None => true,
            Some(last) => {
                last.snapshot.differs_at_once(&snapshot)
                    || (last.snapshot != snapshot
                        && now.saturating_sub(last.at_ms) >= RECEIVED_AT_INTERVAL_MS)
            }
        };
        if !due {
            return None;
        }
        let command = sensor_state_json(now, &snapshot);
        self.last_emitted = Some(Emitted {
            at_ms: now,
            snapshot,
        });
        Some(Effect::SubmitCommand { command })
    }

    /// The sensor state as it stands now, without its time.
    fn snapshot(&self) -> SensorSnapshot {
        SensorSnapshot {
            connection: self.main.state(),
            error: self.main.error(),
            values: self.main.sensor_readings(),
        }
    }

    /// When a sensor_state change that is not sent at once becomes due: a second after the last
    /// emission. None when the last emission is still current.
    fn sensor_state_deadline(&self) -> Option<u64> {
        let last = self.last_emitted.as_ref()?;
        (last.snapshot != self.snapshot())
            .then(|| last.at_ms.saturating_add(RECEIVED_AT_INTERVAL_MS))
    }
}

/// What a sensor_state carried, without its time.
#[derive(PartialEq)]
struct SensorSnapshot {
    connection: State,
    error: Option<&'static str>,
    values: Vec<SensorReading>,
}

impl SensorSnapshot {
    /// True when the two differ in something that is sent at once: the connection, the error, or
    /// a sensor's status, live flag or boolean value. A numeric value and received_at_ms do not
    /// count here.
    fn differs_at_once(&self, other: &Self) -> bool {
        self.connection != other.connection
            || self.error != other.error
            || self.values.len() != other.values.len()
            || self.values.iter().zip(&other.values).any(|(a, b)| {
                a.id != b.id
                    || a.status != b.status
                    || a.live != b.live
                    || (a.value != b.value && !both_numbers(a.value, b.value))
            })
    }
}

/// True when both values are numbers. A change between two numbers is sent a second apart at most.
fn both_numbers(a: Option<SensorValue>, b: Option<SensorValue>) -> bool {
    matches!(
        (a, b),
        (Some(SensorValue::Number(_)), Some(SensorValue::Number(_)))
    )
}

/// The last sensor_state submitted, and the time it was submitted.
struct Emitted {
    at_ms: u64,
    snapshot: SensorSnapshot,
}

fn sensor_state_json(at_ms: u64, snapshot: &SensorSnapshot) -> Value {
    json!({
        "type": "sensor_state",
        "at_ms": at_ms,
        "connection": snapshot.connection.as_str(),
        "error": snapshot.error,
        "values": snapshot.values.iter().map(sensor_json).collect::<Vec<Value>>(),
    })
}

fn sensor_json(reading: &SensorReading) -> Value {
    json!({
        "id": reading.id,
        "status": reading.status.as_str(),
        "value": reading.value.map(SensorValue::to_json),
        "live": reading.live,
        "received_at_ms": reading.received_at_ms,
    })
}

/// What the shell must do, in order.
#[derive(Debug, PartialEq)]
enum Effect {
    Open {
        connection: u64,
        host: String,
        port: u16,
        tls: bool,
    },
    Send {
        connection: u64,
        bytes: Vec<u8>,
    },
    Close {
        connection: u64,
    },
    SubmitCommand {
        command: Value,
    },
}

impl Effect {
    fn render(&self) -> Value {
        match self {
            Effect::Open {
                connection,
                host,
                port,
                tls,
            } => json!({"type": "open", "connection": connection, "host": host,
                        "port": port, "tls": tls}),
            Effect::Send { connection, bytes } => {
                json!({"type": "send", "connection": connection, "hex": hex(bytes)})
            }
            Effect::Close { connection } => json!({"type": "close", "connection": connection}),
            Effect::SubmitCommand { command } => {
                json!({"type": "submit_command", "command_json": command.to_string()})
            }
        }
    }
}

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|byte| format!("{byte:02x}")).collect()
}

/// "telaviva" and 12 random lowercase hexadecimal digits, from the standard library's randomly
/// keyed hasher.
fn random_client_id() -> String {
    let digits = RandomState::new().build_hasher().finish() & 0xFFFF_FFFF_FFFF;
    format!("telaviva{digits:012x}")
}

/// An event from the shell. Unknown fields and unknown types are rejected.
#[derive(Deserialize)]
#[serde(tag = "type", rename_all = "snake_case", deny_unknown_fields)]
enum Event {
    Configure {
        now_ms: u64,
        server: ServerSettings,
        password: String,
        items: Vec<SensorItem>,
    },
    BrowseStart {
        now_ms: u64,
        server: ServerSettings,
        password: String,
    },
    BrowseStop {
        now_ms: u64,
    },
    BrowseList {
        now_ms: u64,
    },
    Opened {
        now_ms: u64,
        connection: u64,
    },
    Closed {
        now_ms: u64,
        connection: u64,
        error: Option<String>,
    },
    Tick {
        now_ms: u64,
    },
    Suspend {
        now_ms: u64,
    },
    Resume {
        now_ms: u64,
    },
}

impl Event {
    fn now_ms(&self) -> u64 {
        match self {
            Event::Configure { now_ms, .. }
            | Event::BrowseStart { now_ms, .. }
            | Event::BrowseStop { now_ms }
            | Event::BrowseList { now_ms }
            | Event::Opened { now_ms, .. }
            | Event::Closed { now_ms, .. }
            | Event::Tick { now_ms }
            | Event::Suspend { now_ms }
            | Event::Resume { now_ms } => *now_ms,
        }
    }

    /// Checks the values that the settings and the password limit. Messages never echo input.
    fn check(&self) -> Result<(), StepError> {
        match self {
            Event::Configure {
                server,
                password,
                items,
                ..
            } => {
                check_password(password)?;
                check_settings(server, items)
            }
            Event::BrowseStart {
                server, password, ..
            } => {
                check_password(password)?;
                check_settings(server, &[])
            }
            _ => Ok(()),
        }
    }
}

const MAX_PASSWORD_BYTES: usize = 512;

fn check_password(password: &str) -> Result<(), StepError> {
    if password.len() > MAX_PASSWORD_BYTES {
        return Err(StepError::InputTooLarge {
            length: password.len(),
            limit: MAX_PASSWORD_BYTES,
        });
    }
    Ok(())
}

fn check_settings(server: &ServerSettings, items: &[SensorItem]) -> Result<(), StepError> {
    let settings = SensorSettings {
        server: server.clone(),
        items: items.to_vec(),
        ..SensorSettings::default()
    };
    settings.validate().map_err(|_| StepError::InvalidField {
        field: "server or items",
        expected: "valid MQTT sensor settings",
    })
}

/// Parses one event. The size, the duplicate keys and the object shape are checked first. Serde's
/// own messages can quote the input, so every rejection of the event's fields is fixed text.
fn parse_event(input: &[u8]) -> Result<Event, StepError> {
    parse_object(input, MAX_EVENT_BYTES)?;
    let event: Event = serde_json::from_slice(input).map_err(|_| StepError::InvalidField {
        field: "event",
        expected: "an event of a known type with its fields",
    })?;
    event.check()?;
    Ok(event)
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::{json, Value};

    const HOST: &str = "broker.test";
    const PASSWORD: &str = "pw-secret";
    const PINGRESP: [u8; 2] = [0xD0, 0x00];

    fn parse(text: &str) -> Value {
        serde_json::from_str(text).expect("the output is JSON")
    }

    fn step(mqtt: &mut Mqtt, event: Value) -> Value {
        parse(
            &mqtt
                .step(event.to_string().as_bytes())
                .expect("the event is accepted"),
        )
    }

    fn try_step(mqtt: &mut Mqtt, event: Value) -> Result<Value, StepError> {
        mqtt.step(event.to_string().as_bytes())
            .map(|text| parse(&text))
    }

    fn receive(mqtt: &mut Mqtt, connection: u64, now_ms: u64, data: &[u8]) -> Value {
        parse(
            &mqtt
                .receive(connection, now_ms, data)
                .expect("the bytes are accepted"),
        )
    }

    fn server(enabled: bool, host: &str) -> Value {
        json!({"enabled": enabled, "host": host, "port": 1883, "username": "telaviva", "tls": false})
    }

    fn sensor(id: &str, name: &str, topic: &str, availability: &str) -> Value {
        json!({
            "id": id, "name": name, "kind": "numeric", "topic": topic,
            "field": "/illuminance", "availability_topic": availability
        })
    }

    fn office() -> Vec<Value> {
        vec![sensor(
            "s-1",
            "Office",
            "zigbee/office",
            "zigbee/office/availability",
        )]
    }

    fn configure(now: u64, host: &str, password: &str, items: Vec<Value>) -> Value {
        configure_with(now, server(true, host), password, items)
    }

    fn configure_with(now: u64, server: Value, password: &str, items: Vec<Value>) -> Value {
        json!({"type": "configure", "now_ms": now, "server": server,
               "password": password, "items": items})
    }

    fn browse_start(now: u64, host: &str, password: &str) -> Value {
        browse_start_with(now, server(true, host), password)
    }

    fn browse_start_with(now: u64, server: Value, password: &str) -> Value {
        json!({"type": "browse_start", "now_ms": now, "server": server, "password": password})
    }

    fn tick(now: u64) -> Value {
        json!({"type": "tick", "now_ms": now})
    }

    fn opened(now: u64, connection: u64) -> Value {
        json!({"type": "opened", "now_ms": now, "connection": connection})
    }

    fn closed(now: u64, connection: u64, error: Option<&str>) -> Value {
        json!({"type": "closed", "now_ms": now, "connection": connection, "error": error})
    }

    fn effects(out: &Value) -> Vec<Value> {
        out["effects"].as_array().cloned().unwrap_or_default()
    }

    fn of_type(out: &Value, kind: &str) -> Vec<Value> {
        effects(out)
            .into_iter()
            .filter(|effect| effect["type"] == kind)
            .collect()
    }

    fn opens(out: &Value) -> Vec<u64> {
        of_type(out, "open")
            .iter()
            .filter_map(|effect| effect["connection"].as_u64())
            .collect()
    }

    fn closes(out: &Value) -> Vec<u64> {
        of_type(out, "close")
            .iter()
            .filter_map(|effect| effect["connection"].as_u64())
            .collect()
    }

    fn sends(out: &Value) -> Vec<Vec<u8>> {
        of_type(out, "send")
            .iter()
            .map(|effect| bytes_of(effect["hex"].as_str().unwrap_or_default()))
            .collect()
    }

    fn deadline(out: &Value) -> Option<u64> {
        out["next_deadline_ms"].as_u64()
    }

    /// The last sensor_state the output submitted, if any.
    fn last_state(out: &Value) -> Option<Value> {
        of_type(out, "submit_command")
            .last()
            .and_then(|effect| effect["command_json"].as_str())
            .map(parse)
    }

    fn bytes_of(hex: &str) -> Vec<u8> {
        (0..hex.len())
            .step_by(2)
            .map(|index| u8::from_str_radix(&hex[index..index + 2], 16).unwrap_or(0))
            .collect()
    }

    fn contains(haystack: &[u8], needle: &[u8]) -> bool {
        haystack
            .windows(needle.len())
            .any(|window| window == needle)
    }

    /// The filters of a SUBSCRIBE packet whose remaining length is below 128.
    fn subscribe_filters(packet: &[u8]) -> Vec<String> {
        let mut rest = &packet[2..];
        rest = &rest[2..];
        let mut filters = Vec::new();
        while rest.len() >= 3 {
            let len = usize::from(u16::from_be_bytes([rest[0], rest[1]]));
            filters.push(String::from_utf8_lossy(&rest[2..2 + len]).into_owned());
            rest = &rest[2 + len + 1..];
        }
        filters
    }

    /// The client identifier of a CONNECT packet.
    fn client_id(connect: &[u8]) -> String {
        let len = usize::from(u16::from_be_bytes([connect[12], connect[13]]));
        String::from_utf8_lossy(&connect[14..14 + len]).into_owned()
    }

    fn connack(code: u8) -> Vec<u8> {
        vec![0x20, 0x02, 0x00, code]
    }

    fn suback(packet_id: u16, codes: &[u8]) -> Vec<u8> {
        let mut packet = vec![0x90, (2 + codes.len()) as u8];
        packet.extend_from_slice(&packet_id.to_be_bytes());
        packet.extend_from_slice(codes);
        packet
    }

    fn remaining_length(mut len: usize) -> Vec<u8> {
        let mut out = Vec::new();
        loop {
            let mut digit = (len % 128) as u8;
            len /= 128;
            if len > 0 {
                digit |= 0x80;
            }
            out.push(digit);
            if len == 0 {
                return out;
            }
        }
    }

    fn publish(topic: &str, payload: &[u8], retain: bool) -> Vec<u8> {
        let mut body = (topic.len() as u16).to_be_bytes().to_vec();
        body.extend_from_slice(topic.as_bytes());
        body.extend_from_slice(payload);
        let mut packet = vec![0x30 | u8::from(retain)];
        packet.extend(remaining_length(body.len()));
        packet.extend(body);
        packet
    }

    /// Sends a configure or browse_start event, answers with the opened event, and returns
    /// the connection number of the socket that was requested.
    fn open_with(mqtt: &mut Mqtt, event: Value) -> u64 {
        let out = step(mqtt, event);
        let connection = opens(&out)[0];
        step(mqtt, opened(0, connection));
        connection
    }

    fn open_main(mqtt: &mut Mqtt, now: u64, items: Vec<Value>) -> u64 {
        open_with(mqtt, configure(now, HOST, PASSWORD, items))
    }

    fn connect_main(mqtt: &mut Mqtt, now: u64, items: Vec<Value>) -> u64 {
        let connection = open_main(mqtt, now, items);
        receive(mqtt, connection, now, &connack(0));
        connection
    }

    /// Fails the current connection `times` times, waiting out each retry and reconnecting.
    /// Returns the new connection and the time of the last reconnect.
    fn fail_again(mqtt: &mut Mqtt, mut connection: u64, mut now: u64, times: usize) -> (u64, u64) {
        for _ in 0..times {
            let out = step(mqtt, closed(now, connection, Some("unreachable")));
            now = deadline(&out).expect("a retry is pending");
            connection = opens(&step(mqtt, tick(now)))[0];
        }
        (connection, now)
    }

    #[test]
    fn default_disabled_and_empty_hosts_open_nothing() {
        let mut mqtt = Mqtt::new();
        let out = step(
            &mut mqtt,
            json!({"type": "configure", "now_ms": 0, "server": {}, "password": "", "items": []}),
        );
        assert!(opens(&out).is_empty());
        let out = step(
            &mut mqtt,
            configure_with(0, server(false, HOST), PASSWORD, office()),
        );
        assert!(opens(&out).is_empty());
        assert!(try_step(&mut mqtt, configure(0, "", PASSWORD, vec![])).is_err());
        assert!(try_step(&mut mqtt, browse_start(0, "", PASSWORD)).is_err());
        let out = step(&mut mqtt, browse_start_with(0, server(false, HOST), ""));
        assert!(opens(&out).is_empty());
        let out = step(&mut mqtt, json!({"type": "browse_list", "now_ms": 0}));
        assert_eq!(out["browse"]["state"], "disabled");
    }

    #[test]
    fn main_session_subscribes_only_to_configured_topics() {
        let mut mqtt = Mqtt::new();
        let connection = open_main(&mut mqtt, 0, office());
        let out = receive(&mut mqtt, connection, 0, &connack(0));
        let subscribe = sends(&out)
            .into_iter()
            .find(|packet| packet.first() == Some(&0x82))
            .expect("a SUBSCRIBE is sent");
        assert_eq!(
            subscribe_filters(&subscribe),
            vec!["zigbee/office", "zigbee/office/availability"]
        );

        let mut mqtt = Mqtt::new();
        let connection = open_main(&mut mqtt, 0, vec![]);
        let out = receive(&mut mqtt, connection, 0, &connack(0));
        assert!(sends(&out)
            .iter()
            .all(|packet| packet.first() != Some(&0x82)));
    }

    #[test]
    fn connect_carries_the_user_name_and_password() {
        let mut mqtt = Mqtt::new();
        let out = step(&mut mqtt, configure(0, HOST, PASSWORD, office()));
        let connection = opens(&out)[0];
        let out = step(&mut mqtt, opened(0, connection));
        let connect = sends(&out).remove(0);
        assert_eq!(connect[0], 0x10);
        // Flags: clean session, user name and password.
        assert_eq!(connect[9], 0xC2);
        assert!(contains(&connect, b"telaviva"));
        assert!(contains(&connect, PASSWORD.as_bytes()));
    }

    #[test]
    fn keep_alive_pings_and_a_missed_pong_closes_the_connection() {
        let mut mqtt = Mqtt::new();
        let connection = connect_main(&mut mqtt, 0, office());
        let out = step(&mut mqtt, tick(25_000));
        assert!(sends(&out).contains(&vec![0xC0, 0x00]));
        assert_eq!(deadline(&out), Some(35_000));
        let out = step(&mut mqtt, tick(35_000));
        assert_eq!(closes(&out), vec![connection]);
        assert_eq!(
            last_state(&out).expect("state")["connection"],
            "disconnected"
        );
        assert_eq!(deadline(&out), Some(36_000));
    }

    #[test]
    fn a_pingresp_keeps_the_connection() {
        let mut mqtt = Mqtt::new();
        let connection = connect_main(&mut mqtt, 0, office());
        step(&mut mqtt, tick(25_000));
        let out = receive(&mut mqtt, connection, 26_000, &PINGRESP);
        assert_eq!(deadline(&out), Some(50_000));
        let out = step(&mut mqtt, tick(35_000));
        assert!(closes(&out).is_empty());
        assert_eq!(deadline(&out), Some(50_000));
    }

    #[test]
    fn unreachable_retries_wait_1_2_5_10_20_then_30_seconds() {
        let mut mqtt = Mqtt::new();
        let out = step(&mut mqtt, configure(0, HOST, PASSWORD, office()));
        let mut connection = opens(&out)[0];
        let mut now = 0;
        for delay in [1_000, 2_000, 5_000, 10_000, 20_000, 30_000, 30_000] {
            let out = step(&mut mqtt, closed(now, connection, Some("unreachable")));
            assert_eq!(deadline(&out), Some(now + delay), "wait after {delay}");
            now += delay;
            connection = opens(&step(&mut mqtt, tick(now)))[0];
        }
    }

    #[test]
    fn auth_and_rejected_connacks_wait_five_minutes() {
        for code in [4u8, 5, 1, 2, 3, 6] {
            let mut mqtt = Mqtt::new();
            let connection = open_main(&mut mqtt, 0, office());
            let out = receive(&mut mqtt, connection, 0, &connack(code));
            assert_eq!(closes(&out), vec![connection]);
            assert_eq!(deadline(&out), Some(300_000), "CONNACK {code}");
            let expected = if code == 4 || code == 5 {
                "auth"
            } else {
                "rejected"
            };
            assert_eq!(last_state(&out).expect("state")["error"], expected);
        }
    }

    #[test]
    fn tls_errors_wait_five_minutes_and_resolution_errors_retry_at_once() {
        let cases = [
            ("tls_untrusted", 300_000),
            ("tls_failed", 300_000),
            ("host_not_found", 1_000),
            ("local_network_denied", 1_000),
        ];
        for (error, wait) in cases {
            let mut mqtt = Mqtt::new();
            let connection = open_main(&mut mqtt, 0, office());
            let out = step(&mut mqtt, closed(0, connection, Some(error)));
            assert_eq!(deadline(&out), Some(wait), "{error}");
            assert_eq!(last_state(&out).expect("state")["error"], error);
        }
    }

    /// The wait after a connection that lasted `lasted_ms` and then closed, once two
    /// failures came before it.
    fn wait_after_a_connection_of(lasted_ms: u64) -> u64 {
        let mut mqtt = Mqtt::new();
        let out = step(&mut mqtt, configure(0, HOST, PASSWORD, office()));
        let mut connection = opens(&out)[0];
        let mut now = 0;
        for delay in [1_000, 2_000] {
            step(&mut mqtt, closed(now, connection, Some("unreachable")));
            now += delay;
            connection = opens(&step(&mut mqtt, tick(now)))[0];
        }
        step(&mut mqtt, opened(now, connection));
        receive(&mut mqtt, connection, now, &connack(0));
        let closed_at = now + lasted_ms;
        let out = step(&mut mqtt, closed(closed_at, connection, None));
        deadline(&out).expect("a retry is pending") - closed_at
    }

    #[test]
    fn a_connection_that_lasted_a_minute_resets_the_retry_wait() {
        assert_eq!(wait_after_a_connection_of(59_999), 5_000);
        assert_eq!(wait_after_a_connection_of(60_000), 1_000);
    }

    #[test]
    fn a_changed_configuration_connects_at_once_and_resets_the_wait() {
        let mut mqtt = Mqtt::new();
        let connection = open_main(&mut mqtt, 0, office());
        // Waits of 1, 2 and 5 s have passed; the next one would be 10 s.
        let (connection, now) = fail_again(&mut mqtt, connection, 0, 3);
        let out = step(&mut mqtt, closed(now, connection, Some("unreachable")));
        assert_eq!(deadline(&out), Some(now + 10_000));
        let out = step(&mut mqtt, configure(now, "other.test", PASSWORD, office()));
        let connection = opens(&out)[0];
        let out = step(&mut mqtt, closed(now, connection, Some("unreachable")));
        assert_eq!(deadline(&out), Some(now + 1_000));
    }

    #[test]
    fn resume_connects_at_once_and_resets_the_wait() {
        let mut mqtt = Mqtt::new();
        let connection = open_main(&mut mqtt, 0, office());
        let (connection, now) = fail_again(&mut mqtt, connection, 0, 6);
        let out = step(&mut mqtt, closed(now, connection, Some("unreachable")));
        assert_eq!(deadline(&out), Some(now + 30_000));
        let resumed = now + 5_000;
        let out = step(&mut mqtt, json!({"type": "resume", "now_ms": resumed}));
        let connection = opens(&out)[0];
        let out = step(&mut mqtt, closed(resumed, connection, Some("unreachable")));
        assert_eq!(deadline(&out), Some(resumed + 1_000));
    }

    #[test]
    fn suspend_disconnects_and_nothing_opens_until_resume() {
        let mut mqtt = Mqtt::new();
        let connection = connect_main(&mut mqtt, 0, office());
        let out = step(&mut mqtt, json!({"type": "suspend", "now_ms": 1_000}));
        assert_eq!(closes(&out), vec![connection]);
        assert!(sends(&out).contains(&vec![0xE0, 0x00]));
        assert_eq!(deadline(&out), None);
        let out = step(&mut mqtt, tick(50_000));
        assert!(opens(&out).is_empty());
        assert_eq!(deadline(&out), None);
        let out = step(&mut mqtt, json!({"type": "resume", "now_ms": 60_000}));
        assert_eq!(opens(&out), vec![connection + 1]);
        assert!(last_state(&out).expect("state")["error"].is_null());
    }

    #[test]
    fn a_disabled_configuration_stops_a_connected_session() {
        let mut mqtt = Mqtt::new();
        let connection = connect_main(&mut mqtt, 0, office());
        let out = step(
            &mut mqtt,
            configure_with(100, server(false, HOST), PASSWORD, office()),
        );
        assert!(opens(&out).is_empty());
        assert_eq!(closes(&out), vec![connection]);
        assert!(sends(&out).contains(&vec![0xE0, 0x00]));
        assert_eq!(last_state(&out).expect("state")["connection"], "disabled");
    }

    #[test]
    fn renaming_a_sensor_causes_no_effect() {
        let mut mqtt = Mqtt::new();
        connect_main(&mut mqtt, 0, office());
        let renamed = vec![sensor(
            "s-1",
            "Desk lamp",
            "zigbee/office",
            "zigbee/office/availability",
        )];
        let out = step(&mut mqtt, configure(100, HOST, PASSWORD, renamed));
        assert!(effects(&out).is_empty());
        assert_eq!(deadline(&out), Some(25_000));
    }

    #[test]
    fn values_are_waiting_after_a_reconnection() {
        let mut mqtt = Mqtt::new();
        let connection = connect_main(&mut mqtt, 0, office());
        let out = receive(
            &mut mqtt,
            connection,
            1_000,
            &publish("zigbee/office", br#"{"illuminance": 142}"#, false),
        );
        let state = last_state(&out).expect("state");
        assert_eq!(state["values"][0]["status"], "ok");
        assert_eq!(state["values"][0]["value"], 142.0);
        let out = step(&mut mqtt, closed(2_000, connection, None));
        assert_eq!(
            last_state(&out).expect("state")["values"][0]["status"],
            "waiting"
        );
        let connection = opens(&step(&mut mqtt, tick(3_000)))[0];
        step(&mut mqtt, opened(3_000, connection));
        let out = receive(&mut mqtt, connection, 3_000, &connack(0));
        assert_eq!(
            last_state(&out).expect("state")["values"][0]["status"],
            "waiting"
        );
    }

    #[test]
    fn retained_messages_are_not_live() {
        let mut mqtt = Mqtt::new();
        let connection = connect_main(&mut mqtt, 0, office());
        let out = receive(
            &mut mqtt,
            connection,
            1_000,
            &publish("zigbee/office", br#"{"illuminance": 142}"#, true),
        );
        let value = last_state(&out).expect("state")["values"][0].clone();
        assert_eq!(value["value"], 142.0);
        assert_eq!(value["live"], false);
        let out = receive(
            &mut mqtt,
            connection,
            2_000,
            &publish("zigbee/office", br#"{"illuminance": 143}"#, false),
        );
        assert_eq!(last_state(&out).expect("state")["values"][0]["live"], true);
    }

    #[test]
    fn received_at_is_null_until_a_message_arrives_on_the_sensor_topic() {
        let mut mqtt = Mqtt::new();
        let connection = open_main(&mut mqtt, 0, office());
        let out = receive(&mut mqtt, connection, 0, &connack(0));
        assert!(last_state(&out).expect("state")["values"][0]["received_at_ms"].is_null());
        let out = receive(
            &mut mqtt,
            connection,
            1_000,
            &publish("zigbee/office", br#"{"illuminance": 142}"#, false),
        );
        assert_eq!(
            last_state(&out).expect("state")["values"][0]["received_at_ms"],
            1_000
        );
    }

    #[test]
    fn a_change_of_received_at_alone_is_emitted_only_a_second_after_the_last_emission() {
        let mut mqtt = Mqtt::new();
        let connection = connect_main(&mut mqtt, 0, office());
        // The value changes at 1000 ms, which is emitted at once and is the last emission.
        let out = receive(
            &mut mqtt,
            connection,
            1_000,
            &publish("zigbee/office", br#"{"illuminance": 142}"#, false),
        );
        assert_eq!(
            last_state(&out).expect("state")["values"][0]["received_at_ms"],
            1_000
        );
        // The same value 500 ms later: only received_at_ms moved, and a second has not passed.
        let out = receive(
            &mut mqtt,
            connection,
            1_500,
            &publish("zigbee/office", br#"{"illuminance": 142}"#, false),
        );
        assert!(of_type(&out, "submit_command").is_empty());
        assert_eq!(deadline(&out), Some(2_000));
        let out = step(&mut mqtt, tick(1_999));
        assert!(of_type(&out, "submit_command").is_empty());
        // At 2000 ms a second has passed since the emission at 1000 ms, so the newer time goes out.
        let out = step(&mut mqtt, tick(2_000));
        assert_eq!(
            last_state(&out).expect("state")["values"][0]["received_at_ms"],
            1_500
        );
    }

    #[test]
    fn a_numeric_change_within_a_second_waits_and_a_status_change_is_sent_at_once() {
        let mut mqtt = Mqtt::new();
        let connection = connect_main(&mut mqtt, 0, office());
        receive(
            &mut mqtt,
            connection,
            1_000,
            &publish("zigbee/office", br#"{"illuminance": 142}"#, false),
        );
        // 100 ms after the emission at 1000 ms, a numeric change waits until 2000 ms.
        let out = receive(
            &mut mqtt,
            connection,
            1_100,
            &publish("zigbee/office", br#"{"illuminance": 150}"#, false),
        );
        assert!(of_type(&out, "submit_command").is_empty());
        assert_eq!(deadline(&out), Some(2_000));
        // A status change is sent at once, and it carries the latest value.
        let out = receive(
            &mut mqtt,
            connection,
            1_200,
            &publish("zigbee/office/availability", b"offline", true),
        );
        let state = last_state(&out).expect("state");
        assert_eq!(state["values"][0]["status"], "offline");
        assert_eq!(state["values"][0]["received_at_ms"], 1_100);
    }

    #[test]
    fn a_burst_of_numeric_changes_is_sent_at_once_and_then_once_a_second_later_with_the_last_value()
    {
        let mut mqtt = Mqtt::new();
        let connection = connect_main(&mut mqtt, 0, office());
        // The first reading is a status change: it is sent at once and starts the second.
        receive(
            &mut mqtt,
            connection,
            1_000,
            &publish("zigbee/office", br#"{"illuminance": 142}"#, false),
        );
        // Two seconds later, a numeric change is sent at once.
        let out = receive(
            &mut mqtt,
            connection,
            3_000,
            &publish("zigbee/office", br#"{"illuminance": 150}"#, false),
        );
        assert_eq!(
            last_state(&out).expect("state")["values"][0]["value"],
            150.0
        );
        // The rest of the burst falls within a second of that emission, so it waits until 4000 ms.
        for (now, lux) in [(3_100, 160), (3_200, 170)] {
            let payload = format!(r#"{{"illuminance": {lux}}}"#);
            let out = receive(
                &mut mqtt,
                connection,
                now,
                &publish("zigbee/office", payload.as_bytes(), false),
            );
            assert!(of_type(&out, "submit_command").is_empty(), "at {now} ms");
            assert_eq!(deadline(&out), Some(4_000), "at {now} ms");
        }
        let out = step(&mut mqtt, tick(3_999));
        assert!(of_type(&out, "submit_command").is_empty());
        let out = step(&mut mqtt, tick(4_000));
        assert_eq!(of_type(&out, "submit_command").len(), 1);
        assert_eq!(
            last_state(&out).expect("state")["values"][0]["value"],
            170.0
        );
    }

    #[test]
    fn a_boolean_change_is_sent_at_once_within_a_second() {
        let mut mqtt = Mqtt::new();
        let desk = json!({
            "id": "p-1", "name": "Desk", "kind": "boolean", "topic": "zigbee/desk",
            "field": "/occupancy", "availability_topic": "", "present": "true", "absent": "false"
        });
        let connection = connect_main(&mut mqtt, 0, vec![desk]);
        receive(
            &mut mqtt,
            connection,
            1_000,
            &publish("zigbee/desk", br#"{"occupancy": true}"#, false),
        );
        let out = receive(
            &mut mqtt,
            connection,
            1_100,
            &publish("zigbee/desk", br#"{"occupancy": false}"#, false),
        );
        let value = last_state(&out).expect("state")["values"][0].clone();
        assert_eq!(value["value"], false);
        assert_eq!(value["live"], true);
    }

    #[test]
    fn a_refused_availability_topic_makes_its_sensor_invalid_and_keeps_the_connection() {
        let mut mqtt = Mqtt::new();
        let connection = open_main(&mut mqtt, 0, office());
        receive(&mut mqtt, connection, 0, &connack(0));
        // Filters in order: zigbee/office, zigbee/office/availability.
        let out = receive(&mut mqtt, connection, 0, &suback(1, &[0x00, 0x80]));
        let state = last_state(&out).expect("state");
        assert_eq!(state["connection"], "connected");
        assert_eq!(state["error"], "subscribe_denied");
        assert_eq!(state["values"][0]["status"], "invalid");
        assert!(closes(&out).is_empty());
    }

    #[test]
    fn received_at_is_forgotten_when_the_connection_ends() {
        let mut mqtt = Mqtt::new();
        let connection = connect_main(&mut mqtt, 0, office());
        receive(
            &mut mqtt,
            connection,
            1_000,
            &publish("zigbee/office", br#"{"illuminance": 142}"#, false),
        );
        let out = step(&mut mqtt, closed(2_000, connection, None));
        assert!(last_state(&out).expect("state")["values"][0]["received_at_ms"].is_null());
    }

    #[test]
    fn availability_offline_and_online() {
        let mut mqtt = Mqtt::new();
        let connection = connect_main(&mut mqtt, 0, office());
        receive(
            &mut mqtt,
            connection,
            1_000,
            &publish("zigbee/office", br#"{"illuminance": 142}"#, false),
        );
        let out = receive(
            &mut mqtt,
            connection,
            2_000,
            &publish("zigbee/office/availability", b"offline", true),
        );
        let value = last_state(&out).expect("state")["values"][0].clone();
        assert_eq!(value["status"], "offline");
        assert!(value["value"].is_null());
        assert_eq!(value["live"], false);
        let out = receive(
            &mut mqtt,
            connection,
            3_000,
            &publish(
                "zigbee/office/availability",
                br#"{"state": "online"}"#,
                true,
            ),
        );
        let value = last_state(&out).expect("state")["values"][0].clone();
        assert_eq!(value["status"], "ok");
        assert_eq!(value["value"], 142.0);
        assert_eq!(value["live"], false);
    }

    #[test]
    fn a_denied_topic_makes_its_sensors_invalid_and_keeps_the_connection() {
        let mut mqtt = Mqtt::new();
        let items = vec![
            sensor(
                "s-1",
                "Office",
                "zigbee/office",
                "zigbee/office/availability",
            ),
            sensor("s-2", "Desk", "zigbee/desk", ""),
        ];
        let connection = open_main(&mut mqtt, 0, items);
        receive(&mut mqtt, connection, 0, &connack(0));
        // Filters in order: zigbee/desk, zigbee/office, zigbee/office/availability.
        let out = receive(&mut mqtt, connection, 0, &suback(1, &[0x80, 0, 0]));
        let state = last_state(&out).expect("state");
        assert_eq!(state["connection"], "connected");
        assert_eq!(state["error"], "subscribe_denied");
        assert_eq!(state["values"][0]["status"], "waiting");
        assert_eq!(state["values"][1]["status"], "invalid");
        assert!(closes(&out).is_empty());
    }

    #[test]
    fn a_denied_browse_subscription_is_reported_by_the_browse_list_only() {
        let mut mqtt = Mqtt::new();
        connect_main(&mut mqtt, 0, office());
        let out = step(&mut mqtt, browse_start(10, HOST, PASSWORD));
        let connection = opens(&out)[0];
        step(&mut mqtt, opened(10, connection));
        receive(&mut mqtt, connection, 10, &connack(0));
        receive(&mut mqtt, connection, 10, &suback(1, &[0x80]));
        let out = step(&mut mqtt, json!({"type": "browse_list", "now_ms": 20}));
        assert_eq!(out["browse"]["state"], "connected");
        assert_eq!(out["browse"]["error"], "subscribe_denied");
        assert!(of_type(&out, "submit_command").is_empty());
    }

    #[test]
    fn a_message_over_64_kib_makes_its_sensor_invalid() {
        let mut mqtt = Mqtt::new();
        let connection = connect_main(&mut mqtt, 0, office());
        let out = receive(
            &mut mqtt,
            connection,
            1_000,
            &publish("zigbee/office", br#"{"illuminance": 142}"#, false),
        );
        assert_eq!(
            last_state(&out).expect("state")["values"][0]["status"],
            "ok"
        );
        let payload = format!(r#"{{"illuminance": 1{}}}"#, " ".repeat(65_536));
        let out = receive(
            &mut mqtt,
            connection,
            2_000,
            &publish("zigbee/office", payload.as_bytes(), false),
        );
        let value = last_state(&out).expect("state")["values"][0].clone();
        assert_eq!(value["status"], "invalid");
        assert!(value["value"].is_null());
    }

    #[test]
    fn stale_connection_numbers_are_ignored() {
        let mut mqtt = Mqtt::new();
        let old = open_main(&mut mqtt, 0, office());
        let new = open_with(&mut mqtt, configure(100, "other.test", PASSWORD, office()));
        assert!(new > old);
        let out = step(&mut mqtt, opened(200, old));
        assert!(effects(&out).is_empty());
        let out = receive(&mut mqtt, old, 200, &connack(0));
        assert!(effects(&out).is_empty());
        let out = step(&mut mqtt, closed(200, old, Some("closed")));
        assert!(effects(&out).is_empty());
        let out = receive(&mut mqtt, new, 300, &connack(0));
        assert_eq!(last_state(&out).expect("state")["connection"], "connected");
    }

    #[test]
    fn browse_lists_topics_without_changing_sensor_state_and_forgets_them_on_stop() {
        let mut mqtt = Mqtt::new();
        connect_main(&mut mqtt, 0, office());
        let out = step(&mut mqtt, browse_start(100, HOST, PASSWORD));
        let connection = opens(&out)[0];
        step(&mut mqtt, opened(100, connection));
        receive(&mut mqtt, connection, 100, &connack(0));
        let out = receive(
            &mut mqtt,
            connection,
            200,
            &publish("zigbee/lux", br#"{"lux": 5}"#, true),
        );
        assert!(of_type(&out, "submit_command").is_empty());
        let out = step(&mut mqtt, json!({"type": "browse_list", "now_ms": 300}));
        assert_eq!(out["browse"]["state"], "connected");
        assert_eq!(out["browse"]["topics"][0]["topic"], "zigbee/lux");
        assert_eq!(out["browse"]["topics"][0]["fields"][0]["field"], "/lux");
        assert_eq!(out["browse"]["topics"][0]["retained"], true);
        assert_eq!(out["browse"]["topics"][0]["received_at_ms"], 200);
        let out = step(&mut mqtt, json!({"type": "browse_stop", "now_ms": 400}));
        assert_eq!(closes(&out), vec![connection]);
        assert!(sends(&out).contains(&vec![0xE0, 0x00]));
        let out = step(&mut mqtt, json!({"type": "browse_list", "now_ms": 500}));
        assert_eq!(out["browse"]["state"], "disabled");
        assert_eq!(out["browse"]["topics"], json!([]));
    }

    #[test]
    fn browse_start_keeps_a_session_with_the_same_server_and_password() {
        let mut mqtt = Mqtt::new();
        let out = step(&mut mqtt, browse_start(0, HOST, PASSWORD));
        let first = opens(&out)[0];
        let out = step(&mut mqtt, browse_start(10, HOST, PASSWORD));
        assert!(effects(&out).is_empty());
        let out = step(&mut mqtt, browse_start(20, HOST, "other"));
        assert_eq!(closes(&out), vec![first]);
        assert_eq!(opens(&out), vec![first + 1]);
    }

    #[test]
    fn no_sent_packet_is_a_publish() {
        let mut mqtt = Mqtt::new();
        let mut packets = Vec::new();
        let out = step(&mut mqtt, configure(0, HOST, PASSWORD, office()));
        let connection = opens(&out)[0];
        packets.extend(sends(&out));
        let out = step(&mut mqtt, opened(0, connection));
        packets.extend(sends(&out));
        let out = receive(&mut mqtt, connection, 0, &connack(0));
        packets.extend(sends(&out));
        let out = step(&mut mqtt, tick(25_000));
        packets.extend(sends(&out));
        let out = step(
            &mut mqtt,
            configure(30_000, "other.test", PASSWORD, office()),
        );
        packets.extend(sends(&out));
        let out = step(&mut mqtt, json!({"type": "suspend", "now_ms": 31_000}));
        packets.extend(sends(&out));
        assert!(!packets.is_empty());
        assert!(packets.iter().all(|packet| packet[0] & 0xF0 != 0x30));
    }

    #[test]
    fn error_messages_never_contain_the_password_or_the_host() {
        let mut mqtt = Mqtt::new();
        let error = try_step(
            &mut mqtt,
            configure(
                0,
                "bad host.secret-host.example",
                "hunter2-secret",
                office(),
            ),
        )
        .expect_err("the host has a space");
        let text = error.to_string();
        assert!(!text.contains("hunter2"));
        assert!(!text.contains("secret-host"));

        let error = try_step(
            &mut mqtt,
            json!({"type": "configure", "now_ms": 0, "server": server(true, HOST),
                   "password": 4_242_424_242u64, "items": []}),
        )
        .expect_err("the password is not text");
        assert!(!error.to_string().contains("4242"));
    }

    #[test]
    fn rejected_events_change_nothing_and_time_never_moves_backward() {
        let mut mqtt = Mqtt::new();
        step(&mut mqtt, configure(1_000, HOST, PASSWORD, office()));
        assert!(try_step(
            &mut mqtt,
            json!({"type": "tick", "now_ms": 900_000, "extra": 1})
        )
        .is_err());
        assert!(try_step(&mut mqtt, json!({"type": "nothing", "now_ms": 900_000})).is_err());
        assert!(try_step(&mut mqtt, configure(900_000, "", PASSWORD, vec![])).is_err());
        let out = step(&mut mqtt, json!({"type": "suspend", "now_ms": 500}));
        assert_eq!(last_state(&out).expect("state")["at_ms"], 1_000);
    }

    #[test]
    fn input_limits_are_enforced() {
        let mut mqtt = Mqtt::new();
        let big = vec![b' '; MAX_EVENT_BYTES + 1];
        assert!(matches!(
            mqtt.step(&big),
            Err(StepError::InputTooLarge { .. })
        ));
        let long = "x".repeat(513);
        assert!(matches!(
            try_step(&mut mqtt, configure(0, HOST, &long, vec![])),
            Err(StepError::InputTooLarge { .. })
        ));
        let data = vec![0u8; MAX_DATA_BYTES + 1];
        assert!(matches!(
            mqtt.receive(1, 0, &data),
            Err(StepError::InputTooLarge { .. })
        ));
    }

    #[test]
    fn packets_out_of_order_and_malformed_packets_fail_as_protocol_errors() {
        let mut mqtt = Mqtt::new();
        let connection = open_main(&mut mqtt, 0, office());
        let out = receive(&mut mqtt, connection, 0, &PINGRESP);
        assert_eq!(closes(&out), vec![connection]);
        assert_eq!(last_state(&out).expect("state")["error"], "protocol");
        assert_eq!(deadline(&out), Some(1_000));

        let mut mqtt = Mqtt::new();
        let connection = connect_main(&mut mqtt, 0, office());
        let out = receive(&mut mqtt, connection, 0, &connack(0));
        assert_eq!(closes(&out), vec![connection]);
        assert_eq!(last_state(&out).expect("state")["error"], "protocol");

        let mut mqtt = Mqtt::new();
        let connection = open_main(&mut mqtt, 0, office());
        let out = receive(&mut mqtt, connection, 0, &[0x40, 0x00]);
        assert_eq!(closes(&out), vec![connection]);
        assert_eq!(last_state(&out).expect("state")["error"], "protocol");
    }

    #[test]
    fn connect_and_connack_deadlines() {
        let mut mqtt = Mqtt::new();
        let out = step(&mut mqtt, configure(0, HOST, PASSWORD, office()));
        let connection = opens(&out)[0];
        let out = step(&mut mqtt, tick(15_000));
        assert_eq!(closes(&out), vec![connection]);
        assert_eq!(deadline(&out), Some(16_000));
        let out = step(&mut mqtt, tick(16_000));
        let connection = opens(&out)[0];
        step(&mut mqtt, opened(16_100, connection));
        let out = step(&mut mqtt, tick(26_100));
        assert_eq!(closes(&out), vec![connection]);
        assert_eq!(last_state(&out).expect("state")["error"], "closed");
        // The second failure in a row waits 2 s.
        assert_eq!(deadline(&out), Some(28_100));
    }

    #[test]
    fn the_two_sessions_have_different_random_client_ids() {
        let mut mqtt = Mqtt::new();
        let out = step(&mut mqtt, configure(0, HOST, PASSWORD, office()));
        let main = opens(&out)[0];
        let main_connect = sends(&step(&mut mqtt, opened(0, main))).remove(0);
        let out = step(&mut mqtt, browse_start(0, HOST, PASSWORD));
        let browse = opens(&out)[0];
        let browse_connect = sends(&step(&mut mqtt, opened(0, browse))).remove(0);

        let main_id = client_id(&main_connect);
        let browse_id = client_id(&browse_connect);
        assert_ne!(main_id, browse_id);
        for id in [&main_id, &browse_id] {
            assert_eq!(id.len(), 20, "{id}");
            assert!(id.starts_with("telaviva"));
            assert!(id[8..]
                .bytes()
                .all(|byte| byte.is_ascii_digit() || (b'a'..=b'f').contains(&byte)));
        }
    }

    #[test]
    fn mqtt_is_send() {
        fn assert_send<T: Send>() {}
        assert_send::<Mqtt>();
    }
}

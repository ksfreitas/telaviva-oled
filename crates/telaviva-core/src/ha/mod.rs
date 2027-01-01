//! Home Assistant sensor sources: a client of the WebSocket API as a state machine. The main session
//! subscribes to the chosen entities and reports their states; the browse session reads the entity
//! list once, for the add-sensor dialog and the connection test. The machine does no I/O and reads
//! no clock: the shell opens each WebSocket, reports its events, passes the time in and performs the
//! effects in order. The rules are in specs/archived/home-assistant-sensors/contracts.md.

pub(crate) mod browse;
mod session;
pub(crate) mod url;

use self::browse::Browser;
use self::session::{Numbers, Purpose, SensorReading, Session, State};
use crate::sensors::settings::{SensorItem, SensorSettings, ServerSettings};
use crate::sensors::SensorValue;
use crate::strict_json::parse_object;
use serde::Deserialize;
use serde_json::{json, Value};

pub use crate::strict_json::StepError;

/// Largest accepted event, in bytes.
pub const MAX_EVENT_BYTES: usize = 64 * 1024;
/// Largest accepted WebSocket text message, in bytes.
pub const MAX_DATA_BYTES: usize = 16 * 1024 * 1024;
/// Largest accepted access token, in bytes.
const MAX_TOKEN_BYTES: usize = 2048;
/// Least time between two sensor_state commands that differ only in received_at_ms.
const RECEIVED_AT_INTERVAL_MS: u64 = 1_000;

/// The per-handle state of the Home Assistant sessions: the main session that reads the sensors,
/// and the optional browse session that lists the entities. One instance backs one handle; the
/// caller serializes calls.
pub struct Ha {
    last_now: u64,
    numbers: Numbers,
    suspended: bool,
    /// True once a configure was accepted; sensor_state is reported from then on.
    configured: bool,
    main: Session,
    browse: Option<Session>,
    last_emitted: Option<Emitted>,
}

impl Default for Ha {
    fn default() -> Self {
        Self::new()
    }
}

impl Ha {
    /// An idle handle: both sessions disabled, nothing configured, not suspended.
    pub fn new() -> Self {
        Self {
            last_now: 0,
            numbers: Numbers::default(),
            suspended: false,
            configured: false,
            main: Session::new(Purpose::Sensors(Vec::new())),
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
        let normalized = match &event {
            Event::NormalizeUrl { text, .. } => url::normalize(text),
            _ => None,
        };
        let effects = self.apply(now, event);
        let browse = wants_browse.then(|| self.browse_json());
        Ok(self.render(now, effects, browse, normalized))
    }

    /// Feeds one complete WebSocket text message received on one connection and renders the
    /// result.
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
        let mut effects =
            self.with_owner(connection, |session| session.receive(now, connection, data));
        effects.extend(self.lift_refusal(now));
        Ok(self.render(now, effects, None, None))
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
                token,
                items,
                ..
            } => {
                self.configured = true;
                self.main
                    .configure(now, &mut self.numbers, self.suspended, server, token, items)
            }
            Event::BrowseStart { url, token, .. } => self.browse_start(now, url, token),
            Event::BrowseStop { .. } => self
                .browse
                .take()
                .map_or_else(Vec::new, |mut session| session.stop()),
            Event::BrowseList { .. } | Event::NormalizeUrl { .. } => Vec::new(),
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

    /// Starts the browse session, or keeps a running test of the same address and token. Otherwise
    /// the old session stops, its list is cleared, and the new one opens.
    fn browse_start(&mut self, now: u64, url: String, token: String) -> Vec<Effect> {
        let server = ServerSettings { enabled: true, url };
        if self
            .browse
            .as_ref()
            .is_some_and(|session| session.is_connecting_with(&server, &token))
        {
            return Vec::new();
        }
        let mut session = self
            .browse
            .take()
            .unwrap_or_else(|| Session::new(Purpose::Browse(Browser::default())));
        session.clear_browser();
        session.forget_refusal();
        session.install(server, token);
        let effects = session.restart(now, &mut self.numbers, self.suspended);
        self.browse = Some(session);
        effects
    }

    /// A browse test that the server accepted lifts the refusal of the main session when both use
    /// the same address and token.
    fn lift_refusal(&mut self, now: u64) -> Vec<Effect> {
        let Some((server, token)) = self.browse.as_mut().and_then(Session::take_accepted) else {
            return Vec::new();
        };
        self.main
            .lift_refusal(now, &mut self.numbers, self.suspended, &server, &token)
    }

    fn tick(&mut self, now: u64) -> Vec<Effect> {
        let mut effects = self.main.tick(now, &mut self.numbers, self.suspended);
        if let Some(browse) = self.browse.as_mut() {
            effects.extend(browse.tick(now, &mut self.numbers, self.suspended));
        }
        effects
    }

    /// Stops both sessions' sockets. A browse list that is still being read fails.
    fn suspend(&mut self) -> Vec<Effect> {
        self.suspended = true;
        let mut effects = self.main.suspend();
        if let Some(browse) = self.browse.as_mut() {
            effects.extend(browse.suspend());
        }
        effects
    }

    /// Wakes the main session, which reconnects at once with its failure history cleared. A
    /// refused token still does not connect.
    fn resume(&mut self, now: u64) -> Vec<Effect> {
        self.suspended = false;
        self.main.restart(now, &mut self.numbers, false)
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
        let (truncated, entities) = browser.map_or((false, Vec::new()), |list| {
            (list.truncated(), list.entities())
        });
        json!({
            "state": browse_state_name(state),
            "error": error,
            "truncated": truncated,
            "entities": entities,
        })
    }

    /// Renders one result. The sensor_state is appended only when it changed.
    fn render(
        &mut self,
        now: u64,
        mut effects: Vec<Effect>,
        browse: Option<Value>,
        url: Option<String>,
    ) -> String {
        effects.extend(self.sensor_state(now));
        json!({
            "effects": effects.iter().map(Effect::render).collect::<Vec<Value>>(),
            "next_deadline_ms": self.next_deadline(),
            "browse": browse,
            "url": url,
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

/// The state name of the browse answer. A session that ended without a list is `failed`.
fn browse_state_name(state: State) -> &'static str {
    match state {
        State::Disabled => "disabled",
        State::Connecting => "connecting",
        State::Connected => "connected",
        State::Disconnected => "failed",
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
    /// Open a WebSocket to `url`, which is the normalized address with `ws` or `wss` and the API
    /// path.
    Open {
        connection: u64,
        url: String,
    },
    /// Send one text message on the connection.
    Send {
        connection: u64,
        text: String,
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
            Effect::Open { connection, url } => {
                json!({"type": "open", "connection": connection, "url": url})
            }
            Effect::Send { connection, text } => {
                json!({"type": "send", "connection": connection, "text": text})
            }
            Effect::Close { connection } => json!({"type": "close", "connection": connection}),
            Effect::SubmitCommand { command } => {
                json!({"type": "submit_command", "command_json": command.to_string()})
            }
        }
    }
}

/// An event from the shell. Unknown fields and unknown types are rejected.
#[derive(Deserialize)]
#[serde(tag = "type", rename_all = "snake_case", deny_unknown_fields)]
enum Event {
    Configure {
        now_ms: u64,
        server: ServerSettings,
        token: String,
        items: Vec<SensorItem>,
    },
    BrowseStart {
        now_ms: u64,
        url: String,
        token: String,
    },
    BrowseStop {
        now_ms: u64,
    },
    BrowseList {
        now_ms: u64,
    },
    NormalizeUrl {
        now_ms: u64,
        text: String,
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
            | Event::NormalizeUrl { now_ms, .. }
            | Event::Opened { now_ms, .. }
            | Event::Closed { now_ms, .. }
            | Event::Tick { now_ms }
            | Event::Suspend { now_ms }
            | Event::Resume { now_ms } => *now_ms,
        }
    }

    /// Checks the values that the settings and the token limit. Messages never echo input.
    fn check(&self) -> Result<(), StepError> {
        match self {
            Event::Configure {
                server,
                token,
                items,
                ..
            } => {
                check_token(token)?;
                check_settings(server, items)
            }
            Event::BrowseStart { url, token, .. } => {
                check_token(token)?;
                check_address(url)
            }
            _ => Ok(()),
        }
    }
}

fn check_token(token: &str) -> Result<(), StepError> {
    if token.len() > MAX_TOKEN_BYTES {
        return Err(StepError::InputTooLarge {
            length: token.len(),
            limit: MAX_TOKEN_BYTES,
        });
    }
    Ok(())
}

/// The address of a browse test must already be normalized; the shells normalize what the user
/// types with the `normalize_url` event.
fn check_address(url: &str) -> Result<(), StepError> {
    if !url::is_normalized(url) {
        return Err(StepError::InvalidField {
            field: "url",
            expected: "a normalized Home Assistant address",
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
        expected: "valid Home Assistant sensor settings",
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

    const URL: &str = "http://ha.test:8123";
    const WS: &str = "ws://ha.test:8123/api/websocket";
    const TOKEN: &str = "token-secret";

    fn parse(text: &str) -> Value {
        serde_json::from_str(text).expect("the output is JSON")
    }

    fn step(ha: &mut Ha, event: Value) -> Value {
        parse(
            &ha.step(event.to_string().as_bytes())
                .expect("the event is accepted"),
        )
    }

    fn try_step(ha: &mut Ha, event: Value) -> Result<Value, StepError> {
        ha.step(event.to_string().as_bytes())
            .map(|text| parse(&text))
    }

    fn receive(ha: &mut Ha, connection: u64, now_ms: u64, message: Value) -> Value {
        receive_bytes(ha, connection, now_ms, message.to_string().as_bytes())
    }

    fn receive_bytes(ha: &mut Ha, connection: u64, now_ms: u64, data: &[u8]) -> Value {
        parse(
            &ha.receive(connection, now_ms, data)
                .expect("the bytes are accepted"),
        )
    }

    fn server(enabled: bool, url: &str) -> Value {
        json!({"enabled": enabled, "url": url})
    }

    fn sensor(id: &str, name: &str, kind: &str, entity_id: &str) -> Value {
        json!({"id": id, "name": name, "kind": kind, "entity_id": entity_id})
    }

    fn lux() -> Vec<Value> {
        vec![sensor(
            "s-1",
            "Office",
            "numeric",
            "sensor.office_illuminance",
        )]
    }

    fn configure(now: u64, url: &str, token: &str, items: Vec<Value>) -> Value {
        json!({"type": "configure", "now_ms": now, "server": server(true, url),
               "token": token, "items": items})
    }

    fn browse_start(now: u64, url: &str, token: &str) -> Value {
        json!({"type": "browse_start", "now_ms": now, "url": url, "token": token})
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

    fn auth_required() -> Value {
        json!({"type": "auth_required", "ha_version": "2027.1.0"})
    }

    fn auth_ok() -> Value {
        json!({"type": "auth_ok", "ha_version": "2027.1.0"})
    }

    fn auth_invalid() -> Value {
        json!({"type": "auth_invalid", "message": "Invalid access token"})
    }

    fn subscription_ok(id: u64) -> Value {
        json!({"id": id, "type": "result", "success": true, "result": null})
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

    /// The parsed text of every message that the output sends.
    fn sent(out: &Value) -> Vec<Value> {
        of_type(out, "send")
            .iter()
            .map(|effect| parse(effect["text"].as_str().unwrap_or_default()))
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

    /// The sensor entries of the last sensor_state in the output.
    fn values(out: &Value) -> Vec<Value> {
        last_state(out).map_or_else(Vec::new, |state| {
            state["values"].as_array().cloned().unwrap_or_default()
        })
    }

    fn value_by_id(values: &[Value], id: &str) -> Value {
        values
            .iter()
            .find(|value| value["id"] == id)
            .cloned()
            .unwrap_or(Value::Null)
    }

    /// The current reading of a sensor, as the snapshot shows it.
    fn reading(ha: &Ha, id: &str) -> Value {
        ha.main
            .sensor_readings()
            .iter()
            .find(|entry| entry.id == id)
            .map_or(Value::Null, sensor_json)
    }

    /// Configures the main session and answers the open request. Returns the connection number.
    fn open_main(ha: &mut Ha, now: u64, items: Vec<Value>) -> u64 {
        let out = step(ha, configure(now, URL, TOKEN, items));
        let connection = opens(&out)[0];
        step(ha, opened(now, connection));
        connection
    }

    /// Opens the main session and completes its handshake and subscription.
    fn connect_main(ha: &mut Ha, now: u64, items: Vec<Value>) -> u64 {
        let has_items = !items.is_empty();
        let connection = open_main(ha, now, items);
        receive(ha, connection, now, auth_required());
        receive(ha, connection, now, auth_ok());
        if has_items {
            receive(ha, connection, now, subscription_ok(1));
        }
        connection
    }

    /// The type of every message the output sends, in order.
    fn sent_types(out: &Value) -> Vec<String> {
        sent(out)
            .iter()
            .filter_map(|message| message["type"].as_str().map(str::to_owned))
            .collect()
    }

    #[test]
    fn disabled_and_empty_addresses_open_nothing() {
        let mut ha = Ha::new();
        let out = step(
            &mut ha,
            json!({"type": "configure", "now_ms": 0, "server": server(false, URL),
                   "token": TOKEN, "items": lux()}),
        );
        assert!(opens(&out).is_empty());
        assert!(try_step(&mut ha, configure(0, "", TOKEN, vec![])).is_err());
        assert!(try_step(&mut ha, browse_start(0, "host", TOKEN)).is_err());
        let out = step(&mut ha, json!({"type": "browse_list", "now_ms": 0}));
        assert_eq!(out["browse"]["state"], "disabled");
        assert!(out["url"].is_null());
    }

    #[test]
    fn the_socket_opens_at_the_websocket_address_and_the_server_speaks_first() {
        let mut ha = Ha::new();
        let out = step(&mut ha, configure(0, URL, TOKEN, lux()));
        let connection = opens(&out)[0];
        assert_eq!(of_type(&out, "open")[0]["url"], WS);
        let out = step(&mut ha, opened(0, connection));
        assert!(
            sent(&out).is_empty(),
            "nothing is sent before auth_required"
        );
        let out = receive(&mut ha, connection, 0, auth_required());
        assert_eq!(
            sent(&out),
            vec![json!({"type": "auth", "access_token": TOKEN})]
        );
    }

    #[test]
    fn auth_ok_subscribes_to_the_sorted_unique_entities_with_ids_from_one() {
        let mut ha = Ha::new();
        let items = vec![
            sensor("s-1", "B", "numeric", "sensor.b"),
            sensor("s-2", "A", "numeric", "sensor.a"),
            sensor("s-3", "A again", "numeric", "sensor.a"),
        ];
        let connection = open_main(&mut ha, 0, items);
        receive(&mut ha, connection, 0, auth_required());
        let out = receive(&mut ha, connection, 0, auth_ok());
        assert_eq!(
            sent(&out),
            vec![
                json!({"id": 1, "type": "subscribe_entities", "entity_ids": ["sensor.a", "sensor.b"]})
            ]
        );
        assert_eq!(last_state(&out).expect("state")["connection"], "connected");
    }

    #[test]
    fn no_sensor_means_no_subscription_and_only_auth_and_ping_are_sent() {
        let mut ha = Ha::new();
        let connection = open_main(&mut ha, 0, vec![]);
        let mut all = sent_types(&receive(&mut ha, connection, 0, auth_required()));
        all.extend(sent_types(&receive(&mut ha, connection, 0, auth_ok())));
        all.extend(sent_types(&step(&mut ha, tick(30_000))));
        all.extend(sent_types(&receive(
            &mut ha,
            connection,
            30_000,
            json!({"id": 1, "type": "pong"}),
        )));
        assert_eq!(all, vec!["auth", "ping"]);
    }

    #[test]
    fn a_snapshot_is_not_live_and_an_entity_it_does_not_list_is_offline() {
        let mut ha = Ha::new();
        let items = vec![
            sensor("s-1", "Office", "numeric", "sensor.office_illuminance"),
            sensor("s-2", "Desk", "boolean", "binary_sensor.desk"),
            sensor("s-3", "Missing", "numeric", "sensor.missing"),
        ];
        let connection = connect_main(&mut ha, 0, items);
        let out = receive(
            &mut ha,
            connection,
            1_000,
            json!({"type": "event", "id": 1, "event": {
                "a": {
                    "sensor.office_illuminance": {"s": "142", "a": {}},
                    "binary_sensor.desk": {"s": "on", "a": {}}
                },
                "c": {}, "r": []}}),
        );
        let entries = values(&out);
        let office = value_by_id(&entries, "s-1");
        assert_eq!(office["status"], "ok");
        assert_eq!(office["value"], 142.0);
        assert_eq!(office["live"], false);
        assert_eq!(office["received_at_ms"], 1_000);
        assert_eq!(value_by_id(&entries, "s-2")["value"], true);
        assert_eq!(value_by_id(&entries, "s-2")["live"], false);
        assert_eq!(value_by_id(&entries, "s-3")["status"], "offline");
        assert_eq!(value_by_id(&entries, "s-3")["received_at_ms"], Value::Null);
    }

    #[test]
    fn a_change_makes_the_state_live_and_a_removed_entity_is_offline() {
        let mut ha = Ha::new();
        let items = vec![
            sensor("s-1", "Office", "numeric", "sensor.office_illuminance"),
            sensor("s-2", "Desk", "boolean", "binary_sensor.desk"),
        ];
        let connection = connect_main(&mut ha, 0, items);
        receive(
            &mut ha,
            connection,
            1_000,
            json!({"type": "event", "id": 1, "event": {
                "a": {"sensor.office_illuminance": {"s": "142"}, "binary_sensor.desk": {"s": "on"}},
                "c": {}, "r": []}}),
        );
        receive(
            &mut ha,
            connection,
            2_000,
            json!({"type": "event", "id": 1, "event": {
                "c": {"binary_sensor.desk": {"+": {"s": "off"}}}}}),
        );
        assert_eq!(reading(&ha, "s-2")["value"], false);
        assert_eq!(reading(&ha, "s-2")["live"], true);
        assert_eq!(reading(&ha, "s-2")["received_at_ms"], 2_000);

        // The same text again is not a change: the entity is not live, but its time moves.
        receive(
            &mut ha,
            connection,
            2_500,
            json!({"type": "event", "id": 1, "event": {
                "c": {"binary_sensor.desk": {"+": {"s": "off"}}}}}),
        );
        assert_eq!(reading(&ha, "s-2")["live"], false);
        assert_eq!(reading(&ha, "s-2")["received_at_ms"], 2_500);

        // An attribute-only change carries no state and moves nothing.
        receive(
            &mut ha,
            connection,
            3_000,
            json!({"type": "event", "id": 1, "event": {
                "c": {"sensor.office_illuminance": {"+": {"a": {"x": 1}}}}}}),
        );
        assert_eq!(reading(&ha, "s-1")["received_at_ms"], 1_000);

        let out = receive(
            &mut ha,
            connection,
            4_000,
            json!({"type": "event", "id": 1, "event": {"r": ["sensor.office_illuminance"]}}),
        );
        assert_eq!(value_by_id(&values(&out), "s-1")["status"], "offline");
    }

    #[test]
    fn state_texts_are_read_as_the_table_of_the_contract_says() {
        let mut ha = Ha::new();
        let items = vec![
            sensor("n", "Number", "numeric", "sensor.n"),
            sensor("b", "Switch", "boolean", "binary_sensor.b"),
            sensor("p", "Person", "boolean", "person.p"),
        ];
        let connection = connect_main(&mut ha, 0, items);
        let mut now = 1_000;
        let mut change = |ha: &mut Ha, entity: &str, text: &str| {
            now += 2_000;
            receive(
                ha,
                connection,
                now,
                json!({"type": "event", "id": 1, "event": {
                    "c": {entity: {"+": {"s": text}}}}}),
            );
        };
        let cases = [
            ("sensor.n", "n", "unavailable", "offline", Value::Null),
            ("sensor.n", "n", "unknown", "waiting", Value::Null),
            ("sensor.n", "n", "", "waiting", Value::Null),
            ("sensor.n", "n", "nan", "invalid", Value::Null),
            ("sensor.n", "n", "12 kg", "invalid", Value::Null),
            ("sensor.n", "n", "12", "ok", json!(12.0)),
            ("binary_sensor.b", "b", "on", "ok", json!(true)),
            ("binary_sensor.b", "b", "maybe", "invalid", Value::Null),
            ("binary_sensor.b", "b", "off", "ok", json!(false)),
            ("person.p", "p", "home", "ok", json!(true)),
            ("person.p", "p", "not_home", "ok", json!(false)),
            ("person.p", "p", "zone", "ok", json!(false)),
            ("person.p", "p", "unknown", "waiting", Value::Null),
        ];
        for (entity, id, text, status, value) in cases {
            change(&mut ha, entity, text);
            let current = reading(&ha, id);
            assert_eq!(current["status"], status, "{entity} = {text:?}");
            assert_eq!(current["value"], value, "{entity} = {text:?}");
        }
    }

    #[test]
    fn a_refused_subscription_closes_and_retries_after_five_minutes() {
        let mut ha = Ha::new();
        let connection = open_main(&mut ha, 0, lux());
        receive(&mut ha, connection, 0, auth_required());
        receive(&mut ha, connection, 0, auth_ok());
        let out = receive(
            &mut ha,
            connection,
            0,
            json!({"id": 1, "type": "result", "success": false,
                   "error": {"code": "unauthorized", "message": "no access"}}),
        );
        assert_eq!(closes(&out), vec![connection]);
        assert_eq!(
            last_state(&out).expect("state")["error"],
            "subscribe_denied"
        );
        assert_eq!(deadline(&out), Some(300_000));
    }

    #[test]
    fn a_refused_token_never_retries_until_the_configuration_changes() {
        let mut ha = Ha::new();
        let connection = open_main(&mut ha, 0, lux());
        receive(&mut ha, connection, 0, auth_required());
        let out = receive(&mut ha, connection, 0, auth_invalid());
        assert_eq!(closes(&out), vec![connection]);
        assert_eq!(last_state(&out).expect("state")["error"], "auth");
        assert_eq!(deadline(&out), None);

        let out = step(&mut ha, tick(600_000));
        assert!(opens(&out).is_empty());
        let out = step(&mut ha, json!({"type": "resume", "now_ms": 600_001}));
        assert!(opens(&out).is_empty());
        assert_eq!(ha.main.error(), Some("auth"));
        // Other sensors with the same address and token are not a new configuration.
        let out = step(
            &mut ha,
            configure(
                600_002,
                URL,
                TOKEN,
                vec![sensor("s-2", "Desk", "boolean", "binary_sensor.desk")],
            ),
        );
        assert!(opens(&out).is_empty());
        // A new token is.
        let out = step(&mut ha, configure(600_003, URL, "another-token", lux()));
        assert_eq!(opens(&out).len(), 1);
    }

    #[test]
    fn a_refused_token_is_not_sent_again_when_the_connection_is_switched_off_and_on() {
        let mut ha = Ha::new();
        let connection = open_main(&mut ha, 0, lux());
        receive(&mut ha, connection, 0, auth_required());
        receive(&mut ha, connection, 0, auth_invalid());
        // Switching the connection off sends a blank token, as both shells do.
        let out = step(
            &mut ha,
            json!({"type": "configure", "now_ms": 1_000, "server": server(false, URL),
                   "token": "", "items": lux()}),
        );
        assert!(opens(&out).is_empty());
        assert_eq!(last_state(&out).expect("state")["connection"], "disabled");
        // Switching it on sends the stored token again, which the server refused: no attempt.
        let out = step(&mut ha, configure(2_000, URL, TOKEN, lux()));
        assert!(opens(&out).is_empty(), "the refused token is not sent");
        assert_eq!(last_state(&out).expect("state")["error"], "auth");
        let out = step(&mut ha, tick(600_000));
        assert!(opens(&out).is_empty());
    }

    #[test]
    fn an_empty_token_opens_nothing() {
        let mut ha = Ha::new();
        let out = step(&mut ha, configure(0, URL, "", lux()));
        assert!(opens(&out).is_empty());
        assert_eq!(last_state(&out).expect("state")["error"], "auth");
        assert_eq!(deadline(&out), None);
    }

    #[test]
    fn a_browse_test_that_succeeds_lifts_the_refusal_of_the_main_session() {
        let mut ha = Ha::new();
        let connection = open_main(&mut ha, 0, lux());
        receive(&mut ha, connection, 0, auth_required());
        receive(&mut ha, connection, 0, auth_invalid());

        let out = step(&mut ha, browse_start(100, URL, TOKEN));
        let test = opens(&out)[0];
        step(&mut ha, opened(100, test));
        receive(&mut ha, test, 100, auth_required());
        let out = receive(&mut ha, test, 100, auth_ok());
        assert_eq!(opens(&out).len(), 1, "the main session connects again");
        assert_ne!(opens(&out)[0], test);
        assert!(sent_types(&out).contains(&"get_states".to_owned()));
    }

    #[test]
    fn a_refused_browse_test_changes_nothing_for_the_main_session() {
        let mut ha = Ha::new();
        let connection = open_main(&mut ha, 0, lux());
        receive(&mut ha, connection, 0, auth_required());
        receive(&mut ha, connection, 0, auth_invalid());
        let out = step(&mut ha, browse_start(100, URL, "wrong"));
        let test = opens(&out)[0];
        step(&mut ha, opened(100, test));
        receive(&mut ha, test, 100, auth_required());
        let out = receive(&mut ha, test, 100, auth_invalid());
        assert!(opens(&out).is_empty());
        assert_eq!(ha.main.error(), Some("auth"));
        let out = step(&mut ha, json!({"type": "browse_list", "now_ms": 200}));
        assert_eq!(out["browse"]["state"], "failed");
        assert_eq!(out["browse"]["error"], "auth");
        assert_eq!(out["browse"]["entities"], json!([]));
        let out = step(&mut ha, tick(100_000));
        assert!(opens(&out).is_empty(), "a failed test is not retried");
    }

    #[test]
    fn switching_the_connection_off_closes_the_open_session_and_nothing_reopens_it() {
        let mut ha = Ha::new();
        let connection = connect_main(&mut ha, 0, lux());
        let out = step(
            &mut ha,
            json!({"type": "configure", "now_ms": 100, "server": server(false, URL),
                   "token": "", "items": lux()}),
        );
        assert_eq!(closes(&out), vec![connection]);
        assert_eq!(last_state(&out).expect("state")["connection"], "disabled");
        let out = step(&mut ha, tick(60_000));
        assert!(opens(&out).is_empty());
        let out = step(&mut ha, json!({"type": "resume", "now_ms": 60_001}));
        assert!(opens(&out).is_empty());
    }

    #[test]
    fn a_refused_token_does_not_block_a_configuration_with_another_address() {
        let mut ha = Ha::new();
        let connection = open_main(&mut ha, 0, lux());
        receive(&mut ha, connection, 0, auth_required());
        receive(&mut ha, connection, 0, auth_invalid());
        let out = step(
            &mut ha,
            configure(1_000, "http://other.test:8123", TOKEN, lux()),
        );
        assert_eq!(opens(&out).len(), 1);
    }

    #[test]
    fn a_browse_test_that_never_connects_fails_at_the_connect_timeout_without_a_retry() {
        let mut ha = Ha::new();
        let test = opens(&step(&mut ha, browse_start(0, URL, TOKEN)))[0];
        let out = step(&mut ha, tick(15_000));
        assert_eq!(closes(&out), vec![test]);
        let out = step(&mut ha, json!({"type": "browse_list", "now_ms": 15_001}));
        assert_eq!(out["browse"]["state"], "failed");
        assert_eq!(out["browse"]["error"], "unreachable");
        let out = step(&mut ha, tick(100_000));
        assert!(opens(&out).is_empty(), "a failed test is not retried");
    }

    #[test]
    fn a_browse_list_cut_off_during_get_states_fails_without_a_retry() {
        let mut ha = Ha::new();
        let test = opens(&step(&mut ha, browse_start(0, URL, TOKEN)))[0];
        step(&mut ha, opened(0, test));
        receive(&mut ha, test, 0, auth_required());
        let out = receive(&mut ha, test, 0, auth_ok());
        assert_eq!(sent(&out), vec![json!({"id": 1, "type": "get_states"})]);
        let out = step(&mut ha, closed(10, test, Some("closed")));
        assert!(opens(&out).is_empty());
        let out = step(&mut ha, json!({"type": "browse_list", "now_ms": 11}));
        assert_eq!(out["browse"]["state"], "failed");
        assert_eq!(out["browse"]["error"], "closed");
        assert_eq!(out["browse"]["entities"], json!([]));
        let out = step(&mut ha, tick(100_000));
        assert!(opens(&out).is_empty());
    }

    #[test]
    fn a_browse_test_with_an_empty_token_opens_nothing_and_reports_auth() {
        let mut ha = Ha::new();
        let out = step(&mut ha, browse_start(0, URL, ""));
        assert!(opens(&out).is_empty());
        let out = step(&mut ha, json!({"type": "browse_list", "now_ms": 1}));
        assert_eq!(out["browse"]["state"], "failed");
        assert_eq!(out["browse"]["error"], "auth");
        let out = step(&mut ha, tick(100_000));
        assert!(opens(&out).is_empty());
    }

    #[test]
    fn keep_alive_pings_after_30_seconds_of_silence_and_a_missed_pong_closes() {
        let mut ha = Ha::new();
        let connection = connect_main(&mut ha, 0, lux());
        let out = step(&mut ha, tick(30_000));
        assert_eq!(sent(&out), vec![json!({"id": 2, "type": "ping"})]);
        assert_eq!(deadline(&out), Some(40_000));
        let out = receive(
            &mut ha,
            connection,
            31_000,
            json!({"id": 2, "type": "pong"}),
        );
        assert_eq!(deadline(&out), Some(61_000));
        let out = step(&mut ha, tick(61_000));
        assert_eq!(sent(&out), vec![json!({"id": 3, "type": "ping"})]);
        let out = step(&mut ha, tick(71_000));
        assert_eq!(closes(&out), vec![connection]);
        assert_eq!(last_state(&out).expect("state")["error"], "closed");
        assert_eq!(deadline(&out), Some(72_000));
    }

    #[test]
    fn messages_that_break_the_protocol_close_with_protocol() {
        let mut ha = Ha::new();
        let connection = open_main(&mut ha, 0, lux());
        let out = receive_bytes(&mut ha, connection, 0, b"not json");
        assert_eq!(closes(&out), vec![connection]);
        assert_eq!(last_state(&out).expect("state")["error"], "protocol");

        // Each case needs a fresh connection: a configure with the same settings connects nothing.
        let mut ha = Ha::new();
        let connection = open_main(&mut ha, 10, lux());
        receive(&mut ha, connection, 10, auth_required());
        let out = receive(&mut ha, connection, 10, json!([{"type": "auth_ok"}]));
        assert_eq!(last_state(&out).expect("state")["error"], "protocol");

        let mut ha = Ha::new();
        let connection = open_main(&mut ha, 20, lux());
        receive(&mut ha, connection, 20, auth_required());
        receive(&mut ha, connection, 20, auth_ok());
        let out = receive(&mut ha, connection, 20, auth_required());
        assert_eq!(closes(&out), vec![connection]);
        assert_eq!(last_state(&out).expect("state")["error"], "protocol");
    }

    #[test]
    fn unknown_message_types_are_ignored() {
        let mut ha = Ha::new();
        let connection = connect_main(&mut ha, 0, lux());
        let out = receive(&mut ha, connection, 0, json!({"type": "something_new"}));
        assert!(closes(&out).is_empty());
        assert!(effects(&out).is_empty());
    }

    /// The wait after each failure, for the given failure codes, in order.
    fn waits_after(code: &str, failures: usize) -> Vec<u64> {
        let mut ha = Ha::new();
        let mut connection = open_main(&mut ha, 0, lux());
        let mut now = 0;
        let mut waits = Vec::new();
        for _ in 0..failures {
            let out = step(&mut ha, closed(now, connection, Some(code)));
            let due = deadline(&out).expect("a retry is pending");
            waits.push(due - now);
            now = due;
            connection = opens(&step(&mut ha, tick(now)))[0];
        }
        waits
    }

    #[test]
    fn retries_wait_1_2_5_10_20_then_30_seconds_and_resolution_errors_too() {
        assert_eq!(
            waits_after("unreachable", 7),
            vec![1_000, 2_000, 5_000, 10_000, 20_000, 30_000, 30_000]
        );
        assert_eq!(waits_after("host_not_found", 1), vec![1_000]);
        assert_eq!(waits_after("tls_untrusted", 2), vec![300_000, 300_000]);
        assert_eq!(waits_after("tls_failed", 1), vec![300_000]);
    }

    #[test]
    fn a_connection_that_lasted_a_minute_resets_the_retry_wait() {
        let mut ha = Ha::new();
        let mut connection = open_main(&mut ha, 0, lux());
        let mut now = 0;
        for delay in [1_000, 2_000] {
            step(&mut ha, closed(now, connection, Some("unreachable")));
            now += delay;
            connection = opens(&step(&mut ha, tick(now)))[0];
            step(&mut ha, opened(now, connection));
        }
        receive(&mut ha, connection, now, auth_required());
        receive(&mut ha, connection, now, auth_ok());
        let closed_at = now + 60_000;
        let out = step(&mut ha, closed(closed_at, connection, None));
        assert_eq!(deadline(&out), Some(closed_at + 1_000));
    }

    #[test]
    fn a_changed_configuration_connects_at_once_and_a_rename_keeps_the_connection() {
        let mut ha = Ha::new();
        let connection = connect_main(&mut ha, 0, lux());
        let renamed = vec![sensor(
            "s-1",
            "Desk lamp",
            "numeric",
            "sensor.office_illuminance",
        )];
        let out = step(&mut ha, configure(100, URL, TOKEN, renamed));
        assert!(effects(&out).is_empty());
        let out = step(
            &mut ha,
            configure(
                200,
                URL,
                TOKEN,
                vec![sensor("s-1", "Desk lamp", "numeric", "sensor.other")],
            ),
        );
        assert_eq!(closes(&out), vec![connection]);
        assert_eq!(opens(&out).len(), 1);
    }

    #[test]
    fn suspend_disconnects_and_resume_reconnects_unless_the_token_was_refused() {
        let mut ha = Ha::new();
        let connection = connect_main(&mut ha, 0, lux());
        let out = step(&mut ha, json!({"type": "suspend", "now_ms": 1_000}));
        assert_eq!(closes(&out), vec![connection]);
        let out = step(&mut ha, tick(50_000));
        assert!(opens(&out).is_empty());
        let out = step(&mut ha, json!({"type": "resume", "now_ms": 60_000}));
        assert_eq!(opens(&out), vec![connection + 1]);
    }

    #[test]
    fn a_browse_list_is_read_once_and_the_socket_closes() {
        let mut ha = Ha::new();
        let out = step(&mut ha, browse_start(0, URL, TOKEN));
        let test = opens(&out)[0];
        step(&mut ha, opened(0, test));
        receive(&mut ha, test, 0, auth_required());
        let out = receive(&mut ha, test, 0, auth_ok());
        assert_eq!(sent(&out), vec![json!({"id": 1, "type": "get_states"})]);
        let out = step(&mut ha, json!({"type": "browse_list", "now_ms": 10}));
        assert_eq!(out["browse"]["state"], "connecting");

        let out = receive(
            &mut ha,
            test,
            20,
            json!({"id": 1, "type": "result", "success": true, "result": [
                {"entity_id": "light.kitchen", "state": "on", "attributes": {}},
                {"entity_id": "sensor.office_illuminance", "state": "52",
                 "attributes": {"friendly_name": "Office light", "device_class": "illuminance", "unit_of_measurement": "lx"}},
                {"entity_id": "binary_sensor.desk", "state": "on",
                 "attributes": {"friendly_name": "Desk radar", "device_class": "occupancy"}}
            ]}),
        );
        assert_eq!(closes(&out), vec![test]);
        assert_eq!(deadline(&out), None);
        let out = step(&mut ha, json!({"type": "browse_list", "now_ms": 30}));
        assert_eq!(out["browse"]["state"], "connected");
        assert_eq!(out["browse"]["truncated"], false);
        let ids: Vec<Value> = out["browse"]["entities"]
            .as_array()
            .expect("a list")
            .iter()
            .map(|entity| entity["entity_id"].clone())
            .collect();
        assert_eq!(
            ids,
            vec![
                json!("binary_sensor.desk"),
                json!("sensor.office_illuminance")
            ]
        );
        assert_eq!(out["browse"]["entities"][1]["unit"], "lx");

        let out = step(&mut ha, tick(100_000));
        assert!(opens(&out).is_empty(), "a finished list is not read again");
    }

    #[test]
    fn a_browse_list_that_is_refused_or_cut_off_fails_without_a_retry() {
        let mut ha = Ha::new();
        let out = step(&mut ha, browse_start(0, URL, TOKEN));
        let test = opens(&out)[0];
        step(&mut ha, opened(0, test));
        receive(&mut ha, test, 0, auth_required());
        receive(&mut ha, test, 0, auth_ok());
        let out = receive(
            &mut ha,
            test,
            0,
            json!({"id": 1, "type": "result", "success": false, "error": {"code": "unauthorized"}}),
        );
        assert_eq!(closes(&out), vec![test]);
        let out = step(&mut ha, json!({"type": "browse_list", "now_ms": 1}));
        assert_eq!(out["browse"]["state"], "failed");
        assert_eq!(out["browse"]["error"], "subscribe_denied");
        let out = step(&mut ha, tick(100_000));
        assert!(opens(&out).is_empty());
    }

    #[test]
    fn a_browse_that_is_connecting_is_kept_and_a_new_one_restarts_it() {
        let mut ha = Ha::new();
        let first = opens(&step(&mut ha, browse_start(0, URL, TOKEN)))[0];
        let out = step(&mut ha, browse_start(10, URL, TOKEN));
        assert!(effects(&out).is_empty());
        let out = step(&mut ha, browse_start(20, URL, "other"));
        assert_eq!(closes(&out), vec![first]);
        assert_eq!(opens(&out), vec![first + 1]);
    }

    #[test]
    fn browse_stop_forgets_the_list_and_closes_the_socket() {
        let mut ha = Ha::new();
        let test = opens(&step(&mut ha, browse_start(0, URL, TOKEN)))[0];
        let out = step(&mut ha, json!({"type": "browse_stop", "now_ms": 5}));
        assert_eq!(closes(&out), vec![test]);
        let out = step(&mut ha, json!({"type": "browse_list", "now_ms": 6}));
        assert_eq!(out["browse"]["state"], "disabled");
        assert_eq!(out["browse"]["entities"], json!([]));
    }

    #[test]
    fn normalize_url_returns_the_address_or_null() {
        let mut ha = Ha::new();
        let out = step(
            &mut ha,
            json!({"type": "normalize_url", "now_ms": 0, "text": " HTTP://Ha.Test/ "}),
        );
        assert_eq!(out["url"], "http://ha.test");
        let out = step(
            &mut ha,
            json!({"type": "normalize_url", "now_ms": 0, "text": "ws://ha.test"}),
        );
        assert!(out["url"].is_null());
    }

    #[test]
    fn errors_never_echo_the_address_or_the_token() {
        let mut ha = Ha::new();
        let error = try_step(
            &mut ha,
            configure(0, "http://user:hunter2@bad host", "token-9", lux()),
        )
        .expect_err("the address is refused");
        let text = error.to_string();
        assert!(!text.contains("hunter2"));
        assert!(!text.contains("bad host"));
        assert!(!text.contains("token-9"));
        let error = try_step(
            &mut ha,
            json!({"type": "configure", "now_ms": 0, "server": server(true, URL),
                   "token": 4_242_424_242u64, "items": []}),
        )
        .expect_err("the token is not text");
        assert!(!error.to_string().contains("4242"));
    }

    #[test]
    fn input_limits_are_enforced() {
        let mut ha = Ha::new();
        let big = vec![b' '; MAX_EVENT_BYTES + 1];
        assert!(matches!(
            ha.step(&big),
            Err(StepError::InputTooLarge { .. })
        ));
        let long = "x".repeat(MAX_TOKEN_BYTES + 1);
        assert!(matches!(
            try_step(&mut ha, configure(0, URL, &long, vec![])),
            Err(StepError::InputTooLarge { .. })
        ));
        let exact = "x".repeat(MAX_TOKEN_BYTES);
        assert!(try_step(&mut ha, configure(0, URL, &exact, vec![])).is_ok());
        let data = vec![0u8; MAX_DATA_BYTES + 1];
        assert!(matches!(
            ha.receive(1, 0, &data),
            Err(StepError::InputTooLarge { .. })
        ));
    }

    #[test]
    fn stale_connection_numbers_are_ignored() {
        let mut ha = Ha::new();
        let old = open_main(&mut ha, 0, lux());
        let out = step(&mut ha, configure(100, "http://other.test", TOKEN, lux()));
        let new = opens(&out)[0];
        assert!(new > old);
        let out = step(&mut ha, opened(200, old));
        assert!(effects(&out).is_empty());
        let out = receive(&mut ha, old, 200, auth_required());
        assert!(effects(&out).is_empty());
        let out = step(&mut ha, closed(200, old, Some("closed")));
        assert!(effects(&out).is_empty());
        step(&mut ha, opened(300, new));
        let out = receive(&mut ha, new, 300, auth_required());
        assert_eq!(sent(&out)[0]["type"], "auth");
    }

    #[test]
    fn a_numeric_change_within_a_second_waits_and_a_status_change_is_sent_at_once() {
        let mut ha = Ha::new();
        let connection = connect_main(&mut ha, 0, lux());
        // A change to live makes the first reading at once; the next numeric change waits.
        receive(
            &mut ha,
            connection,
            1_000,
            json!({"type": "event", "id": 1, "event": {"c": {"sensor.office_illuminance": {"+": {"s": "142"}}}}}),
        );
        let out = receive(
            &mut ha,
            connection,
            1_100,
            json!({"type": "event", "id": 1, "event": {"c": {"sensor.office_illuminance": {"+": {"s": "150"}}}}}),
        );
        assert!(of_type(&out, "submit_command").is_empty());
        assert_eq!(deadline(&out), Some(2_000));
        let out = receive(
            &mut ha,
            connection,
            1_200,
            json!({"type": "event", "id": 1, "event": {"c": {"sensor.office_illuminance": {"+": {"s": "unavailable"}}}}}),
        );
        assert_eq!(value_by_id(&values(&out), "s-1")["status"], "offline");
    }

    #[test]
    fn the_main_and_browse_sessions_never_share_a_connection_number() {
        let mut ha = Ha::new();
        let main = opens(&step(&mut ha, configure(0, URL, TOKEN, lux())))[0];
        let test = opens(&step(&mut ha, browse_start(0, URL, TOKEN)))[0];
        assert_ne!(main, test);
        let out = step(&mut ha, json!({"type": "tick", "now_ms": 0}));
        assert!(effects(&out).is_empty());
    }

    #[test]
    fn the_removed_mqtt_fields_are_rejected() {
        let mut ha = Ha::new();
        let old_server =
            json!({"enabled": false, "host": "h", "port": 1883, "username": "", "tls": false});
        assert!(try_step(
            &mut ha,
            json!({"type": "configure", "now_ms": 0, "server": old_server, "token": "", "items": []}),
        )
        .is_err());
        let old_item = json!({"id": "s-1", "name": "Office", "kind": "numeric", "topic": "zigbee/office", "field": "/lux"});
        assert!(try_step(&mut ha, configure(0, URL, TOKEN, vec![old_item])).is_err());
    }
}

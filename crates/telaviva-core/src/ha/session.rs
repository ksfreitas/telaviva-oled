//! One Home Assistant session as a state machine: the connection lifecycle, the handshake, the
//! keep-alive, the retries, the subscription that feeds the sensor states, and the one-shot entity
//! list. Events arrive as method calls and effects leave as values. Nothing here opens a socket or
//! reads a clock; the caller passes the time in. The protocol is in
//! specs/archived/home-assistant-sensors/contracts.md (Home Assistant protocol and Errors).

use super::browse::Browser;
use super::url;
use super::Effect;
use crate::sensors::settings::{entity_domain, SensorItem, SensorKind, ServerSettings};
use crate::sensors::SensorValue;
use serde_json::{json, Map, Value};
use std::collections::BTreeSet;

/// From the open request to the shell's report that the socket is open.
const CONNECT_TIMEOUT_MS: u64 = 15_000;
/// From the report that the socket is open to the server's auth_ok.
const HELLO_TIMEOUT_MS: u64 = 10_000;
/// Silence from the server after which the session pings it.
const KEEP_ALIVE_MS: u64 = 30_000;
/// Time allowed for an answer to a ping.
const PONG_TIMEOUT_MS: u64 = 10_000;
/// A connection that lasted this long resets the retry wait.
const STABLE_MS: u64 = 60_000;
/// Retry wait for failures that a new attempt is unlikely to fix quickly.
const SLOW_RETRY_MS: u64 = 300_000;

/// Issues connection numbers. One counter serves every session, and a number is never reused.
pub(super) struct Numbers {
    next: u64,
}

impl Default for Numbers {
    fn default() -> Self {
        Self { next: 1 }
    }
}

impl Numbers {
    pub(super) fn issue(&mut self) -> u64 {
        let number = self.next;
        self.next = self.next.saturating_add(1);
        number
    }
}

/// The connection state that the shells see.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(super) enum State {
    Disabled,
    Connecting,
    Connected,
    Disconnected,
}

impl State {
    pub(super) fn as_str(self) -> &'static str {
        match self {
            State::Disabled => "disabled",
            State::Connecting => "connecting",
            State::Connected => "connected",
            State::Disconnected => "disconnected",
        }
    }
}

/// The status of one sensor in the snapshot.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(super) enum Status {
    Ok,
    Waiting,
    Offline,
    Invalid,
}

impl Status {
    pub(super) fn as_str(self) -> &'static str {
        match self {
            Status::Ok => "ok",
            Status::Waiting => "waiting",
            Status::Offline => "offline",
            Status::Invalid => "invalid",
        }
    }
}

/// One sensor's entry in the snapshot. The value is set only when the status is `Ok`.
#[derive(Debug, PartialEq)]
pub(super) struct SensorReading {
    pub(super) id: String,
    pub(super) status: Status,
    pub(super) value: Option<SensorValue>,
    pub(super) live: bool,
    /// Time of the last message that carried the entity's state in this connection, if any.
    pub(super) received_at_ms: Option<u64>,
}

/// What a session is for: the sensors of the main session, or the entity list of the browse one.
pub(super) enum Purpose {
    Sensors(Vec<ItemState>),
    Browse(Browser),
}

/// A configured sensor and what its entity said since the current connection was made.
pub(super) struct ItemState {
    item: SensorItem,
    last: Last,
    /// The state text last received on this connection. None before the first one.
    text: Option<String>,
    live: bool,
    received_at: Option<u64>,
}

/// What the entity's state says, before the status is decided.
#[derive(Clone, Copy, Debug, PartialEq)]
enum Last {
    /// Nothing usable yet: never reported, or `unknown` or empty.
    Nothing,
    /// The entity is `unavailable`, absent from the subscription, or removed.
    Offline,
    /// The state is not a usable value.
    Invalid,
    /// The state is a usable value.
    Read(SensorValue),
}

impl ItemState {
    fn new(item: SensorItem) -> Self {
        Self {
            item,
            last: Last::Nothing,
            text: None,
            live: false,
            received_at: None,
        }
    }

    fn reset(&mut self) {
        self.last = Last::Nothing;
        self.text = None;
        self.live = false;
        self.received_at = None;
    }

    /// Applies a state text, or a missing one (None) which is not usable. `live` is true only for
    /// a change that a `c` message made. `received_at` moves in every case.
    fn set_state(&mut self, text: Option<&str>, now: u64, live: bool) {
        match text {
            Some(text) => {
                self.last = classify(&self.item, text);
                self.text = Some(text.to_owned());
                self.live = live;
            }
            None => {
                self.last = Last::Invalid;
                self.text = None;
                self.live = false;
            }
        }
        self.received_at = Some(now);
    }

    /// The entity is absent from the subscription or was removed from it. Its state is forgotten.
    fn set_offline(&mut self) {
        self.last = Last::Offline;
        self.text = None;
        self.live = false;
    }
}

/// Reads a state text for the sensor's kind. `unavailable` is offline, `unknown` and empty are
/// waiting, and anything else is read as the kind requires.
fn classify(item: &SensorItem, text: &str) -> Last {
    match text {
        "unavailable" => Last::Offline,
        "unknown" | "" => Last::Nothing,
        _ => match item.kind {
            SensorKind::Numeric => match text.parse::<f64>() {
                Ok(number) if number.is_finite() => Last::Read(SensorValue::Number(number)),
                _ => Last::Invalid,
            },
            SensorKind::Boolean => match boolean_of(&item.entity_id, text) {
                Some(flag) => Last::Read(SensorValue::Boolean(flag)),
                None => Last::Invalid,
            },
        },
    }
}

/// The presence of a boolean entity. `person` and `device_tracker` are present only at `home`;
/// `binary_sensor` and `input_boolean` read `on` and `off`.
fn boolean_of(entity_id: &str, text: &str) -> Option<bool> {
    match entity_domain(entity_id)? {
        "person" | "device_tracker" => Some(text == "home"),
        _ => match text {
            "on" => Some(true),
            "off" => Some(false),
            _ => None,
        },
    }
}

/// Where a connection is in the handshake.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Phase {
    /// The open request is out; the shell has not reported the socket ready.
    Opening,
    /// The socket is ready; the server's auth_required is awaited.
    Hello,
    /// The token is sent; auth_ok or auth_invalid is awaited.
    Auth,
    /// Authenticated: the session reads requests' results, events and pongs.
    Ready,
}

/// The WebSocket of a session, from its open request until it ends.
struct Connection {
    id: u64,
    phase: Phase,
    /// The ID of the next message on this connection. IDs start at 1.
    next_id: u64,
    /// The ID of the one request whose result the session reads.
    request: Option<u64>,
    /// True once the first event of the subscription was read.
    snapshot_read: bool,
}

impl Connection {
    fn new(id: u64) -> Self {
        Self {
            id,
            phase: Phase::Opening,
            next_id: 1,
            request: None,
            snapshot_read: false,
        }
    }
}

/// The pending deadlines of a session. Each is an absolute time in milliseconds.
#[derive(Default)]
struct Deadlines {
    handshake: Option<u64>,
    next_ping: Option<u64>,
    pong: Option<u64>,
    retry: Option<u64>,
}

impl Deadlines {
    fn next(&self) -> Option<u64> {
        [self.handshake, self.next_ping, self.pong, self.retry]
            .into_iter()
            .flatten()
            .min()
    }
}

/// One session. The main session holds the sensors; the browse session holds the entity list.
pub(super) struct Session {
    server: ServerSettings,
    token: String,
    purpose: Purpose,
    state: State,
    error: Option<&'static str>,
    attempt: u32,
    connected_since: Option<u64>,
    connection: Option<Connection>,
    deadlines: Deadlines,
    /// The (address, token) pair that the server refused, or None. It is kept apart from `enabled`,
    /// so that switching the connection off and on, which sends a blank token while off, does not
    /// send the refused token again. No retry follows for this pair until the configuration changes
    /// or a test with it succeeds.
    refused: Option<(String, String)>,
    /// Set when the server accepted the token of a browse session. The driver reads it once.
    accepted: bool,
}

impl Session {
    /// A disabled session with no server. Nothing opens until it is configured.
    pub(super) fn new(purpose: Purpose) -> Self {
        Self {
            server: ServerSettings::default(),
            token: String::new(),
            purpose,
            state: State::Disabled,
            error: None,
            attempt: 0,
            connected_since: None,
            connection: None,
            deadlines: Deadlines::default(),
            refused: None,
            accepted: false,
        }
    }

    pub(super) fn state(&self) -> State {
        self.state
    }

    pub(super) fn error(&self) -> Option<&'static str> {
        self.error
    }

    pub(super) fn browser(&self) -> Option<&Browser> {
        match &self.purpose {
            Purpose::Browse(browser) => Some(browser),
            Purpose::Sensors(_) => None,
        }
    }

    pub(super) fn clear_browser(&mut self) {
        if let Purpose::Browse(browser) = &mut self.purpose {
            *browser = Browser::default();
        }
    }

    pub(super) fn next_deadline(&self) -> Option<u64> {
        self.deadlines.next()
    }

    pub(super) fn owns(&self, connection: u64) -> bool {
        self.connection
            .as_ref()
            .is_some_and(|current| current.id == connection)
    }

    /// The sensors in configuration order, with their status and value. Empty for browse.
    pub(super) fn sensor_readings(&self) -> Vec<SensorReading> {
        match &self.purpose {
            Purpose::Sensors(states) => states.iter().map(reading_of).collect(),
            Purpose::Browse(_) => Vec::new(),
        }
    }

    fn is_active(&self) -> bool {
        self.server.enabled && !self.server.url.is_empty()
    }

    /// The browse session reads the list once and never retries.
    fn one_shot(&self) -> bool {
        matches!(self.purpose, Purpose::Browse(_))
    }

    fn phase(&self) -> Option<Phase> {
        self.connection.as_ref().map(|current| current.phase)
    }

    fn set_phase(&mut self, phase: Phase) {
        if let Some(current) = self.connection.as_mut() {
            current.phase = phase;
        }
    }

    /// True when the socket is open and the handshake has started. Events on other connections
    /// are ignored.
    fn opened(&self) -> bool {
        self.phase().is_some_and(|phase| phase != Phase::Opening)
    }

    fn same_config(&self, server: &ServerSettings, token: &str) -> bool {
        self.server == *server && self.token == token
    }

    /// True when the server refused this address and token, and nothing has forgotten that since.
    fn refuses(&self, url: &str, token: &str) -> bool {
        self.refused
            .as_ref()
            .is_some_and(|(refused_url, refused_token)| {
                refused_url.as_str() == url && refused_token == token
            })
    }

    /// Forgets a refused token. A browse test does this before it starts, so that it tries again.
    pub(super) fn forget_refusal(&mut self) {
        self.refused = None;
    }

    /// True while a browse session is reading the list for this configuration. A running test is
    /// kept, so that a repeated request does not restart it.
    pub(super) fn is_connecting_with(&self, server: &ServerSettings, token: &str) -> bool {
        self.state == State::Connecting && self.same_config(server, token)
    }

    /// Stores a new address and token. A refused token is not touched here: see `configure`.
    pub(super) fn install(&mut self, server: ServerSettings, token: String) {
        self.server = server;
        self.token = token;
    }

    /// Applies a new configuration of the main session. Only renamed sensors keep the connection.
    /// An enabled change of address or token clears a refused token. A switched-off configuration
    /// keeps it, since it carries a blank token, and so does a change that names the refused pair
    /// again. Changed sensors alone do not clear it.
    pub(super) fn configure(
        &mut self,
        now: u64,
        numbers: &mut Numbers,
        suspended: bool,
        server: ServerSettings,
        token: String,
        items: Vec<SensorItem>,
    ) -> Vec<Effect> {
        let same_config = self.same_config(&server, &token);
        if same_config && self.same_items(&items) {
            self.rename_items(items);
            return Vec::new();
        }
        if !same_config {
            if server.enabled && !self.refuses(&server.url, &token) {
                self.refused = None;
            }
            self.install(server, token);
        }
        self.replace_items(items);
        self.restart(now, numbers, suspended)
    }

    /// True when the sensors match in count, order, and every setting except the name.
    fn same_items(&self, items: &[SensorItem]) -> bool {
        match &self.purpose {
            Purpose::Sensors(states) => {
                states.len() == items.len()
                    && states
                        .iter()
                        .zip(items)
                        .all(|(state, item)| state.item.without_name() == item.without_name())
            }
            Purpose::Browse(_) => true,
        }
    }

    fn rename_items(&mut self, items: Vec<SensorItem>) {
        if let Purpose::Sensors(states) = &mut self.purpose {
            for (state, item) in states.iter_mut().zip(items) {
                state.item = item;
            }
        }
    }

    fn replace_items(&mut self, items: Vec<SensorItem>) {
        if let Purpose::Sensors(states) = &mut self.purpose {
            *states = items.into_iter().map(ItemState::new).collect();
        }
    }

    /// The entity IDs of the sensors, sorted and without repeats: the subscription's list.
    fn entity_ids(&self) -> Vec<String> {
        match &self.purpose {
            Purpose::Sensors(states) => states
                .iter()
                .map(|state| state.item.entity_id.clone())
                .collect::<BTreeSet<String>>()
                .into_iter()
                .collect(),
            Purpose::Browse(_) => Vec::new(),
        }
    }

    /// Closes the socket and forgets everything about the current connection.
    pub(super) fn stop(&mut self) -> Vec<Effect> {
        let effects = self.close_socket();
        self.connected_since = None;
        self.deadlines = Deadlines::default();
        self.reset_items();
        effects
    }

    /// The Close effect of the current socket, if there is one. The connection is forgotten.
    fn close_socket(&mut self) -> Vec<Effect> {
        self.connection
            .take()
            .map(|current| Effect::Close {
                connection: current.id,
            })
            .into_iter()
            .collect()
    }

    fn reset_items(&mut self) {
        if let Purpose::Sensors(states) = &mut self.purpose {
            states.iter_mut().for_each(ItemState::reset);
        }
    }

    /// Stops the current connection, clears the failure history and starts again. Used for a new
    /// configuration, for a wake and for a new browse session.
    pub(super) fn restart(
        &mut self,
        now: u64,
        numbers: &mut Numbers,
        suspended: bool,
    ) -> Vec<Effect> {
        let mut effects = self.stop();
        self.error = None;
        self.attempt = 0;
        effects.extend(self.start(now, numbers, suspended));
        effects
    }

    /// Stops the socket for sleep. Nothing opens until the next restart. A finished browse list
    /// stays; a browse that was still reading the list fails and is not resumed.
    pub(super) fn suspend(&mut self) -> Vec<Effect> {
        if self.one_shot() {
            if self.state != State::Connecting {
                return Vec::new();
            }
            let effects = self.stop();
            self.state = State::Disconnected;
            self.error = Some("closed");
            return effects;
        }
        let effects = self.stop();
        self.state = if self.is_active() {
            State::Disconnected
        } else {
            State::Disabled
        };
        effects
    }

    fn start(&mut self, now: u64, numbers: &mut Numbers, suspended: bool) -> Vec<Effect> {
        if !self.is_active() {
            self.state = State::Disabled;
            return Vec::new();
        }
        if suspended {
            self.state = State::Disconnected;
            return Vec::new();
        }
        if self.token.is_empty() || self.refuses(&self.server.url, &self.token) {
            // No attempt: the token is missing or was refused. Only a change or a test starts again.
            self.state = State::Disconnected;
            self.error = Some("auth");
            return Vec::new();
        }
        self.open(now, numbers)
    }

    fn open(&mut self, now: u64, numbers: &mut Numbers) -> Vec<Effect> {
        let connection = numbers.issue();
        self.connection = Some(Connection::new(connection));
        self.state = State::Connecting;
        self.deadlines.retry = None;
        self.deadlines.handshake = Some(now.saturating_add(CONNECT_TIMEOUT_MS));
        vec![Effect::Open {
            connection,
            url: url::websocket_address(&self.server.url),
        }]
    }

    /// The socket is ready. The server speaks first, so nothing is sent yet.
    pub(super) fn on_opened(&mut self, now: u64, connection: u64) -> Vec<Effect> {
        let Some(current) = self.connection.as_mut() else {
            return Vec::new();
        };
        if current.id != connection || current.phase != Phase::Opening {
            return Vec::new();
        }
        current.phase = Phase::Hello;
        self.deadlines.handshake = Some(now.saturating_add(HELLO_TIMEOUT_MS));
        Vec::new()
    }

    /// The socket failed or closed. A transport code that the table lists is kept; anything else
    /// becomes `unreachable` before the socket was ready and `closed` after.
    pub(super) fn on_closed(&mut self, now: u64, connection: u64, error: Option<&str>) {
        if !self.owns(connection) {
            return;
        }
        let fallback = if self.opened() {
            "closed"
        } else {
            "unreachable"
        };
        let code = error.and_then(transport_code).unwrap_or(fallback);
        self.fail(now, code);
    }

    /// Records a failure: no connection, every item waiting, and a retry scheduled unless the
    /// failure is final.
    fn fail(&mut self, now: u64, code: &'static str) {
        let stable = self
            .connected_since
            .take()
            .is_some_and(|since| now.saturating_sub(since) >= STABLE_MS);
        if stable {
            self.attempt = 0;
        }
        self.connection = None;
        self.deadlines = Deadlines::default();
        self.reset_items();
        self.state = State::Disconnected;
        self.error = Some(code);
        if self.one_shot() {
            return;
        }
        let Some(delay) = retry_delay_ms(code, self.attempt) else {
            return;
        };
        self.attempt = self.attempt.saturating_add(1);
        self.deadlines.retry = Some(now.saturating_add(delay));
    }

    /// Closes the current socket and records the failure.
    fn abort(&mut self, now: u64, code: &'static str) -> Vec<Effect> {
        let effects = self.close_socket();
        self.fail(now, code);
        effects
    }

    /// Feeds one complete text message received on a connection. A message that is not a JSON
    /// object with a known type in the expected phase closes the connection with `protocol`.
    pub(super) fn receive(&mut self, now: u64, connection: u64, data: &[u8]) -> Vec<Effect> {
        if !self.owns(connection) || !self.opened() {
            return Vec::new();
        }
        let Ok(message) = serde_json::from_slice::<Value>(data) else {
            return self.abort(now, "protocol");
        };
        self.touch(now);
        self.handle(now, &message)
    }

    /// Any message answers the keep-alive: the pong deadline is cleared and the ping is due after
    /// a quiet period of 30 s.
    fn touch(&mut self, now: u64) {
        self.deadlines.pong = None;
        if self.phase() == Some(Phase::Ready) {
            self.deadlines.next_ping = Some(now.saturating_add(KEEP_ALIVE_MS));
        }
    }

    fn handle(&mut self, now: u64, message: &Value) -> Vec<Effect> {
        let Some(kind) = message.get("type").and_then(Value::as_str) else {
            return self.abort(now, "protocol");
        };
        match (self.phase(), kind) {
            (Some(Phase::Hello), "auth_required") => self.send_auth(),
            (Some(Phase::Auth), "auth_ok") => self.on_auth_ok(now),
            (Some(Phase::Auth), "auth_invalid") => self.on_auth_invalid(now),
            (Some(Phase::Ready), "result") => self.on_result(now, message),
            (Some(Phase::Ready), "event") => self.on_event(now, message),
            (Some(Phase::Ready), "pong") => Vec::new(),
            (_, "auth_required" | "auth_ok" | "auth_invalid" | "result" | "event" | "pong") => {
                self.abort(now, "protocol")
            }
            // Other types are not part of the protocol that the session uses; they are ignored.
            _ => Vec::new(),
        }
    }

    fn send_auth(&mut self) -> Vec<Effect> {
        let Some(connection) = self.connection.as_ref().map(|current| current.id) else {
            return Vec::new();
        };
        self.set_phase(Phase::Auth);
        let text = json!({"type": "auth", "access_token": self.token}).to_string();
        vec![Effect::Send { connection, text }]
    }

    fn on_auth_ok(&mut self, now: u64) -> Vec<Effect> {
        self.set_phase(Phase::Ready);
        self.deadlines.handshake = None;
        self.touch(now);
        if self.one_shot() {
            self.accepted = true;
            return self.send_request("get_states", Map::new());
        }
        self.state = State::Connected;
        self.error = None;
        self.connected_since = Some(now);
        let entity_ids = self.entity_ids();
        // With no entity, an empty filter would mean every entity: nothing is subscribed.
        if entity_ids.is_empty() {
            return Vec::new();
        }
        let mut body = Map::new();
        body.insert("entity_ids".to_owned(), json!(entity_ids));
        self.send_request("subscribe_entities", body)
    }

    /// Sends one request on the current connection. The session reads its result, so its ID is
    /// kept as the connection's request.
    fn send_request(&mut self, kind: &str, mut body: Map<String, Value>) -> Vec<Effect> {
        let Some((connection, id)) = self.start_request() else {
            return Vec::new();
        };
        body.insert("id".to_owned(), json!(id));
        body.insert("type".to_owned(), json!(kind));
        vec![Effect::Send {
            connection,
            text: Value::Object(body).to_string(),
        }]
    }

    /// Refused tokens are remembered: no attempt follows until the configuration changes or a test
    /// with it succeeds.
    fn on_auth_invalid(&mut self, now: u64) -> Vec<Effect> {
        self.refused = Some((self.server.url.clone(), self.token.clone()));
        self.abort(now, "auth")
    }

    /// The next message ID of the current connection, with the connection number.
    fn next_id(&mut self) -> Option<(u64, u64)> {
        let current = self.connection.as_mut()?;
        let id = current.next_id;
        current.next_id = current.next_id.saturating_add(1);
        Some((current.id, id))
    }

    /// Takes the next ID for a request whose result the session reads.
    fn start_request(&mut self) -> Option<(u64, u64)> {
        let (connection, id) = self.next_id()?;
        if let Some(current) = self.connection.as_mut() {
            current.request = Some(id);
        }
        Some((connection, id))
    }

    fn request_id(&self) -> Option<u64> {
        self.connection.as_ref().and_then(|current| current.request)
    }

    /// The result of the request that the session made. A failed subscription or entity list
    /// closes the connection; a browse list that arrives is complete and the socket is closed.
    fn on_result(&mut self, now: u64, message: &Value) -> Vec<Effect> {
        let Some(id) = message.get("id").and_then(Value::as_u64) else {
            return Vec::new();
        };
        if self.request_id() != Some(id) {
            return Vec::new();
        }
        let success = match message.get("success").and_then(Value::as_bool) {
            Some(success) => success,
            None => return self.abort(now, "protocol"),
        };
        if !success {
            return self.abort(now, "subscribe_denied");
        }
        if !self.one_shot() {
            return Vec::new();
        }
        let Some(states) = message.get("result").and_then(Value::as_array) else {
            return self.abort(now, "protocol");
        };
        self.complete_list(Browser::from_states(states))
    }

    /// The browse list is ready: it is kept, and the socket closes.
    fn complete_list(&mut self, browser: Browser) -> Vec<Effect> {
        let effects = self.close_socket();
        self.deadlines = Deadlines::default();
        self.purpose = Purpose::Browse(browser);
        self.state = State::Connected;
        self.error = None;
        effects
    }

    /// An event of the subscription. The first event of a connection is its snapshot: an entity
    /// it does not list has no state, so it is offline. Other states are not live until a `c`
    /// message changes them.
    fn on_event(&mut self, now: u64, message: &Value) -> Vec<Effect> {
        if !matches!(self.purpose, Purpose::Sensors(_)) {
            return self.abort(now, "protocol");
        }
        let Some(event) = message.get("event").and_then(Value::as_object) else {
            return self.abort(now, "protocol");
        };
        let none = Map::new();
        let added = match event.get("a") {
            None => &none,
            Some(Value::Object(map)) => map,
            Some(_) => return self.abort(now, "protocol"),
        };
        let changes = match event.get("c") {
            None => &none,
            Some(Value::Object(map)) => map,
            Some(_) => return self.abort(now, "protocol"),
        };
        let no_removals = Vec::new();
        let removed = match event.get("r") {
            None => &no_removals,
            Some(Value::Array(list)) => list,
            Some(_) => return self.abort(now, "protocol"),
        };
        let initial = match self.connection.as_mut() {
            Some(current) => {
                let first = !current.snapshot_read;
                current.snapshot_read = true;
                first
            }
            None => return Vec::new(),
        };
        if let Purpose::Sensors(states) = &mut self.purpose {
            for state in states.iter_mut() {
                apply_event(state, now, initial, added, changes, removed);
            }
        }
        Vec::new()
    }

    /// Sends a ping when the session is ready. Called when the keep-alive deadline is due.
    fn ping(&mut self, now: u64) -> Vec<Effect> {
        self.deadlines.next_ping = None;
        if self.phase() != Some(Phase::Ready) {
            return Vec::new();
        }
        let Some((connection, id)) = self.next_id() else {
            return Vec::new();
        };
        self.deadlines.pong = Some(now.saturating_add(PONG_TIMEOUT_MS));
        vec![Effect::Send {
            connection,
            text: json!({"id": id, "type": "ping"}).to_string(),
        }]
    }

    /// Runs every deadline that is due at `now`. A failed deadline ends the step; the others wait
    /// for the next tick.
    pub(super) fn tick(&mut self, now: u64, numbers: &mut Numbers, suspended: bool) -> Vec<Effect> {
        if self.deadlines.handshake.is_some_and(|due| due <= now) {
            let code = if self.opened() {
                "closed"
            } else {
                "unreachable"
            };
            return self.abort(now, code);
        }
        if self.deadlines.pong.is_some_and(|due| due <= now) {
            return self.abort(now, "closed");
        }
        let mut effects = Vec::new();
        if self.deadlines.next_ping.is_some_and(|due| due <= now) {
            effects.extend(self.ping(now));
        }
        if self.deadlines.retry.is_some_and(|due| due <= now) {
            self.deadlines.retry = None;
            effects.extend(self.start(now, numbers, suspended));
        }
        effects
    }

    /// The browse session's token was accepted. Returns its configuration once, for the driver.
    pub(super) fn take_accepted(&mut self) -> Option<(ServerSettings, String)> {
        if !std::mem::take(&mut self.accepted) {
            return None;
        }
        Some((self.server.clone(), self.token.clone()))
    }

    /// An accepted test with the configuration of a refused main session lifts the refusal, and the
    /// session connects at once.
    pub(super) fn lift_refusal(
        &mut self,
        now: u64,
        numbers: &mut Numbers,
        suspended: bool,
        server: &ServerSettings,
        token: &str,
    ) -> Vec<Effect> {
        if !self.refuses(&server.url, token) || !self.same_config(server, token) {
            return Vec::new();
        }
        self.refused = None;
        self.restart(now, numbers, suspended)
    }
}

/// Applies one event to one sensor. The snapshot marks an entity that it does not list as offline,
/// and a `c` message with a new state text makes that state live.
fn apply_event(
    state: &mut ItemState,
    now: u64,
    initial: bool,
    added: &Map<String, Value>,
    changes: &Map<String, Value>,
    removed: &[Value],
) {
    let entity = state.item.entity_id.clone();
    if let Some(entry) = added.get(&entity) {
        state.set_state(entry.get("s").and_then(Value::as_str), now, false);
    } else if initial {
        state.set_offline();
    }
    let change = changes
        .get(&entity)
        .and_then(|change| change.get("+"))
        .and_then(|plus| plus.get("s"));
    if let Some(value) = change {
        match value.as_str() {
            Some(text) => {
                let live = state.text.as_deref() != Some(text);
                state.set_state(Some(text), now, live);
            }
            None => state.set_state(None, now, false),
        }
    }
    if removed
        .iter()
        .any(|id| id.as_str() == Some(entity.as_str()))
    {
        state.set_offline();
    }
}

fn reading_of(state: &ItemState) -> SensorReading {
    let status = status_of(state);
    let ok = status == Status::Ok;
    let value = match state.last {
        Last::Read(reading) if ok => Some(reading),
        _ => None,
    };
    SensorReading {
        id: state.item.id.clone(),
        status,
        value,
        live: ok && state.live,
        received_at_ms: state.received_at,
    }
}

fn status_of(state: &ItemState) -> Status {
    match state.last {
        Last::Nothing => Status::Waiting,
        Last::Offline => Status::Offline,
        Last::Invalid => Status::Invalid,
        Last::Read(_) => Status::Ok,
    }
}

/// The transport codes that the shell may report, mapped to the codes this module keeps.
fn transport_code(text: &str) -> Option<&'static str> {
    match text {
        "unreachable" => Some("unreachable"),
        "host_not_found" => Some("host_not_found"),
        "local_network_denied" => Some("local_network_denied"),
        "tls_untrusted" => Some("tls_untrusted"),
        "tls_failed" => Some("tls_failed"),
        "closed" => Some("closed"),
        _ => None,
    }
}

/// The wait before the next attempt, in milliseconds, or None when no attempt follows. `attempt`
/// counts the failures since the last stable connection: 1, 2, 5, 10, 20, then 30 seconds. A
/// refused token never retries.
fn retry_delay_ms(code: &str, attempt: u32) -> Option<u64> {
    match code {
        "auth" => None,
        "subscribe_denied" | "tls_untrusted" | "tls_failed" => Some(SLOW_RETRY_MS),
        _ => Some(match attempt {
            0 => 1_000,
            1 => 2_000,
            2 => 5_000,
            3 => 10_000,
            4 => 20_000,
            _ => 30_000,
        }),
    }
}

//! One MQTT session as a state machine: the connection lifecycle, keep-alive, retries and the
//! reading of sensor messages. Events arrive as method calls and effects leave as values.
//! Nothing here opens a socket or reads a clock; the caller passes the time in.

use super::browse::{Browser, MAX_MESSAGE};
use super::codec::{self, Connect, Packet, Parser};
use super::value::{self, Availability};
use super::Effect;
use crate::sensors::settings::{SensorItem, SensorKind, ServerSettings};
use crate::sensors::SensorValue;
use std::collections::BTreeSet;

/// From the socket request to its readiness.
const CONNECT_TIMEOUT_MS: u64 = 15_000;
/// From CONNECT to the server's CONNACK.
const CONNACK_TIMEOUT_MS: u64 = 10_000;
/// Interval between PINGREQ packets.
const KEEP_ALIVE_MS: u64 = 25_000;
/// Time allowed for a PINGRESP after a PINGREQ.
const PONG_TIMEOUT_MS: u64 = 10_000;
/// A connection that lasted this long resets the retry wait.
const STABLE_MS: u64 = 60_000;
/// Retry wait for failures that a new attempt is unlikely to fix quickly.
const SLOW_RETRY_MS: u64 = 300_000;
/// Packet identifier of the one SUBSCRIBE that a session sends.
const SUBSCRIBE_ID: u16 = 1;
/// SUBACK return code that refuses a filter.
const SUBACK_REFUSED: u8 = 0x80;
/// The filter of the browse session. It never matches `$` topics.
const BROWSE_FILTER: &str = "#";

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
    /// Time of the last message on the sensor's own topic in this connection, if any.
    pub(super) received_at_ms: Option<u64>,
}

/// What a session is for: the sensors of the main session, or the topic list of the browse one.
pub(super) enum Purpose {
    Sensors(Vec<ItemState>),
    Browse(Browser),
}

/// A configured sensor and what its topics said since the current connection was made.
pub(super) struct ItemState {
    item: SensorItem,
    offline: bool,
    last: Last,
    live: bool,
    received_at: Option<u64>,
}

#[derive(Clone, Copy, Debug, PartialEq)]
enum Last {
    Nothing,
    Invalid,
    Read(SensorValue),
}

impl ItemState {
    pub(super) fn new(item: SensorItem) -> Self {
        Self {
            item,
            offline: false,
            last: Last::Nothing,
            live: false,
            received_at: None,
        }
    }

    fn reset(&mut self) {
        self.offline = false;
        self.last = Last::Nothing;
        self.live = false;
        self.received_at = None;
    }
}

/// The TCP or TLS connection of a session, from its socket request until it ends.
struct Connection {
    id: u64,
    /// True once the shell reported the socket ready and CONNECT was sent.
    opened: bool,
    parser: Parser,
}

impl Connection {
    fn new(id: u64) -> Self {
        Self {
            id,
            opened: false,
            parser: Parser::default(),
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

/// One session. The main session holds the sensors; the browse session holds the topic list.
pub(super) struct Session {
    client_id: String,
    server: ServerSettings,
    password: String,
    purpose: Purpose,
    state: State,
    error: Option<&'static str>,
    attempt: u32,
    connected_since: Option<u64>,
    connection: Option<Connection>,
    deadlines: Deadlines,
    /// Filters that the server refused on the current connection.
    denied: BTreeSet<String>,
}

impl Session {
    /// A disabled session with the default server. Nothing opens until it is configured.
    pub(super) fn new(client_id: String, purpose: Purpose) -> Self {
        Self {
            client_id,
            server: ServerSettings::default(),
            password: String::new(),
            purpose,
            state: State::Disabled,
            error: None,
            attempt: 0,
            connected_since: None,
            connection: None,
            deadlines: Deadlines::default(),
            denied: BTreeSet::new(),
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
            browser.clear();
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
            Purpose::Sensors(states) => states.iter().map(|state| self.reading_of(state)).collect(),
            Purpose::Browse(_) => Vec::new(),
        }
    }

    fn is_active(&self) -> bool {
        self.server.enabled && !self.server.host.is_empty()
    }

    fn connected(&self) -> bool {
        self.state == State::Connected
    }

    fn opened(&self) -> bool {
        self.connection
            .as_ref()
            .is_some_and(|current| current.opened)
    }

    pub(super) fn same_server(&self, server: &ServerSettings, password: &str) -> bool {
        self.server == *server && self.password == password
    }

    pub(super) fn install(&mut self, server: ServerSettings, password: String) {
        self.server = server;
        self.password = password;
    }

    /// Applies a new configuration of the main session. Only renamed sensors keep the connection.
    pub(super) fn configure(
        &mut self,
        now: u64,
        numbers: &mut Numbers,
        suspended: bool,
        server: ServerSettings,
        password: String,
        items: Vec<SensorItem>,
    ) -> Vec<Effect> {
        if self.same_server(&server, &password) && self.same_items(&items) {
            self.rename_items(items);
            return Vec::new();
        }
        self.install(server, password);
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

    /// Stops the socket and forgets everything about the current connection.
    pub(super) fn stop(&mut self) -> Vec<Effect> {
        let mut effects = Vec::new();
        if let Some(connection) = self.connection.take() {
            if self.connected() {
                effects.push(Effect::Send {
                    connection: connection.id,
                    bytes: codec::disconnect(),
                });
            }
            effects.push(Effect::Close {
                connection: connection.id,
            });
        }
        self.connected_since = None;
        self.deadlines = Deadlines::default();
        self.reset_items();
        effects
    }

    fn reset_items(&mut self) {
        self.denied.clear();
        if let Purpose::Sensors(states) = &mut self.purpose {
            states.iter_mut().for_each(ItemState::reset);
        }
    }

    /// Stops the current connection, clears the failure history and starts again. Used for a
    /// new configuration, for a wake and for a new browse session.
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

    /// Stops the socket for sleep. Nothing opens until the next restart.
    pub(super) fn suspend(&mut self) -> Vec<Effect> {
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
            Vec::new()
        } else if suspended {
            self.state = State::Disconnected;
            Vec::new()
        } else {
            self.open(now, numbers)
        }
    }

    fn open(&mut self, now: u64, numbers: &mut Numbers) -> Vec<Effect> {
        let connection = numbers.issue();
        self.connection = Some(Connection::new(connection));
        self.state = State::Connecting;
        self.deadlines.retry = None;
        self.deadlines.handshake = Some(now.saturating_add(CONNECT_TIMEOUT_MS));
        vec![Effect::Open {
            connection,
            host: self.server.host.clone(),
            port: self.server.port,
            tls: self.server.tls,
        }]
    }

    /// The socket is ready: sends CONNECT and waits for the CONNACK.
    pub(super) fn on_opened(&mut self, now: u64, connection: u64) -> Vec<Effect> {
        let Some(current) = self.connection.as_mut() else {
            return Vec::new();
        };
        if current.id != connection || current.opened {
            return Vec::new();
        }
        current.opened = true;
        self.deadlines.handshake = Some(now.saturating_add(CONNACK_TIMEOUT_MS));
        vec![Effect::Send {
            connection,
            bytes: self.connect_packet(),
        }]
    }

    fn connect_packet(&self) -> Vec<u8> {
        codec::connect(&Connect {
            client_id: self.client_id.as_str(),
            username: Some(self.server.username.as_str()),
            password: Some(self.password.as_str()),
        })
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

    /// Records a failure: no connection, every item waiting, and a retry scheduled.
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
        let delay = retry_delay_ms(code, self.attempt);
        self.attempt = self.attempt.saturating_add(1);
        self.deadlines.retry = Some(now.saturating_add(delay));
    }

    /// Closes the current socket and records the failure.
    fn abort(&mut self, now: u64, code: &'static str) -> Vec<Effect> {
        let effects: Vec<Effect> = self
            .connection
            .as_ref()
            .map(|connection| Effect::Close {
                connection: connection.id,
            })
            .into_iter()
            .collect();
        self.fail(now, code);
        effects
    }

    /// Feeds received bytes. A protocol error closes the connection; so does any packet that the
    /// server should not send at this point.
    pub(super) fn receive(&mut self, now: u64, connection: u64, data: &[u8]) -> Vec<Effect> {
        let parsed = match self.connection.as_mut() {
            Some(current) if current.id == connection && current.opened => {
                current.parser.push(data)
            }
            _ => return Vec::new(),
        };
        let Ok(packets) = parsed else {
            return self.abort(now, "protocol");
        };
        let mut effects = Vec::new();
        for packet in packets {
            if !self.owns(connection) {
                break;
            }
            self.deadlines.pong = None;
            effects.extend(self.handle(now, connection, packet));
        }
        effects
    }

    fn handle(&mut self, now: u64, connection: u64, packet: Packet) -> Vec<Effect> {
        if let Packet::ConnAck { code } = packet {
            if self.connected() {
                return self.abort(now, "protocol");
            }
            return self.on_connack(now, connection, code);
        }
        if !self.connected() {
            return self.abort(now, "protocol");
        }
        match packet {
            Packet::SubAck { packet_id, codes } => self.on_suback(packet_id, &codes),
            Packet::Publish {
                topic,
                payload,
                retain,
            } => self.on_publish(now, &topic, &payload, retain),
            Packet::PingResp | Packet::ConnAck { .. } => {}
        }
        Vec::new()
    }

    fn on_connack(&mut self, now: u64, connection: u64, code: u8) -> Vec<Effect> {
        match code {
            0 => {
                self.state = State::Connected;
                self.error = None;
                self.connected_since = Some(now);
                self.deadlines.handshake = None;
                self.deadlines.next_ping = Some(now.saturating_add(KEEP_ALIVE_MS));
                self.subscribe(connection)
            }
            4 | 5 => self.abort(now, "auth"),
            _ => self.abort(now, "rejected"),
        }
    }

    fn subscribe(&self, connection: u64) -> Vec<Effect> {
        let filters = self.filters();
        if filters.is_empty() {
            return Vec::new();
        }
        let names: Vec<&str> = filters.iter().map(String::as_str).collect();
        vec![Effect::Send {
            connection,
            bytes: codec::subscribe(SUBSCRIBE_ID, &names),
        }]
    }

    /// The filters to subscribe to, in order: the sorted unique configured topics and availability
    /// topics, or `#` for the browse session.
    fn filters(&self) -> Vec<String> {
        match &self.purpose {
            Purpose::Browse(_) => vec![BROWSE_FILTER.to_owned()],
            Purpose::Sensors(states) => {
                let topics: BTreeSet<&str> = states
                    .iter()
                    .flat_map(|state| {
                        [
                            state.item.topic.as_str(),
                            state.item.availability_topic.as_str(),
                        ]
                    })
                    .filter(|topic| !topic.is_empty())
                    .collect();
                topics.into_iter().map(str::to_owned).collect()
            }
        }
    }

    fn on_suback(&mut self, packet_id: u16, codes: &[u8]) {
        if packet_id != SUBSCRIBE_ID {
            return;
        }
        let mut refused = false;
        for (filter, code) in self.filters().into_iter().zip(codes) {
            if *code == SUBACK_REFUSED {
                self.denied.insert(filter);
                refused = true;
            }
        }
        if refused {
            self.error = Some("subscribe_denied");
        }
    }

    fn on_publish(&mut self, now: u64, topic: &str, payload: &[u8], retain: bool) {
        let denied = &self.denied;
        match &mut self.purpose {
            Purpose::Browse(browser) => browser.add(now, topic, payload, retain),
            Purpose::Sensors(states) => {
                let availability = availability_of(payload);
                for state in states.iter_mut() {
                    apply_message(state, denied, topic, payload, retain, availability, now);
                }
            }
        }
    }

    /// Sends a PINGREQ when the connection is up. Called when the keep-alive deadline is due.
    fn ping(&mut self, now: u64) -> Vec<Effect> {
        let connection = match &self.connection {
            Some(current) if self.connected() => current.id,
            _ => return Vec::new(),
        };
        self.deadlines.pong = Some(now.saturating_add(PONG_TIMEOUT_MS));
        self.deadlines.next_ping = Some(now.saturating_add(KEEP_ALIVE_MS));
        vec![Effect::Send {
            connection,
            bytes: codec::pingreq(),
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

    fn reading_of(&self, state: &ItemState) -> SensorReading {
        let status = self.status_of(state);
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

    fn status_of(&self, state: &ItemState) -> Status {
        // A refused value topic or availability topic leaves the sensor unable to say anything.
        if self.refused(&state.item.topic) || self.refused(&state.item.availability_topic) {
            Status::Invalid
        } else if state.offline {
            Status::Offline
        } else {
            match state.last {
                Last::Nothing => Status::Waiting,
                Last::Invalid => Status::Invalid,
                Last::Read(_) => Status::Ok,
            }
        }
    }

    /// True when the server refused the filter for this topic. An empty topic has no filter.
    fn refused(&self, topic: &str) -> bool {
        !topic.is_empty() && self.denied.contains(topic)
    }
}

/// Applies one message to one sensor. On the sensor's own availability topic, an availability
/// message is only an availability message, and then it is never a reading. Any message on the
/// sensor's own topic sets the time of the last receipt.
fn apply_message(
    state: &mut ItemState,
    denied: &BTreeSet<String>,
    topic: &str,
    payload: &[u8],
    retain: bool,
    availability: Option<Availability>,
    now: u64,
) {
    let on_availability_topic = state.item.availability_topic == topic;
    if on_availability_topic && !denied.contains(topic) {
        if let Some(availability) = availability {
            apply_availability(state, availability);
        }
    }
    if state.item.topic == topic {
        state.received_at = Some(now);
        if !(on_availability_topic && availability.is_some()) {
            state.last = match read(&state.item, payload) {
                Some(reading) => Last::Read(reading),
                None => Last::Invalid,
            };
            state.live = !retain;
        }
    }
}

fn apply_availability(state: &mut ItemState, availability: Availability) {
    match availability {
        Availability::Offline => state.offline = true,
        Availability::Online => {
            if state.offline {
                state.offline = false;
                // The stored reading stays, but it is no longer live.
                state.live = false;
            }
        }
    }
}

/// Reads the sensor's value. A message over the message limit is never a reading.
fn read(item: &SensorItem, payload: &[u8]) -> Option<SensorValue> {
    if payload.len() > MAX_MESSAGE {
        return None;
    }
    match item.kind {
        SensorKind::Numeric => value::read_number(payload, &item.field).map(SensorValue::Number),
        SensorKind::Boolean => {
            let present = item.present.as_deref()?;
            let absent = item.absent.as_deref()?;
            value::read_boolean(payload, &item.field, present, absent).map(SensorValue::Boolean)
        }
    }
}

fn availability_of(payload: &[u8]) -> Option<Availability> {
    if payload.len() > MAX_MESSAGE {
        None
    } else {
        value::availability(payload)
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

/// The wait before the next attempt, in milliseconds. `attempt` counts the failures since the
/// last stable connection: 1, 2, 5, 10, 20, then 30 seconds.
fn retry_delay_ms(code: &str, attempt: u32) -> u64 {
    match code {
        "auth" | "rejected" | "tls_untrusted" | "tls_failed" => SLOW_RETRY_MS,
        _ => match attempt {
            0 => 1_000,
            1 => 2_000,
            2 => 5_000,
            3 => 10_000,
            4 => 20_000,
            _ => 30_000,
        },
    }
}

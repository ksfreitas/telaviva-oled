// Fake Home Assistant for the TelaViva tests: the WebSocket API only, served on /api/websocket.
// Uses only Node.js built-in modules. It answers the messages the app sends (auth, subscribe_entities,
// get_states, ping) and accepts fragmented client frames and 16- and 64-bit lengths.
//
// Usage:
//   node tools/tests/ha-test-server.mjs [options]
//
// Options (all optional):
//   --host <ip>             listen address (default 127.0.0.1)
//   --port <n>              listen port, 0 = any free port (default 0)
//   --token <t>             the access token that auth accepts (default tv-ha-test-token)
//   --tls-cert <pem file>   serve TLS, so the client uses wss:// (needs --tls-key too)
//   --tls-key <pem file>    serve TLS (needs --tls-cert too)
//   --redirect <url>        answer every upgrade request with 302 Found and Location: <url>
//
// Stdout lines:
//   listening <port>          once it accepts connections
//   connect /api/websocket    each WebSocket that completes the upgrade
//   redirected                each upgrade request answered with the --redirect location
//   auth ok | auth invalid    the outcome of each auth message; the token is never printed
//   message <type>            each client message in order; "(none)" when it has no type
//   pong <n>                  each WebSocket pong the client answers with, counted from 1
//   report <json>             the answer to the report command
// Stderr: "bad command" for an unparsable or unknown stdin line, or a command with invalid fields.
//
// Standard input takes one JSON object per line. Empty lines are ignored. One example per command:
//   {"cmd":"set","entity_id":"sensor.office_illuminance","state":"150","attributes":{"unit_of_measurement":"lx"}}
//   {"cmd":"remove","entity_id":"sensor.cpu_load"}
//   {"cmd":"reset"}
//   {"cmd":"token","value":"another-token"}
//   {"cmd":"refuse-subscribe","on":true}
//   {"cmd":"stall"}
//   {"cmd":"resume"}
//   {"cmd":"drop"}
//   {"cmd":"ping"}
//   {"cmd":"report","reset":false}
//   {"cmd":"quit"}
//
// "set" creates the entity when it is missing (state is then required). Its state replaces the old one when
// given; its attributes merge into the old ones, and a null value removes that attribute. Nothing is sent when
// nothing changed. "reset" restores the default entities and sends the differences. "refuse-subscribe" answers
// every subscribe_entities with success false. "stall" keeps reading the client but answers nothing and sends no
// events; the entities still change, so get_states shows them. "drop" closes every connection without a close
// frame. "quit" closes every connection with a close frame, then exits. "report" counts the client messages by
// type since start, or since the last report with reset true, and counts bad_ids: a message ID that is missing
// from the messages of its connection, or does not increase.
// "ping" sends a WebSocket ping frame to every authenticated connection; the client's pong is logged as "pong <n>".

import crypto from 'node:crypto';
import fs from 'node:fs';
import http from 'node:http';
import https from 'node:https';
import process from 'node:process';
import readline from 'node:readline';

const HA_VERSION = '2026.12.0';
const DEFAULT_TOKEN = 'tv-ha-test-token';
const WS_PATH = '/api/websocket';
const WS_GUID = '258EAFA5-E914-47DA-95CA-C5AB0DC85B11';
const MAX_MESSAGE_BYTES = 16 * 1024 * 1024;

// WebSocket opcodes and close codes used here.
const OP_CONTINUATION = 0x0;
const OP_TEXT = 0x1;
const OP_BINARY = 0x2;
const OP_CLOSE = 0x8;
const OP_PING = 0x9;
const OP_PONG = 0xa;
const KNOWN_OPCODES = new Set([OP_CONTINUATION, OP_TEXT, OP_BINARY, OP_CLOSE, OP_PING, OP_PONG]);
const CLOSE_NORMAL = 1000;
const CLOSE_GOING_AWAY = 1001;
const CLOSE_PROTOCOL = 1002;
const CLOSE_UNSUPPORTED = 1003;
const CLOSE_POLICY = 1008;
const CLOSE_TOO_BIG = 1009;

const ENTITY_ID = /^[a-z0-9_]+\.[a-z0-9_]+$/;

const VALUE_FLAGS = new Map([
  ['--host', 'host'],
  ['--port', 'port'],
  ['--token', 'token'],
  ['--tls-cert', 'tlsCert'],
  ['--tls-key', 'tlsKey'],
  ['--redirect', 'redirect'],
]);

// The entities a server starts with. Values are throwaway.
const DEFAULT_STATES = [
  {
    entity_id: 'sensor.office_illuminance',
    state: '142',
    attributes: { device_class: 'illuminance', unit_of_measurement: 'lx', friendly_name: 'Office illuminance' },
  },
  {
    entity_id: 'binary_sensor.desk_occupancy',
    state: 'off',
    attributes: { device_class: 'occupancy', friendly_name: 'Desk occupancy' },
  },
  { entity_id: 'person.owner', state: 'home', attributes: { id: 'owner', friendly_name: 'Owner' } },
  { entity_id: 'sensor.cpu_load', state: '12', attributes: { unit_of_measurement: '%', friendly_name: 'CPU load' } },
  { entity_id: 'input_boolean.away', state: 'off', attributes: { friendly_name: 'Away' } },
];

// Server state.
const connections = new Set(); // live WebSocket connections
const entities = new Map(); // entity ID -> { state, attributes, lastChanged, lastUpdated }, times in seconds
const messageCounts = new Map(); // message type -> count since start or the last report with reset
let badIds = 0; // client message IDs that were missing or did not increase on their connection
let pongs = 0; // WebSocket pongs received since start
let token = DEFAULT_TOKEN;
let refuseSubscribe = false;
let stalled = false;
let config = null;
let server = null;

const STDIN_COMMANDS = new Map([
  ['set', setCommand],
  ['remove', removeCommand],
  ['reset', restoreDefaults],
  ['token', tokenCommand],
  ['refuse-subscribe', refuseCommand],
  ['stall', () => setStalled(true)],
  ['resume', () => setStalled(false)],
  ['drop', dropConnections],
  ['ping', pingCommand],
  ['report', reportCommand],
  ['quit', quit],
]);

// Raised for malformed input; the offending connection is closed with this code.
class ProtocolError extends Error {
  constructor(code, message) {
    super(message);
    this.code = code;
  }
}

function log(message) {
  process.stdout.write(`${message}\n`);
}

function fail(error) {
  process.stderr.write(`${error.message}\n`, () => process.exit(1));
}

// ---------------------------------------------------------------------------
// Command line
// ---------------------------------------------------------------------------

function parsePort(text) {
  const port = Number(text);
  if (!/^\d+$/.test(text) || port > 65535) {
    throw new Error(`invalid --port: ${text}`);
  }
  return port;
}

// The --redirect URL goes into a header line, so it must be an absolute URL with no spaces or control characters.
function parseRedirect(text) {
  if (text === null) return null;
  if (/[\x00-\x20\x7f]/.test(text)) {
    throw new Error('invalid --redirect: the URL must not contain spaces or control characters');
  }
  try {
    new URL(text);
  } catch {
    throw new Error(`invalid --redirect: ${text}`);
  }
  return text;
}

function parseArgs(argv) {
  const options = { host: '127.0.0.1', port: '0', token: DEFAULT_TOKEN, tlsCert: null, tlsKey: null, redirect: null };
  for (let i = 0; i < argv.length; i++) {
    const flag = argv[i];
    if (!VALUE_FLAGS.has(flag)) throw new Error(`unknown argument: ${flag}`);
    if (i + 1 >= argv.length) throw new Error(`missing value for ${flag}`);
    options[VALUE_FLAGS.get(flag)] = argv[i + 1];
    i += 1;
  }
  if (options.token === '') throw new Error('--token must not be empty');
  if ((options.tlsCert === null) !== (options.tlsKey === null)) {
    throw new Error('--tls-cert and --tls-key must be given together');
  }
  return { ...options, port: parsePort(options.port), redirect: parseRedirect(options.redirect) };
}

// ---------------------------------------------------------------------------
// Listener and upgrade
// ---------------------------------------------------------------------------

function answerHttp(_request, response) {
  response.writeHead(404, { 'Content-Length': '0', Connection: 'close' });
  response.end();
}

function createListener() {
  if (config.tlsCert === null) {
    return http.createServer(answerHttp);
  }
  const tlsServer = https.createServer(
    { cert: fs.readFileSync(config.tlsCert), key: fs.readFileSync(config.tlsKey) },
    answerHttp,
  );
  tlsServer.on('tlsClientError', (_error, socket) => socket.destroy());
  return tlsServer;
}

// Every request with an Upgrade header arrives here. Only the WebSocket path is served.
function acceptUpgrade(request, socket, head) {
  socket.on('error', () => socket.destroy());
  if (config.redirect !== null) {
    socket.end(`HTTP/1.1 302 Found\r\nLocation: ${config.redirect}\r\nContent-Length: 0\r\nConnection: close\r\n\r\n`);
    log('redirected');
    return;
  }
  const path = new URL(request.url, 'http://localhost').pathname;
  if (path !== WS_PATH) {
    socket.end('HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n');
    return;
  }
  const key = request.headers['sec-websocket-key'];
  const isWebSocket = typeof request.headers.upgrade === 'string' && request.headers.upgrade.toLowerCase() === 'websocket';
  const validKey = typeof key === 'string' && Buffer.from(key, 'base64').length === 16;
  if (!isWebSocket || request.method !== 'GET' || request.headers['sec-websocket-version'] !== '13' || !validKey) {
    socket.end('HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n');
    return;
  }
  const accept = crypto.createHash('sha1').update(key + WS_GUID).digest('base64');
  socket.write(
    'HTTP/1.1 101 Switching Protocols\r\n' +
      'Upgrade: websocket\r\n' +
      'Connection: Upgrade\r\n' +
      `Sec-WebSocket-Accept: ${accept}\r\n\r\n`,
  );
  attachConnection(socket, head);
}

// ---------------------------------------------------------------------------
// Connections
// ---------------------------------------------------------------------------

function attachConnection(socket, head) {
  const conn = {
    socket,
    buffer: Buffer.alloc(0),
    partial: null, // a fragmented data message being collected: { opcode, chunks, size }
    closed: false,
    authed: false,
    subs: new Map(), // subscribe_entities message ID -> { filter: Set of entity IDs, or null for all }
    lastId: 0,
  };
  connections.add(conn);
  log(`connect ${WS_PATH}`);
  sendJson(conn, { type: 'auth_required', ha_version: HA_VERSION });
  socket.on('data', (chunk) => onData(conn, chunk));
  socket.on('error', () => forget(conn));
  socket.on('close', () => forget(conn));
  if (head.length > 0) onData(conn, head);
}

// Removes the connection from the server. Safe to call more than once.
function forget(conn) {
  conn.closed = true;
  conn.subs.clear();
  connections.delete(conn);
}

// Sends a close frame and ends the socket once it is flushed.
function closeConnection(conn, code, reason) {
  if (conn.closed) return;
  const text = Buffer.from(reason, 'utf8');
  const payload = Buffer.alloc(2 + text.length);
  payload.writeUInt16BE(code, 0);
  text.copy(payload, 2);
  const frame = Buffer.concat([frameHeader(OP_CLOSE, payload.length), payload]);
  forget(conn);
  conn.socket.end(frame);
}

// Destroys the socket at once, with no close frame.
function dropConnection(conn) {
  if (conn.closed) return;
  forget(conn);
  conn.socket.destroy();
}

function dropConnections() {
  for (const conn of [...connections]) {
    dropConnection(conn);
  }
}

function onData(conn, chunk) {
  if (conn.closed) return;
  conn.buffer = Buffer.concat([conn.buffer, chunk]);
  try {
    for (let frame = takeFrame(conn); frame && !conn.closed; frame = takeFrame(conn)) {
      handleFrame(conn, frame);
    }
  } catch (error) {
    if (error instanceof ProtocolError) {
      closeConnection(conn, error.code, error.message);
    } else {
      process.stderr.write(`internal error: ${error.message}\n`);
      dropConnection(conn);
    }
  }
}

function takeFrame(conn) {
  const frame = readFrame(conn.buffer);
  if (frame) {
    conn.buffer = conn.buffer.subarray(frame.size);
  }
  return frame;
}

// ---------------------------------------------------------------------------
// Framing
// ---------------------------------------------------------------------------

// Returns the first complete client frame in the buffer, or null when more bytes are needed.
// Throws ProtocolError for frames a client may not send.
function readFrame(buffer) {
  if (buffer.length < 2) return null;
  const fin = (buffer[0] & 0x80) !== 0;
  const reserved = buffer[0] & 0x70;
  const opcode = buffer[0] & 0x0f;
  const masked = (buffer[1] & 0x80) !== 0;
  let length = buffer[1] & 0x7f;
  let offset = 2;
  if (length === 126) {
    if (buffer.length < 4) return null;
    length = buffer.readUInt16BE(2);
    offset = 4;
  } else if (length === 127) {
    if (buffer.length < 10) return null;
    const big = buffer.readBigUInt64BE(2);
    if (big > BigInt(MAX_MESSAGE_BYTES)) throw new ProtocolError(CLOSE_TOO_BIG, 'frame too big');
    length = Number(big);
    offset = 10;
  }
  if (!KNOWN_OPCODES.has(opcode)) throw new ProtocolError(CLOSE_PROTOCOL, 'unknown opcode');
  if (!masked) throw new ProtocolError(CLOSE_PROTOCOL, 'client frame is not masked');
  if (reserved !== 0) throw new ProtocolError(CLOSE_PROTOCOL, 'reserved bits set');
  if (length > MAX_MESSAGE_BYTES) throw new ProtocolError(CLOSE_TOO_BIG, 'frame too big');
  if ((opcode & 0x08) !== 0 && (!fin || length > 125)) throw new ProtocolError(CLOSE_PROTOCOL, 'bad control frame');
  const end = offset + 4 + length;
  if (buffer.length < end) return null;
  const mask = buffer.subarray(offset, offset + 4);
  const payload = Buffer.alloc(length);
  for (let i = 0; i < length; i++) {
    payload[i] = buffer[offset + 4 + i] ^ mask[i % 4];
  }
  return { fin, opcode, payload, size: end };
}

// Server frames are never masked.
function frameHeader(opcode, length) {
  if (length < 126) {
    return Buffer.from([0x80 | opcode, length]);
  }
  if (length < 65536) {
    const header = Buffer.alloc(4);
    header[0] = 0x80 | opcode;
    header[1] = 126;
    header.writeUInt16BE(length, 2);
    return header;
  }
  const header = Buffer.alloc(10);
  header[0] = 0x80 | opcode;
  header[1] = 127;
  header.writeBigUInt64BE(BigInt(length), 2);
  return header;
}

function writeFrame(conn, opcode, payload) {
  if (conn.closed) return;
  conn.socket.write(Buffer.concat([frameHeader(opcode, payload.length), payload]));
}

function sendJson(conn, message) {
  writeFrame(conn, OP_TEXT, Buffer.from(JSON.stringify(message), 'utf8'));
}

function handleFrame(conn, frame) {
  switch (frame.opcode) {
    case OP_TEXT:
    case OP_BINARY:
      if (conn.partial) throw new ProtocolError(CLOSE_PROTOCOL, 'new message inside a fragmented message');
      if (frame.fin) {
        deliver(conn, frame.opcode, frame.payload);
      } else {
        conn.partial = { opcode: frame.opcode, chunks: [frame.payload], size: frame.payload.length };
      }
      return;
    case OP_CONTINUATION:
      if (!conn.partial) throw new ProtocolError(CLOSE_PROTOCOL, 'continuation without a message');
      conn.partial.chunks.push(frame.payload);
      conn.partial.size += frame.payload.length;
      if (conn.partial.size > MAX_MESSAGE_BYTES) throw new ProtocolError(CLOSE_TOO_BIG, 'message too big');
      if (frame.fin) {
        const { opcode, chunks } = conn.partial;
        conn.partial = null;
        deliver(conn, opcode, Buffer.concat(chunks));
      }
      return;
    case OP_CLOSE:
      closeConnection(conn, CLOSE_NORMAL, '');
      return;
    case OP_PING:
      if (!stalled) writeFrame(conn, OP_PONG, frame.payload);
      return;
    case OP_PONG:
      pongs += 1;
      log(`pong ${pongs}`);
      return;
    default:
      return;
  }
}

function deliver(conn, opcode, payload) {
  if (opcode === OP_BINARY) throw new ProtocolError(CLOSE_UNSUPPORTED, 'binary frames are not used');
  let message;
  try {
    message = JSON.parse(payload.toString('utf8'));
  } catch {
    throw new ProtocolError(CLOSE_UNSUPPORTED, 'invalid JSON');
  }
  if (!isPlainObject(message)) throw new ProtocolError(CLOSE_UNSUPPORTED, 'not a JSON object');
  handleMessage(conn, message);
}

// ---------------------------------------------------------------------------
// Messages
// ---------------------------------------------------------------------------

function countMessage(conn, type, id) {
  messageCounts.set(type, (messageCounts.get(type) ?? 0) + 1);
  if (id === undefined) return;
  if (!Number.isInteger(id) || id <= conn.lastId) {
    badIds += 1;
  } else {
    conn.lastId = id;
  }
}

function handleMessage(conn, message) {
  const type = typeof message.type === 'string' ? message.type : '(none)';
  countMessage(conn, type, message.id);
  log(`message ${type}`);
  if (stalled) return;
  if (type === 'auth') {
    handleAuth(conn, message);
  } else if (!conn.authed) {
    sendJson(conn, { type: 'auth_invalid', message: 'Authentication required' });
    closeConnection(conn, CLOSE_POLICY, 'auth');
  } else if (type === 'ping') {
    sendJson(conn, { id: message.id ?? null, type: 'pong' });
  } else if (type === 'subscribe_entities') {
    handleSubscribe(conn, message);
  } else if (type === 'get_states') {
    sendJson(conn, resultOk(message.id, statesList()));
  } else {
    sendJson(conn, resultError(message.id, 'unknown_command', `Unknown command: ${type}`));
  }
}

function handleAuth(conn, message) {
  if (typeof message.access_token === 'string' && message.access_token === token) {
    conn.authed = true;
    log('auth ok');
    sendJson(conn, { type: 'auth_ok', ha_version: HA_VERSION });
    return;
  }
  log('auth invalid');
  sendJson(conn, { type: 'auth_invalid', message: 'Invalid access token' });
  closeConnection(conn, CLOSE_POLICY, 'auth');
}

function handleSubscribe(conn, message) {
  if (refuseSubscribe) {
    sendJson(conn, resultError(message.id, 'unauthorized', 'Subscription refused by the test server'));
    return;
  }
  const ids = message.entity_ids;
  if (ids !== undefined && (!Array.isArray(ids) || !ids.every((id) => typeof id === 'string'))) {
    sendJson(conn, resultError(message.id, 'invalid_format', 'entity_ids must be a list of strings'));
    return;
  }
  // Without entity_ids, or with an empty list, every entity is subscribed, as in Home Assistant.
  const filter = ids?.length > 0 ? new Set(ids) : null;
  conn.subs.set(message.id, { filter });
  sendJson(conn, resultOk(message.id, null));
  const initial = {};
  for (const [entityId, entity] of entities) {
    if (matches(filter, entityId)) initial[entityId] = fullState(entity);
  }
  sendJson(conn, { id: message.id, type: 'event', event: { a: initial } });
}

function resultOk(id, payload) {
  return { id: id ?? null, type: 'result', success: true, result: payload };
}

function resultError(id, code, message) {
  return { id: id ?? null, type: 'result', success: false, error: { code, message } };
}

function statesList() {
  return [...entities].map(([entityId, entity]) => ({
    entity_id: entityId,
    state: entity.state,
    attributes: entity.attributes,
    last_changed: isoOf(entity.lastChanged),
    last_updated: isoOf(entity.lastUpdated),
  }));
}

// Sends one event to every subscription that covers the entity. Nothing is sent while stalled.
function broadcast(entityId, event) {
  if (stalled) return;
  for (const conn of connections) {
    if (!conn.authed) continue;
    for (const [id, sub] of conn.subs) {
      if (matches(sub.filter, entityId)) {
        sendJson(conn, { id, type: 'event', event });
      }
    }
  }
}

function matches(filter, entityId) {
  return filter === null || filter.has(entityId);
}

// ---------------------------------------------------------------------------
// Entities
// ---------------------------------------------------------------------------

function nowSeconds() {
  return Date.now() / 1000;
}

function isoOf(seconds) {
  return new Date(seconds * 1000).toISOString();
}

function fullState(entity) {
  return { s: entity.state, a: entity.attributes, lc: entity.lastChanged, lu: entity.lastUpdated };
}

// Stores the entity's new state ({ state, attributes }, or null to remove it) and sends the event for what changed.
function commit(entityId, next) {
  const prev = entities.get(entityId);
  const now = nowSeconds();
  if (next === null) {
    if (!prev) return;
    entities.delete(entityId);
    broadcast(entityId, { r: [entityId] });
    return;
  }
  if (!prev) {
    const entity = { state: next.state, attributes: next.attributes, lastChanged: now, lastUpdated: now };
    entities.set(entityId, entity);
    broadcast(entityId, { a: { [entityId]: fullState(entity) } });
    return;
  }
  const stateChanged = prev.state !== next.state;
  const attributesChanged = !sameJson(prev.attributes, next.attributes);
  if (!stateChanged && !attributesChanged) return;
  const entity = {
    state: next.state,
    attributes: next.attributes,
    lastChanged: stateChanged ? now : prev.lastChanged,
    lastUpdated: now,
  };
  entities.set(entityId, entity);
  // Diff form of Home Assistant: "+" holds what changed, "-" lists the removed attributes.
  const plus = {};
  const minus = {};
  if (stateChanged) {
    plus.s = entity.state;
    plus.lc = now;
  }
  if (attributesChanged) {
    const changed = {};
    for (const [key, value] of Object.entries(entity.attributes)) {
      if (!Object.hasOwn(prev.attributes, key) || !sameJson(prev.attributes[key], value)) changed[key] = value;
    }
    const removed = Object.keys(prev.attributes).filter((key) => !Object.hasOwn(entity.attributes, key));
    if (Object.keys(changed).length > 0) plus.a = changed;
    if (removed.length > 0) minus.a = removed;
  }
  plus.lu = now;
  const diff = minus.a ? { '+': plus, '-': minus } : { '+': plus };
  broadcast(entityId, { c: { [entityId]: diff } });
}

function sameJson(a, b) {
  if (a === b) return true;
  if (typeof a !== 'object' || typeof b !== 'object' || a === null || b === null) return false;
  if (Array.isArray(a) !== Array.isArray(b)) return false;
  const keys = Object.keys(a);
  if (keys.length !== Object.keys(b).length) return false;
  return keys.every((key) => Object.hasOwn(b, key) && sameJson(a[key], b[key]));
}

function isPlainObject(value) {
  return value !== null && typeof value === 'object' && !Array.isArray(value);
}

function parseEntityId(value) {
  if (typeof value !== 'string' || !ENTITY_ID.test(value)) {
    throw new Error('invalid entity_id');
  }
  return value;
}

function restoreDefaults() {
  const wanted = new Set(DEFAULT_STATES.map((entry) => entry.entity_id));
  for (const entityId of [...entities.keys()]) {
    if (!wanted.has(entityId)) commit(entityId, null);
  }
  for (const entry of DEFAULT_STATES) {
    commit(entry.entity_id, { state: entry.state, attributes: { ...entry.attributes } });
  }
}

// ---------------------------------------------------------------------------
// Standard input control
// ---------------------------------------------------------------------------

function handleCommandLine(line) {
  const text = line.trim();
  if (text === '') return;
  try {
    runStdinCommand(JSON.parse(text));
  } catch {
    process.stderr.write('bad command\n');
  }
}

function runStdinCommand(command) {
  const name = isPlainObject(command) ? command.cmd : undefined;
  const handler = STDIN_COMMANDS.get(name);
  if (!handler) throw new Error(`unknown command: ${name}`);
  handler(command);
}

function setCommand(command) {
  const entityId = parseEntityId(command.entity_id);
  const prev = entities.get(entityId);
  const state = command.state === undefined ? prev?.state : command.state;
  if (typeof state !== 'string') throw new Error('state must be a string');
  if (command.attributes !== undefined && !isPlainObject(command.attributes)) {
    throw new Error('attributes must be an object');
  }
  const attributes = { ...(prev ? prev.attributes : {}) };
  for (const [key, value] of Object.entries(command.attributes ?? {})) {
    if (value === null) {
      delete attributes[key];
    } else {
      attributes[key] = value;
    }
  }
  commit(entityId, { state, attributes });
}

function removeCommand(command) {
  commit(parseEntityId(command.entity_id), null);
}

function tokenCommand(command) {
  if (typeof command.value !== 'string' || command.value === '') throw new Error('invalid token value');
  token = command.value;
}

function refuseCommand(command) {
  if (typeof command.on !== 'boolean') throw new Error('on must be a boolean');
  refuseSubscribe = command.on;
}

function setStalled(value) {
  stalled = value;
}

// Sends a WebSocket ping to every authenticated connection, so the client's pong can be checked.
function pingCommand() {
  for (const conn of connections) {
    if (conn.authed && !conn.closed) writeFrame(conn, OP_PING, Buffer.alloc(0));
  }
}

function reportCommand(command) {
  if (command.reset !== undefined && typeof command.reset !== 'boolean') throw new Error('reset must be a boolean');
  const types = {};
  for (const type of [...messageCounts.keys()].sort()) {
    types[type] = messageCounts.get(type);
  }
  log(`report ${JSON.stringify({ types, bad_ids: badIds })}`);
  if (command.reset === true) {
    messageCounts.clear();
    badIds = 0;
  }
}

// Home Assistant closes its WebSockets with a close frame when it stops, so quit does the same. The exit follows
// after the frames are flushed; "drop" is the way to end a connection with no close frame.
function quit() {
  for (const conn of [...connections]) {
    closeConnection(conn, CLOSE_GOING_AWAY, 'going away');
  }
  server.close(() => process.exit(0));
  setTimeout(() => process.exit(0), 1000).unref();
}

// ---------------------------------------------------------------------------
// Startup
// ---------------------------------------------------------------------------

function main() {
  config = parseArgs(process.argv.slice(2));
  token = config.token;
  restoreDefaults();
  server = createListener();
  server.on('upgrade', acceptUpgrade);
  server.on('error', fail);
  server.listen(config.port, config.host, () => {
    log(`listening ${server.address().port}`);
  });
  readline
    .createInterface({ input: process.stdin, crlfDelay: Infinity })
    .on('line', handleCommandLine);
}

try {
  main();
} catch (error) {
  fail(error);
}

// Minimal MQTT 3.1.1 test server for the TelaViva tests.
// Uses only Node.js built-in modules and supports QoS 0 only.
//
// Usage:
//   node tools/tests/mqtt-test-server.mjs [options]
//
// Options (all optional):
//   --host <ip>             listen address (default 127.0.0.1)
//   --port <n>              listen port, 0 = any free port (default 0)
//   --username <u>          CONNECT user name must match when given
//   --password <p>          CONNECT password must match when given
//   --deny-wildcard         answer SUBSCRIBE "#" with failure (0x80)
//   --tls-cert <pem file>   serve TLS (needs --tls-key too)
//   --tls-key <pem file>    serve TLS (needs --tls-cert too)
//
// On start it prints "listening <port>" on stdout. A PUBLISH from a client
// prints "error: client published" on stderr and exits with code 1.
//
// Standard input takes one JSON object per line. Empty lines are ignored;
// anything unparsable prints "bad command" on stderr. One example per command:
//   {"cmd":"publish","topic":"a/b","payload":"text","retain":true}
//   {"cmd":"stall"}
//   {"cmd":"resume"}
//   {"cmd":"drop"}
//   {"cmd":"quit"}

import fs from 'node:fs';
import net from 'node:net';
import process from 'node:process';
import readline from 'node:readline';
import tls from 'node:tls';

// MQTT control packet types handled by this server.
const PACKET_CONNECT = 1;
const PACKET_PUBLISH = 3;
const PACKET_SUBSCRIBE = 8;
const PACKET_PINGREQ = 12;
const PACKET_DISCONNECT = 14;

const SUBSCRIBE_FLAGS = 0x02;
const SUBACK_GRANTED_QOS0 = 0x00;
const SUBACK_FAILURE = 0x80;
const PUBLISH_FIRST_BYTE = 0x30; // QoS 0, retain flag clear
const RETAINED_PUBLISH_FIRST_BYTE = 0x31; // QoS 0, retain flag set

const CONNACK_ACCEPTED = Buffer.from([0x20, 0x02, 0x00, 0x00]);
const CONNACK_BAD_CREDENTIALS = Buffer.from([0x20, 0x02, 0x00, 0x04]);
const PINGRESP = Buffer.from([0xd0, 0x00]);

const MAX_REMAINING_BYTES = 4;
const MAX_REMAINING_LENGTH = 268435455;

// CONNECT flag bits.
const CONNECT_RESERVED = 0x01;
const CONNECT_WILL_FLAG = 0x04;
const CONNECT_WILL_RETAIN = 0x20;
const CONNECT_PASSWORD = 0x40;
const CONNECT_USERNAME = 0x80;

const VALUE_FLAGS = new Map([
  ['--host', 'host'],
  ['--port', 'port'],
  ['--username', 'username'],
  ['--password', 'password'],
  ['--tls-cert', 'tlsCert'],
  ['--tls-key', 'tlsKey'],
]);

// Server state.
const connections = new Set(); // live connection records
const retained = new Map(); // topic -> payload Buffer
let stalled = false;
let config = null;
let server = null;

const PACKET_HANDLERS = new Map([
  [PACKET_CONNECT, handleConnect],
  [PACKET_SUBSCRIBE, handleSubscribe],
  [PACKET_PINGREQ, handlePingreq],
  [PACKET_DISCONNECT, handleDisconnect],
]);

const STDIN_COMMANDS = new Map([
  ['publish', publishCommand],
  ['stall', () => setStalled(true)],
  ['resume', () => setStalled(false)],
  ['drop', dropConnections],
  ['quit', quit],
]);

// Raised for malformed input; the offending connection is closed.
class ProtocolError extends Error {}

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

function parseArgs(argv) {
  const options = {
    host: '127.0.0.1',
    port: '0',
    username: null,
    password: null,
    denyWildcard: false,
    tlsCert: null,
    tlsKey: null,
  };
  for (let i = 0; i < argv.length; i++) {
    const flag = argv[i];
    if (flag === '--deny-wildcard') {
      options.denyWildcard = true;
    } else if (VALUE_FLAGS.has(flag)) {
      if (i + 1 >= argv.length) throw new Error(`missing value for ${flag}`);
      options[VALUE_FLAGS.get(flag)] = argv[i + 1];
      i += 1;
    } else {
      throw new Error(`unknown argument: ${flag}`);
    }
  }
  if ((options.tlsCert === null) !== (options.tlsKey === null)) {
    throw new Error('--tls-cert and --tls-key must be given together');
  }
  return { ...options, port: parsePort(options.port) };
}

// ---------------------------------------------------------------------------
// Connections
// ---------------------------------------------------------------------------

function createListener() {
  if (config.tlsCert === null) {
    return net.createServer(attachConnection);
  }
  const tlsServer = tls.createServer(
    { cert: fs.readFileSync(config.tlsCert), key: fs.readFileSync(config.tlsKey) },
    attachConnection,
  );
  tlsServer.on('tlsClientError', (_error, socket) => socket.destroy());
  return tlsServer;
}

function attachConnection(socket) {
  const conn = {
    socket,
    pending: Buffer.alloc(0),
    connected: false,
    closed: false,
    filters: new Set(),
  };
  connections.add(conn);
  socket.on('data', (chunk) => onData(conn, chunk));
  socket.on('error', () => closeConnection(conn));
  socket.on('close', () => closeConnection(conn));
}

// Ends the connection, optionally sending final bytes first.
function closeConnection(conn, finalBytes) {
  if (conn.closed) return;
  conn.closed = true;
  connections.delete(conn);
  if (finalBytes) {
    conn.socket.end(finalBytes);
  } else {
    conn.socket.destroy();
  }
}

function dropConnections() {
  for (const conn of [...connections]) {
    closeConnection(conn);
  }
}

function onData(conn, chunk) {
  if (conn.closed) return;
  if (stalled) {
    conn.pending = Buffer.alloc(0); // ignore everything while stalled
    return;
  }
  conn.pending = Buffer.concat([conn.pending, chunk]);
  try {
    processPending(conn);
  } catch {
    closeConnection(conn); // malformed input: close this client only
  }
}

function processPending(conn) {
  let frame = takeFrame(conn);
  while (frame && !conn.closed) {
    handlePacket(conn, frame);
    frame = takeFrame(conn);
  }
}

function takeFrame(conn) {
  const frame = readFrame(conn.pending);
  if (frame) {
    conn.pending = conn.pending.subarray(frame.size);
  }
  return frame;
}

// ---------------------------------------------------------------------------
// Framing and body reading
// ---------------------------------------------------------------------------

// Returns the first complete packet in the buffer, or null when more bytes
// are needed. Throws ProtocolError when the remaining length is malformed.
function readFrame(buffer) {
  const remaining = readRemainingLength(buffer);
  if (remaining === null) return null;
  const end = remaining.headerSize + remaining.length;
  if (buffer.length < end) return null;
  return {
    type: buffer[0] >> 4,
    flags: buffer[0] & 0x0f,
    body: buffer.subarray(remaining.headerSize, end),
    size: end,
  };
}

// Decodes the variable byte integer that starts at index 1 of the buffer.
function readRemainingLength(buffer) {
  let value = 0;
  let multiplier = 1;
  for (let index = 1; index <= MAX_REMAINING_BYTES; index++) {
    if (index >= buffer.length) return null;
    const byte = buffer[index];
    value += (byte & 0x7f) * multiplier;
    if ((byte & 0x80) === 0) {
      return { length: value, headerSize: index + 1 };
    }
    multiplier *= 128;
  }
  throw new ProtocolError('remaining length longer than four bytes');
}

class Reader {
  constructor(bytes) {
    this.bytes = bytes;
    this.offset = 0;
  }

  take(count) {
    if (this.offset + count > this.bytes.length) {
      throw new ProtocolError('truncated packet');
    }
    const slice = this.bytes.subarray(this.offset, this.offset + count);
    this.offset += count;
    return slice;
  }

  uint8() {
    return this.take(1)[0];
  }

  uint16() {
    return this.take(2).readUInt16BE(0);
  }

  // Two-byte length prefix followed by raw bytes.
  binary() {
    return this.take(this.uint16());
  }

  // Two-byte length prefix followed by UTF-8 text.
  string() {
    return this.binary().toString('utf8');
  }

  atEnd() {
    return this.offset === this.bytes.length;
  }
}

function encodeRemainingLength(length) {
  const bytes = [];
  let rest = length;
  do {
    let digit = rest % 128;
    rest = Math.floor(rest / 128);
    if (rest > 0) digit |= 0x80;
    bytes.push(digit);
  } while (rest > 0);
  return Buffer.from(bytes);
}

function buildPacket(firstByte, body) {
  if (body.length > MAX_REMAINING_LENGTH) {
    throw new RangeError('packet too large');
  }
  return Buffer.concat([Buffer.from([firstByte]), encodeRemainingLength(body.length), body]);
}

function buildSuback(packetId, codes) {
  const body = Buffer.alloc(2 + codes.length);
  body.writeUInt16BE(packetId, 0);
  codes.forEach((code, index) => body.writeUInt8(code, 2 + index));
  return buildPacket(0x90, body);
}

function buildPublish(topic, payload, retain) {
  const topicBytes = Buffer.from(topic, 'utf8');
  if (topicBytes.length > 0xffff) {
    throw new RangeError('topic too long');
  }
  const topicLength = Buffer.alloc(2);
  topicLength.writeUInt16BE(topicBytes.length, 0);
  const firstByte = retain ? RETAINED_PUBLISH_FIRST_BYTE : PUBLISH_FIRST_BYTE;
  return buildPacket(firstByte, Buffer.concat([topicLength, topicBytes, payload]));
}

// ---------------------------------------------------------------------------
// Packet handlers
// ---------------------------------------------------------------------------

function handlePacket(conn, frame) {
  if (frame.type === PACKET_PUBLISH) {
    handleClientPublish(conn);
    return;
  }
  const handler = PACKET_HANDLERS.get(frame.type);
  if (!handler) {
    throw new ProtocolError(`unsupported packet type ${frame.type}`);
  }
  handler(conn, frame);
}

function requireConnected(conn) {
  if (!conn.connected) throw new ProtocolError('packet before CONNECT');
}

function requireFlags(frame, expected) {
  if (frame.flags !== expected) {
    throw new ProtocolError(`bad flags for packet type ${frame.type}`);
  }
}

function requireEmptyBody(frame) {
  if (frame.body.length !== 0) {
    throw new ProtocolError(`unexpected body for packet type ${frame.type}`);
  }
}

function handleClientPublish(conn) {
  closeConnection(conn);
  process.stderr.write('error: client published\n', () => process.exit(1));
}

function handleConnect(conn, frame) {
  if (conn.connected) throw new ProtocolError('second CONNECT');
  requireFlags(frame, 0);
  const connect = parseConnect(frame.body);
  log(`connect ${connect.clientId} user=${connect.username ?? '-'} keepalive=${connect.keepAlive}`);
  if (!credentialsAccepted(connect)) {
    closeConnection(conn, CONNACK_BAD_CREDENTIALS);
    return;
  }
  conn.connected = true;
  conn.socket.write(CONNACK_ACCEPTED);
}

function parseConnect(body) {
  const reader = new Reader(body);
  const protocolName = reader.string();
  const level = reader.uint8();
  const flags = reader.uint8();
  const keepAlive = reader.uint16();
  const clientId = reader.string();
  if (protocolName !== 'MQTT' || level !== 4) {
    throw new ProtocolError('unsupported protocol name or level');
  }
  validateConnectFlags(flags);
  if (flags & CONNECT_WILL_FLAG) {
    reader.string(); // will topic
    reader.binary(); // will message
  }
  const username = (flags & CONNECT_USERNAME) !== 0 ? reader.string() : null;
  const password = (flags & CONNECT_PASSWORD) !== 0 ? reader.string() : null;
  if (!reader.atEnd()) throw new ProtocolError('trailing bytes in CONNECT');
  return { clientId, keepAlive, username, password };
}

function validateConnectFlags(flags) {
  const willQos = (flags >> 3) & 0x03;
  const hasWill = (flags & CONNECT_WILL_FLAG) !== 0;
  const hasUsername = (flags & CONNECT_USERNAME) !== 0;
  const hasPassword = (flags & CONNECT_PASSWORD) !== 0;
  if (flags & CONNECT_RESERVED) throw new ProtocolError('reserved CONNECT flag set');
  if (willQos === 3) throw new ProtocolError('invalid will QoS');
  if (!hasWill && (willQos !== 0 || (flags & CONNECT_WILL_RETAIN) !== 0)) {
    throw new ProtocolError('will QoS or retain without will flag');
  }
  if (hasPassword && !hasUsername) throw new ProtocolError('password without user name');
}

function credentialsAccepted(connect) {
  const userOk = config.username === null || connect.username === config.username;
  const passwordOk = config.password === null || connect.password === config.password;
  return userOk && passwordOk;
}

function handleSubscribe(conn, frame) {
  requireConnected(conn);
  requireFlags(frame, SUBSCRIBE_FLAGS);
  const reader = new Reader(frame.body);
  const packetId = reader.uint16();
  const filters = readSubscribeFilters(reader);
  const accepted = [];
  const codes = [];
  for (const filter of filters) {
    log(`subscribe ${filter}`);
    const denied = config.denyWildcard && filter === '#';
    codes.push(denied ? SUBACK_FAILURE : SUBACK_GRANTED_QOS0);
    if (!denied) accepted.push(filter);
  }
  for (const filter of accepted) {
    conn.filters.add(filter);
  }
  conn.socket.write(buildSuback(packetId, codes));
  sendRetained(conn, accepted);
}

function readSubscribeFilters(reader) {
  const filters = [];
  while (!reader.atEnd()) {
    const filter = reader.string();
    const requestedQos = reader.uint8();
    if (filter === '' || requestedQos > 2) {
      throw new ProtocolError('invalid SUBSCRIBE entry');
    }
    filters.push(filter);
  }
  if (filters.length === 0) throw new ProtocolError('SUBSCRIBE without topic filters');
  return filters;
}

// Sends each stored retained message once if it matches a filter from the
// SUBSCRIBE that was just accepted.
function sendRetained(conn, filters) {
  for (const [topic, payload] of retained) {
    if (matchesAny(filters, topic)) {
      conn.socket.write(buildPublish(topic, payload, true));
    }
  }
}

function handlePingreq(conn, frame) {
  requireConnected(conn);
  requireFlags(frame, 0);
  requireEmptyBody(frame);
  log('pingreq');
  conn.socket.write(PINGRESP);
}

function handleDisconnect(conn, frame) {
  requireConnected(conn);
  requireFlags(frame, 0);
  requireEmptyBody(frame);
  log('disconnect');
  closeConnection(conn);
}

// ---------------------------------------------------------------------------
// Topic matching
// ---------------------------------------------------------------------------

function matchesAny(filters, topic) {
  for (const filter of filters) {
    if (topicMatches(filter, topic)) return true;
  }
  return false;
}

// Filters starting with '#' or '+' never match topics starting with '$'.
function topicMatches(filter, topic) {
  const wildcardFirst = filter.startsWith('#') || filter.startsWith('+');
  if (wildcardFirst && topic.startsWith('$')) return false;
  return levelsMatch(filter.split('/'), topic.split('/'));
}

function levelsMatch(filterLevels, topicLevels) {
  for (let i = 0; i < filterLevels.length; i++) {
    const level = filterLevels[i];
    if (level === '#') return true;
    if (i >= topicLevels.length) return false;
    if (level !== '+' && level !== topicLevels[i]) return false;
  }
  return filterLevels.length === topicLevels.length;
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
  const name = command !== null && typeof command === 'object' ? command.cmd : undefined;
  const handler = STDIN_COMMANDS.get(name);
  if (!handler) throw new Error(`unknown command: ${name}`);
  handler(command);
}

function parsePublishCommand(command) {
  const topic = command.topic;
  const payload = command.payload ?? '';
  const retain = command.retain ?? false;
  if (
    typeof topic !== 'string' ||
    topic === '' ||
    typeof payload !== 'string' ||
    typeof retain !== 'boolean'
  ) {
    throw new Error('invalid publish command');
  }
  return { topic, payload: Buffer.from(payload, 'utf8'), retain };
}

function publishCommand(command) {
  const { topic, payload, retain } = parsePublishCommand(command);
  // Building the packet first validates the topic before any state changes.
  const packet = buildPublish(topic, payload, false);
  if (retain) storeRetained(topic, payload);
  if (!stalled) deliver(topic, packet);
}

// An empty payload removes the stored retained message.
function storeRetained(topic, payload) {
  if (payload.length === 0) {
    retained.delete(topic);
  } else {
    retained.set(topic, payload);
  }
}

function deliver(topic, packet) {
  for (const conn of [...connections]) {
    if (matchesAny(conn.filters, topic)) {
      conn.socket.write(packet);
    }
  }
}

function setStalled(value) {
  stalled = value;
}

function quit() {
  dropConnections();
  server.close(() => process.exit(0));
  setTimeout(() => process.exit(0), 1000).unref();
}

// ---------------------------------------------------------------------------
// Startup
// ---------------------------------------------------------------------------

function main() {
  config = parseArgs(process.argv.slice(2));
  server = createListener();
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

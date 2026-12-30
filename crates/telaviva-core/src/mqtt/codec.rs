//! MQTT 3.1.1 packet codec: builds the packets this client sends and parses
//! the packets the server may send. Standard library only.

pub(crate) const MAX_PACKET: usize = 256 * 1024;
pub(crate) const KEEP_ALIVE_S: u16 = 30;

const PROTOCOL_LEVEL: u8 = 4;
const FLAG_CLEAN_SESSION: u8 = 0x02;
const FLAG_PASSWORD: u8 = 0x40;
const FLAG_USER_NAME: u8 = 0x80;

pub(crate) struct Connect<'a> {
    pub client_id: &'a str,
    pub username: Option<&'a str>,
    pub password: Option<&'a str>,
}

/// Builds a CONNECT packet with a clean session and no will.
pub(crate) fn connect(c: &Connect<'_>) -> Vec<u8> {
    let username = c.username.filter(|name| !name.is_empty());
    // MQTT 3.1.1 forbids a password without a user name.
    let password = username
        .and(c.password)
        .filter(|password| !password.is_empty());

    let mut flags = FLAG_CLEAN_SESSION;
    if username.is_some() {
        flags |= FLAG_USER_NAME;
    }
    if password.is_some() {
        flags |= FLAG_PASSWORD;
    }

    let mut body = Vec::new();
    push_string(&mut body, "MQTT");
    body.push(PROTOCOL_LEVEL);
    body.push(flags);
    body.extend_from_slice(&KEEP_ALIVE_S.to_be_bytes());
    push_string(&mut body, c.client_id);
    if let Some(name) = username {
        push_string(&mut body, name);
    }
    if let Some(password) = password {
        push_string(&mut body, password);
    }
    packet(0x10, &body)
}

/// Builds a SUBSCRIBE packet that asks for every filter at QoS 0.
pub(crate) fn subscribe(packet_id: u16, filters: &[&str]) -> Vec<u8> {
    let mut body = Vec::new();
    body.extend_from_slice(&packet_id.to_be_bytes());
    for filter in filters {
        push_string(&mut body, filter);
        body.push(0x00);
    }
    packet(0x82, &body)
}

pub(crate) fn pingreq() -> Vec<u8> {
    packet(0xC0, &[])
}

pub(crate) fn disconnect() -> Vec<u8> {
    packet(0xE0, &[])
}

/// Prefixes `body` with the fixed header: the type byte and the remaining length.
fn packet(first: u8, body: &[u8]) -> Vec<u8> {
    let mut out = vec![first];
    let mut len = body.len();
    loop {
        let digit = (len % 128) as u8;
        len /= 128;
        if len == 0 {
            out.push(digit);
            break;
        }
        out.push(digit | 0x80);
    }
    out.extend_from_slice(body);
    out
}

/// Appends a string with its 2-byte length. Text longer than 65535 bytes is cut
/// at a character boundary, because that is the largest length the field holds.
fn push_string(out: &mut Vec<u8>, text: &str) {
    let text = cut_to_u16_len(text);
    let len = u16::try_from(text.len()).unwrap_or_default();
    out.extend_from_slice(&len.to_be_bytes());
    out.extend_from_slice(text.as_bytes());
}

fn cut_to_u16_len(text: &str) -> &str {
    let max = usize::from(u16::MAX);
    if text.len() <= max {
        return text;
    }
    let mut end = max;
    while !text.is_char_boundary(end) {
        end -= 1;
    }
    text.get(..end).unwrap_or("")
}

#[derive(Debug, PartialEq)]
pub(crate) enum Packet {
    ConnAck {
        code: u8,
    },
    SubAck {
        packet_id: u16,
        codes: Vec<u8>,
    },
    Publish {
        topic: String,
        payload: Vec<u8>,
        retain: bool,
    },
    PingResp,
}

#[derive(Debug, PartialEq)]
pub(crate) struct ProtocolError;

#[derive(Default)]
pub(crate) struct Parser {
    buf: Vec<u8>,
    failed: bool,
}

impl Parser {
    /// Feeds received bytes and returns the packets they complete. Any protocol
    /// error is sticky: the connection must be closed, so later calls fail too.
    pub(crate) fn push(&mut self, data: &[u8]) -> Result<Vec<Packet>, ProtocolError> {
        if self.failed {
            return Err(ProtocolError);
        }
        self.buf.extend_from_slice(data);
        let mut packets = Vec::new();
        let mut pos = 0;
        loop {
            let rest = self.buf.get(pos..).unwrap_or(&[]);
            match next_packet(rest) {
                Ok(Some((packet, used))) => {
                    packets.push(packet);
                    pos += used;
                }
                Ok(None) => break,
                Err(error) => {
                    self.failed = true;
                    self.buf.clear();
                    return Err(error);
                }
            }
        }
        self.buf.drain(..pos);
        Ok(packets)
    }
}

enum Kind {
    ConnAck,
    SubAck,
    Publish,
    PingResp,
}

/// Decodes the packet at the start of `rest`. Returns it with its total length,
/// or `None` while it is incomplete. Header checks run before the body arrives.
fn next_packet(rest: &[u8]) -> Result<Option<(Packet, usize)>, ProtocolError> {
    let Some(&first) = rest.first() else {
        return Ok(None);
    };
    let kind = match first {
        0x20 => Kind::ConnAck,
        0x90 => Kind::SubAck,
        0xD0 => Kind::PingResp,
        0x30..=0x3F if (first & 0x06) == 0 => Kind::Publish,
        _ => return Err(ProtocolError),
    };
    let Some((remaining, length_bytes)) = remaining_length(rest)? else {
        return Ok(None);
    };
    let length_ok = match kind {
        Kind::ConnAck => remaining == 2,
        Kind::SubAck => remaining >= 3,
        Kind::PingResp => remaining == 0,
        Kind::Publish => true,
    };
    if !length_ok {
        return Err(ProtocolError);
    }
    let header_len = 1 + length_bytes;
    let Some(body) = rest.get(header_len..header_len + remaining) else {
        return Ok(None);
    };
    let packet = match kind {
        Kind::ConnAck => {
            let [_, code] = body else {
                return Err(ProtocolError);
            };
            Packet::ConnAck { code: *code }
        }
        Kind::SubAck => {
            let [high, low, codes @ ..] = body else {
                return Err(ProtocolError);
            };
            Packet::SubAck {
                packet_id: u16::from_be_bytes([*high, *low]),
                codes: codes.to_vec(),
            }
        }
        Kind::Publish => decode_publish(first, body)?,
        Kind::PingResp => Packet::PingResp,
    };
    Ok(Some((packet, header_len + remaining)))
}

/// Reads the variable byte integer after the type byte of `rest`. Returns the
/// value and its byte count, or `None` while more bytes are needed.
fn remaining_length(rest: &[u8]) -> Result<Option<(usize, usize)>, ProtocolError> {
    let mut value = 0usize;
    let mut multiplier = 1usize;
    for index in 0..4 {
        let Some(&byte) = rest.get(1 + index) else {
            return Ok(None);
        };
        value += usize::from(byte & 0x7F) * multiplier;
        if (byte & 0x80) == 0 {
            if value > MAX_PACKET {
                return Err(ProtocolError);
            }
            return Ok(Some((value, index + 1)));
        }
        multiplier *= 128;
    }
    // Four bytes all had the continuation bit set: a fifth byte would be needed.
    Err(ProtocolError)
}

fn decode_publish(first: u8, body: &[u8]) -> Result<Packet, ProtocolError> {
    let [high, low, rest @ ..] = body else {
        return Err(ProtocolError);
    };
    let topic_len = usize::from(u16::from_be_bytes([*high, *low]));
    let topic_bytes = rest.get(..topic_len).ok_or(ProtocolError)?;
    let payload = rest.get(topic_len..).ok_or(ProtocolError)?;
    if topic_bytes.is_empty() {
        return Err(ProtocolError);
    }
    let topic = std::str::from_utf8(topic_bytes).map_err(|_| ProtocolError)?;
    Ok(Packet::Publish {
        topic: topic.to_owned(),
        payload: payload.to_vec(),
        retain: (first & 0x01) != 0,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn parse_chunks(chunks: &[&[u8]]) -> Result<Vec<Packet>, ProtocolError> {
        let mut parser = Parser::default();
        let mut packets = Vec::new();
        for chunk in chunks {
            packets.extend(parser.push(chunk)?);
        }
        Ok(packets)
    }

    fn parse(bytes: &[u8]) -> Result<Vec<Packet>, ProtocolError> {
        parse_chunks(&[bytes])
    }

    fn sample_stream() -> Vec<u8> {
        let mut stream = vec![0x20, 0x02, 0x00, 0x00]; // CONNACK, accepted
        stream.extend_from_slice(&[0x90, 0x03, 0x12, 0x34, 0x00]); // SUBACK, id 0x1234, QoS 0
                                                                   // PUBLISH, retained, topic "t/x", payload "22.5"
        stream.extend_from_slice(&[0x31, 0x09, 0x00, 0x03, b't', b'/', b'x']);
        stream.extend_from_slice(b"22.5");
        stream.extend_from_slice(&[0xD0, 0x00]); // PINGRESP
        stream
    }

    fn sample_packets() -> Vec<Packet> {
        vec![
            Packet::ConnAck { code: 0 },
            Packet::SubAck {
                packet_id: 0x1234,
                codes: vec![0],
            },
            Packet::Publish {
                topic: "t/x".to_string(),
                payload: b"22.5".to_vec(),
                retain: true,
            },
            Packet::PingResp,
        ]
    }

    #[test]
    fn connect_without_user() {
        let packet = connect(&Connect {
            client_id: "cid",
            username: None,
            password: None,
        });
        let expected: Vec<u8> = vec![
            0x10, 0x0F, // CONNECT, remaining length 15
            0x00, 0x04, b'M', b'Q', b'T', b'T', 0x04, // protocol name and level 4
            0x02, // flags: clean session
            0x00, 0x1E, // keep alive 30 s
            0x00, 0x03, b'c', b'i', b'd', // client id
        ];
        assert_eq!(packet, expected);
    }

    #[test]
    fn connect_with_user_and_password() {
        let packet = connect(&Connect {
            client_id: "cid",
            username: Some("user"),
            password: Some("pw"),
        });
        let expected: Vec<u8> = vec![
            0x10, 0x19, // remaining length 25
            0x00, 0x04, b'M', b'Q', b'T', b'T', 0x04, //
            0xC2, // flags: clean session, user name, password
            0x00, 0x1E, //
            0x00, 0x03, b'c', b'i', b'd', //
            0x00, 0x04, b'u', b's', b'e', b'r', //
            0x00, 0x02, b'p', b'w', //
        ];
        assert_eq!(packet, expected);
    }

    #[test]
    fn connect_with_user_only() {
        let packet = connect(&Connect {
            client_id: "cid",
            username: Some("user"),
            password: None,
        });
        let expected: Vec<u8> = vec![
            0x10, 0x15, // remaining length 21
            0x00, 0x04, b'M', b'Q', b'T', b'T', 0x04, //
            0x82, // flags: clean session, user name
            0x00, 0x1E, //
            0x00, 0x03, b'c', b'i', b'd', //
            0x00, 0x04, b'u', b's', b'e', b'r', //
        ];
        assert_eq!(packet, expected);
    }

    #[test]
    fn connect_omits_password_without_user() {
        let packet = connect(&Connect {
            client_id: "cid",
            username: None,
            password: Some("pw"),
        });
        let expected: Vec<u8> = vec![
            0x10, 0x0F, //
            0x00, 0x04, b'M', b'Q', b'T', b'T', 0x04, //
            0x02, // flags: clean session only
            0x00, 0x1E, //
            0x00, 0x03, b'c', b'i', b'd', //
        ];
        assert_eq!(packet, expected);
    }

    #[test]
    fn connect_treats_empty_user_and_password_as_absent() {
        let empty_user = connect(&Connect {
            client_id: "cid",
            username: Some(""),
            password: Some("pw"),
        });
        let no_user = connect(&Connect {
            client_id: "cid",
            username: None,
            password: None,
        });
        assert_eq!(empty_user, no_user);

        let empty_password = connect(&Connect {
            client_id: "cid",
            username: Some("user"),
            password: Some(""),
        });
        let user_only = connect(&Connect {
            client_id: "cid",
            username: Some("user"),
            password: None,
        });
        assert_eq!(empty_password, user_only);
    }

    #[test]
    fn subscribe_two_filters_at_qos_0() {
        let packet = subscribe(0x1234, &["a/b", "c/#"]);
        let expected: Vec<u8> = vec![
            0x82, 0x0E, // SUBSCRIBE, remaining length 14
            0x12, 0x34, // packet id
            0x00, 0x03, b'a', b'/', b'b', 0x00, // filter, QoS 0
            0x00, 0x03, b'c', b'/', b'#', 0x00, // filter, QoS 0
        ];
        assert_eq!(packet, expected);
    }

    #[test]
    fn pingreq_bytes() {
        assert_eq!(pingreq(), vec![0xC0, 0x00]);
    }

    #[test]
    fn disconnect_bytes() {
        assert_eq!(disconnect(), vec![0xE0, 0x00]);
    }

    #[test]
    fn parses_whole_stream() {
        let stream = sample_stream();
        assert_eq!(parse(&stream), Ok(sample_packets()));
    }

    #[test]
    fn parses_stream_split_at_every_byte() {
        let stream = sample_stream();
        for split in 0..=stream.len() {
            let (head, tail) = stream.split_at(split);
            assert_eq!(
                parse_chunks(&[head, tail]),
                Ok(sample_packets()),
                "split at {split}"
            );
        }
    }

    #[test]
    fn parses_stream_one_byte_at_a_time() {
        let stream = sample_stream();
        let chunks: Vec<&[u8]> = stream.chunks(1).collect();
        assert_eq!(parse_chunks(&chunks), Ok(sample_packets()));
    }

    #[test]
    fn keeps_only_the_incomplete_tail() {
        let mut parser = Parser::default();
        let first = parser.push(&[0x20, 0x02, 0x00, 0x00, 0xD0]);
        assert_eq!(first, Ok(vec![Packet::ConnAck { code: 0 }]));
        assert_eq!(parser.buf, vec![0xD0]);
        assert_eq!(parser.push(&[0x00]), Ok(vec![Packet::PingResp]));
        assert!(parser.buf.is_empty());
    }

    #[test]
    fn publish_with_two_length_bytes() {
        let mut packet = vec![0x30, 0x85, 0x01, 0x00, 0x01, b'a']; // remaining length 133
        packet.extend_from_slice(&[b'x'; 130]);
        let expected = Packet::Publish {
            topic: "a".to_string(),
            payload: vec![b'x'; 130],
            retain: false,
        };
        assert_eq!(parse(&packet), Ok(vec![expected]));
    }

    #[test]
    fn publish_with_three_length_bytes() {
        let mut packet = vec![0x30, 0x93, 0x80, 0x01, 0x00, 0x01, b'a']; // remaining length 16403
        packet.extend_from_slice(&[b'y'; 16400]);
        let expected = Packet::Publish {
            topic: "a".to_string(),
            payload: vec![b'y'; 16400],
            retain: false,
        };
        assert_eq!(parse(&packet), Ok(vec![expected]));
    }

    #[test]
    fn publish_ignores_dup_and_allows_empty_payload() {
        let packet = [0x38, 0x03, 0x00, 0x01, b't'];
        let expected = Packet::Publish {
            topic: "t".to_string(),
            payload: Vec::new(),
            retain: false,
        };
        assert_eq!(parse(&packet), Ok(vec![expected]));
    }

    #[test]
    fn rejects_length_above_max_packet_before_the_body() {
        // 262145 = MAX_PACKET + 1; only the header is sent.
        assert_eq!(parse(&[0x30, 0x81, 0x80, 0x10]), Err(ProtocolError));
    }

    #[test]
    fn accepts_length_equal_to_max_packet_and_waits_for_body() {
        // 262144 = MAX_PACKET
        assert_eq!(parse(&[0x30, 0x80, 0x80, 0x10]), Ok(Vec::new()));
    }

    #[test]
    fn rejects_five_byte_length() {
        assert_eq!(
            parse(&[0x30, 0x80, 0x80, 0x80, 0x80, 0x01]),
            Err(ProtocolError)
        );
    }

    #[test]
    fn rejects_wrong_flags() {
        let packets: [&[u8]; 4] = [
            &[0x21, 0x02, 0x00, 0x00],
            &[0x91, 0x03, 0x00, 0x01, 0x00],
            &[0xD1, 0x00],
            &[0x34, 0x03, 0x00, 0x01, b't'],
        ];
        for packet in packets {
            assert_eq!(parse(packet), Err(ProtocolError), "{packet:02X?}");
        }
    }

    #[test]
    fn rejects_qos_1_publish() {
        let packet = [0x32, 0x06, 0x00, 0x01, b't', 0x00, 0x01, b'x'];
        assert_eq!(parse(&packet), Err(ProtocolError));
    }

    #[test]
    fn rejects_non_utf8_topic() {
        let packet = [0x30, 0x04, 0x00, 0x02, 0xC3, 0x28];
        assert_eq!(parse(&packet), Err(ProtocolError));
    }

    #[test]
    fn rejects_topic_longer_than_body() {
        let packet = [0x30, 0x04, 0x00, 0x05, b'a', b'b'];
        assert_eq!(parse(&packet), Err(ProtocolError));
    }

    #[test]
    fn rejects_empty_topic() {
        let packet = [0x30, 0x02, 0x00, 0x00];
        assert_eq!(parse(&packet), Err(ProtocolError));
    }

    #[test]
    fn rejects_unknown_packet_types() {
        let packets: [&[u8]; 5] = [
            &[0x40, 0x02, 0x00, 0x01], // PUBACK
            &[0xA0, 0x02, 0x00, 0x01], // UNSUBACK
            &[0xE0, 0x00],             // DISCONNECT from the server
            &[0x00, 0x00],
            &[0xB0, 0x00],
        ];
        for packet in packets {
            assert_eq!(parse(packet), Err(ProtocolError), "{packet:02X?}");
        }
    }

    #[test]
    fn rejects_wrong_fixed_lengths() {
        assert_eq!(parse(&[0x20, 0x03, 0x00, 0x00, 0x00]), Err(ProtocolError));
        assert_eq!(parse(&[0x20, 0x00]), Err(ProtocolError));
        assert_eq!(parse(&[0x90, 0x02, 0x00, 0x01]), Err(ProtocolError));
        assert_eq!(parse(&[0xD0, 0x01, 0x00]), Err(ProtocolError));
    }

    #[test]
    fn error_is_sticky() {
        let mut parser = Parser::default();
        assert_eq!(parser.push(&[0x40, 0x00]), Err(ProtocolError));
        assert_eq!(parser.push(&[0x20, 0x02, 0x00, 0x00]), Err(ProtocolError));
    }

    /// Tiny xorshift generator, so the fuzz test needs no crate.
    struct XorShift(u64);

    impl XorShift {
        fn next_u64(&mut self) -> u64 {
            let mut x = self.0;
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            self.0 = x;
            x
        }
    }

    #[test]
    fn random_input_never_panics() {
        const FIRST: [u8; 7] = [0x20, 0x90, 0xD0, 0x30, 0x31, 0x38, 0x40];
        let mut rng = XorShift(0x9E37_79B9_7F4A_7C15);
        for _ in 0..10_000 {
            let len = (rng.next_u64() % 48) as usize;
            let mut bytes: Vec<u8> = (0..len).map(|_| rng.next_u64() as u8).collect();
            // Bias the first byte toward valid packet types so complete packets are reached.
            let pick = (rng.next_u64() % FIRST.len() as u64) as usize;
            if let (Some(first), Some(&value)) = (bytes.first_mut(), FIRST.get(pick)) {
                *first = value;
            }
            let split = (rng.next_u64() % (len as u64 + 1)) as usize;
            let (head, tail) = bytes.split_at(split);
            let mut parser = Parser::default();
            let _ = parser.push(head);
            let _ = parser.push(tail);
        }
    }
}

//! Reads a sensor value and an availability state from the payload of an MQTT message.

use serde_json::Value;

/// Pairs offered while adding a boolean sensor, as (present, absent).
pub(crate) const BOOLEAN_PAIRS: [(&str, &str); 8] = [
    ("on", "off"),
    ("true", "false"),
    ("1", "0"),
    ("yes", "no"),
    ("occupied", "clear"),
    ("detected", "clear"),
    ("home", "not_home"),
    ("present", "absent"),
];

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Availability {
    Online,
    Offline,
}

/// Returns the text of the value that `field` points to. An empty `field` is the whole message.
pub(crate) fn text_of(payload: &[u8], field: &str) -> Option<String> {
    let text = std::str::from_utf8(payload).ok()?;
    if field.is_empty() {
        return Some(text.trim().to_owned());
    }
    let document: Value = serde_json::from_str(text).ok()?;
    leaf_text(document.pointer(field)?)
}

/// The text of a string, number or boolean, with a string trimmed. None for null and containers.
pub(crate) fn leaf_text(leaf: &Value) -> Option<String> {
    match leaf {
        Value::String(text) => Some(text.trim().to_owned()),
        Value::Number(_) | Value::Bool(_) => Some(leaf.to_string()),
        Value::Null | Value::Object(_) | Value::Array(_) => None,
    }
}

/// Reads a finite number from the value that `field` points to.
pub(crate) fn read_number(payload: &[u8], field: &str) -> Option<f64> {
    let text = text_of(payload, field)?;
    let number: f64 = text.parse().ok()?;
    number.is_finite().then_some(number)
}

/// Reads a boolean from the value that `field` points to, comparing its text with the two labels.
pub(crate) fn read_boolean(
    payload: &[u8],
    field: &str,
    present: &str,
    absent: &str,
) -> Option<bool> {
    let text = text_of(payload, field)?.to_lowercase();
    // A blank message is never a boolean, even when a label is blank.
    if text.is_empty() {
        return None;
    }
    if text == present.trim().to_lowercase() {
        Some(true)
    } else if text == absent.trim().to_lowercase() {
        Some(false)
    } else {
        None
    }
}

/// Reads `online` or `offline`, as plain text or as a `{"state": ...}` object.
pub(crate) fn availability(payload: &[u8]) -> Option<Availability> {
    text_of(payload, "")
        .and_then(|text| parse_state(&text))
        .or_else(|| text_of(payload, "/state").and_then(|state| parse_state(&state)))
}

fn parse_state(text: &str) -> Option<Availability> {
    match text.to_lowercase().as_str() {
        "online" => Some(Availability::Online),
        "offline" => Some(Availability::Offline),
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn boolean_pairs_are_the_offered_pairs() {
        assert_eq!(
            BOOLEAN_PAIRS,
            [
                ("on", "off"),
                ("true", "false"),
                ("1", "0"),
                ("yes", "no"),
                ("occupied", "clear"),
                ("detected", "clear"),
                ("home", "not_home"),
                ("present", "absent"),
            ]
        );
    }

    #[test]
    fn text_of_whole_message_is_trimmed() {
        assert_eq!(text_of(b" 22.5\r\n", ""), Some("22.5".to_owned()));
        assert_eq!(text_of(b"   ", ""), Some(String::new()));
    }

    #[test]
    fn text_of_rejects_non_utf8() {
        assert_eq!(text_of(&[0xC3, 0x28], ""), None);
        assert_eq!(text_of(&[0xC3, 0x28], "/x"), None);
    }

    #[test]
    fn text_of_reads_a_json_pointer() {
        let payload = br#"{"illuminance": 142, "occupancy": true, "name": "  desk  "}"#;
        assert_eq!(text_of(payload, "/illuminance"), Some("142".to_owned()));
        assert_eq!(text_of(payload, "/occupancy"), Some("true".to_owned()));
        assert_eq!(text_of(payload, "/name"), Some("desk".to_owned()));
    }

    #[test]
    fn text_of_is_none_for_null_containers_and_missing_pointers() {
        let payload = br#"{"nothing": null, "object": {"a": 1}, "array": [1], "text": "x"}"#;
        assert_eq!(text_of(payload, "/nothing"), None);
        assert_eq!(text_of(payload, "/object"), None);
        assert_eq!(text_of(payload, "/array"), None);
        assert_eq!(text_of(payload, "/missing"), None);
        assert_eq!(text_of(payload, "/text/deeper"), None);
    }

    #[test]
    fn text_of_a_pointer_needs_a_json_document() {
        assert_eq!(text_of(b"22.5", "/value"), None);
        assert_eq!(text_of(b"{not json", "/value"), None);
    }

    #[test]
    fn text_of_unescapes_pointer_tokens() {
        let payload = br#"{"a/b": 3, "m~n": 4}"#;
        assert_eq!(text_of(payload, "/a~1b"), Some("3".to_owned()));
        assert_eq!(text_of(payload, "/m~0n"), Some("4".to_owned()));
    }

    #[test]
    fn text_of_a_pointer_must_start_with_a_slash() {
        assert_eq!(text_of(br#"{"value": 1}"#, "value"), None);
    }

    #[test]
    fn read_number_from_text_and_json() {
        assert_eq!(read_number(b" 22.5 ", ""), Some(22.5));
        assert_eq!(read_number(b"-3", ""), Some(-3.0));
        assert_eq!(read_number(br#"{"lux": 800}"#, "/lux"), Some(800.0));
        assert_eq!(read_number(br#"{"lux": "142"}"#, "/lux"), Some(142.0));
        assert_eq!(read_number(br#"{"lux": 1.5e2}"#, "/lux"), Some(150.0));
    }

    #[test]
    fn read_number_rejects_non_finite_and_other_text() {
        let cases: [&[u8]; 9] = [
            b"NaN",
            b"nan",
            b"inf",
            b"Infinity",
            b"-infinity",
            b"1e400",
            b"12 kg",
            b"",
            b"true",
        ];
        for payload in cases {
            assert_eq!(
                read_number(payload, ""),
                None,
                "{}",
                String::from_utf8_lossy(payload)
            );
        }
        assert_eq!(read_number(br#"{"lux": null}"#, "/lux"), None);
        assert_eq!(read_number(br#"{"lux": "NaN"}"#, "/lux"), None);
        assert_eq!(read_number(br#"{"lux": true}"#, "/lux"), None);
        assert_eq!(read_number(&[0xFF], ""), None);
    }

    #[test]
    fn read_boolean_compares_text_ignoring_case_and_spaces() {
        assert_eq!(read_boolean(b"ON", "", "on", "off"), Some(true));
        assert_eq!(read_boolean(b" off\n", "", "on", "off"), Some(false));
        assert_eq!(
            read_boolean(b"Occupied", "", "occupied", "clear"),
            Some(true)
        );
        assert_eq!(read_boolean(b"clear", "", "Occupied", "CLEAR"), Some(false));
        assert_eq!(read_boolean(b"TRUE", "", " true ", "false"), Some(true));
    }

    #[test]
    fn read_boolean_reads_a_json_field() {
        let payload = br#"{"occupancy": true, "state": "Clear", "n": 0}"#;
        assert_eq!(
            read_boolean(payload, "/occupancy", "true", "false"),
            Some(true)
        );
        assert_eq!(
            read_boolean(payload, "/state", "occupied", "clear"),
            Some(false)
        );
        assert_eq!(read_boolean(payload, "/n", "1", "0"), Some(false));
    }

    #[test]
    fn read_boolean_is_none_for_anything_else() {
        assert_eq!(read_boolean(b"maybe", "", "on", "off"), None);
        assert_eq!(read_boolean(b"", "", "on", "off"), None);
        // A JSON boolean has the text "true", which is not the label "1".
        assert_eq!(
            read_boolean(br#"{"occupancy": true}"#, "/occupancy", "1", "0"),
            None
        );
        assert_eq!(read_boolean(br#"{"x": null}"#, "/x", "on", "off"), None);
        assert_eq!(read_boolean(&[0xFF], "", "on", "off"), None);
    }

    #[test]
    fn availability_plain_text() {
        assert_eq!(availability(b"online"), Some(Availability::Online));
        assert_eq!(availability(b" Online\n"), Some(Availability::Online));
        assert_eq!(availability(b"OFFLINE"), Some(Availability::Offline));
    }

    #[test]
    fn availability_json_state() {
        assert_eq!(
            availability(br#"{"state":"online"}"#),
            Some(Availability::Online)
        );
        assert_eq!(
            availability(br#"{"state": " offline "}"#),
            Some(Availability::Offline)
        );
        assert_eq!(
            availability(br#"{"state":"ONLINE","linkquality":80}"#),
            Some(Availability::Online)
        );
    }

    #[test]
    fn availability_ignores_anything_else() {
        let cases: [&[u8]; 8] = [
            b"unknown",
            b"",
            b"\"online\"",
            b"online online",
            br#"{"state":"unknown"}"#,
            br#"{"state":null}"#,
            br#"{"status":"online"}"#,
            br#"["online"]"#,
        ];
        for payload in cases {
            assert_eq!(
                availability(payload),
                None,
                "{}",
                String::from_utf8_lossy(payload)
            );
        }
        assert_eq!(availability(&[0xFF]), None);
    }
}

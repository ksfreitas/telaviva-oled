//! Lists the topics seen by the browse session, with the fields and the availability topic
//! suggested for each one.

use super::value::{self, BOOLEAN_PAIRS};
use serde_json::{json, Map, Value};
use std::collections::BTreeMap;

pub(crate) const MAX_TOPICS: usize = 500;
pub(crate) const MAX_FIELDS: usize = 64;
pub(crate) const MAX_DEPTH: usize = 4;
pub(crate) const MAX_TEXT_CHARS: usize = 64;
pub(crate) const MAX_MESSAGE: usize = 64 * 1024;

// The settings cannot store a topic or a field pointer longer than this.
const MAX_STORED_BYTES: usize = 256;
// Suffixes of the parent topics that may announce availability, in the order they are tried.
const AVAILABILITY_SUFFIXES: [&str; 3] = ["availability", "status", "LWT"];

/// The topics seen by one browse session, each with its latest message.
#[derive(Default)]
pub(crate) struct Browser {
    topics: BTreeMap<String, Entry>,
    truncated: bool,
}

struct Entry {
    retained: bool,
    is_availability: bool,
    fields: Vec<Field>,
    /// Time of the last message on this topic, on the handle's clock.
    received_at_ms: u64,
}

struct Field {
    pointer: String,
    text: String,
    numeric: bool,
    boolean_pair: Option<(&'static str, &'static str)>,
}

impl Browser {
    /// Replaces what is known about `topic` with this message, received at `now`. A new topic is
    /// ignored when the list is full, and a topic or field that the settings cannot store is skipped.
    pub(crate) fn add(&mut self, now: u64, topic: &str, payload: &[u8], retain: bool) {
        if topic.len() > MAX_STORED_BYTES {
            self.truncated = true;
            return;
        }
        if self.topics.len() >= MAX_TOPICS && !self.topics.contains_key(topic) {
            self.truncated = true;
            return;
        }
        let mut truncated = false;
        let fields = fields_of(payload, &mut truncated);
        let is_availability =
            payload.len() <= MAX_MESSAGE && value::availability(payload).is_some();
        self.truncated |= truncated;
        self.topics.insert(
            topic.to_owned(),
            Entry {
                retained: retain,
                is_availability,
                fields,
                received_at_ms: now,
            },
        );
    }

    pub(crate) fn clear(&mut self) {
        *self = Self::default();
    }

    pub(crate) fn truncated(&self) -> bool {
        self.truncated
    }

    /// Every listed topic in topic order, with its fields, its suggested availability topic and the
    /// time its last message arrived.
    pub(crate) fn topics(&self) -> Vec<Value> {
        self.topics
            .iter()
            .map(|(topic, entry)| {
                json!({
                    "topic": topic,
                    "retained": entry.retained,
                    "fields": entry.fields.iter().map(field_json).collect::<Vec<Value>>(),
                    "availability_topic": self.availability_topic(topic),
                    "received_at_ms": entry.received_at_ms,
                })
            })
            .collect()
    }

    fn is_availability_topic(&self, topic: &str, candidate: &str) -> bool {
        candidate != topic
            && self
                .topics
                .get(candidate)
                .is_some_and(|entry| entry.is_availability)
    }

    /// The first listed availability topic suggested for `topic`, or "" when there is none.
    fn availability_topic(&self, topic: &str) -> String {
        let own = format!("{topic}/availability");
        if self.is_availability_topic(topic, &own) {
            return own;
        }
        // rmatch_indices yields the last '/' first, so the nearest parent comes first.
        for (position, _) in topic.rmatch_indices('/') {
            let parent = topic.get(..position).unwrap_or("");
            for suffix in AVAILABILITY_SUFFIXES {
                let candidate = format!("{parent}/{suffix}");
                if self.is_availability_topic(topic, &candidate) {
                    return candidate;
                }
            }
        }
        if let Some(device) = tasmota_device(topic) {
            let candidate = format!("tele/{device}/LWT");
            if self.is_availability_topic(topic, &candidate) {
                return candidate;
            }
        }
        String::new()
    }
}

/// The fields of one message. Oversize messages and messages that are not UTF-8 have none.
fn fields_of(payload: &[u8], truncated: &mut bool) -> Vec<Field> {
    if payload.len() > MAX_MESSAGE {
        *truncated = true;
        return Vec::new();
    }
    let Ok(text) = std::str::from_utf8(payload) else {
        return Vec::new();
    };
    let mut fields = Vec::new();
    match serde_json::from_str::<Value>(text) {
        Ok(root @ (Value::Object(_) | Value::Array(_))) => {
            collect_leaves(&root, "", 0, &mut fields, truncated);
        }
        _ => push_field(&mut fields, String::new(), text.trim(), truncated),
    }
    fields
}

/// Walks an object or an array and records each leaf. `depth` counts the segments of `pointer`.
fn collect_leaves(
    node: &Value,
    pointer: &str,
    depth: usize,
    fields: &mut Vec<Field>,
    truncated: &mut bool,
) {
    match node {
        Value::Object(map) => {
            for (key, child) in map {
                let escaped = key.replace('~', "~0").replace('/', "~1");
                let child_pointer = format!("{pointer}/{escaped}");
                collect_child(child, child_pointer, depth + 1, fields, truncated);
            }
        }
        Value::Array(items) => {
            for (index, child) in items.iter().enumerate() {
                let child_pointer = format!("{pointer}/{index}");
                collect_child(child, child_pointer, depth + 1, fields, truncated);
            }
        }
        Value::Null | Value::String(_) | Value::Number(_) | Value::Bool(_) => {}
    }
}

fn collect_child(
    child: &Value,
    pointer: String,
    depth: usize,
    fields: &mut Vec<Field>,
    truncated: &mut bool,
) {
    match child {
        Value::Null => {}
        Value::Object(_) | Value::Array(_) => {
            collect_leaves(child, &pointer, depth, fields, truncated);
        }
        Value::String(_) | Value::Number(_) | Value::Bool(_) => {
            if depth > MAX_DEPTH {
                *truncated = true;
            } else if let Some(text) = value::leaf_text(child) {
                push_field(fields, pointer, &text, truncated);
            }
        }
    }
}

fn push_field(fields: &mut Vec<Field>, pointer: String, full_text: &str, truncated: &mut bool) {
    if pointer.len() > MAX_STORED_BYTES || fields.len() >= MAX_FIELDS {
        *truncated = true;
        return;
    }
    // The kinds are decided on the full text; only the shown text is cut.
    let numeric = full_text.parse::<f64>().is_ok_and(f64::is_finite);
    let lower = full_text.to_lowercase();
    let boolean_pair = BOOLEAN_PAIRS
        .iter()
        .copied()
        .find(|(present, absent)| lower == *present || lower == *absent);
    let text = match full_text.char_indices().nth(MAX_TEXT_CHARS) {
        Some((end, _)) => {
            *truncated = true;
            full_text.get(..end).unwrap_or(full_text).to_owned()
        }
        None => full_text.to_owned(),
    };
    fields.push(Field {
        pointer,
        text,
        numeric,
        boolean_pair,
    });
}

fn field_json(field: &Field) -> Value {
    let mut kinds = Vec::new();
    if field.numeric {
        kinds.push("numeric");
    }
    if field.boolean_pair.is_some() {
        kinds.push("boolean");
    }
    let mut object = Map::new();
    object.insert("field".to_owned(), json!(field.pointer));
    object.insert("text".to_owned(), json!(field.text));
    object.insert("kinds".to_owned(), json!(kinds));
    if let Some((present, absent)) = field.boolean_pair {
        object.insert("pair".to_owned(), json!([present, absent]));
    }
    Value::Object(object)
}

/// The device of a Tasmota telemetry topic: `tele/<device>/SENSOR` or `tele/<device>/STATE`.
fn tasmota_device(topic: &str) -> Option<&str> {
    let rest = topic.strip_prefix("tele/")?;
    let device = rest
        .strip_suffix("/SENSOR")
        .or_else(|| rest.strip_suffix("/STATE"))?;
    (!device.is_empty()).then_some(device)
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::{json, Map, Value};

    fn topic_json(browser: &Browser, topic: &str) -> Value {
        browser
            .topics()
            .into_iter()
            .find(|entry| entry["topic"] == topic)
            .unwrap_or(Value::Null)
    }

    fn field_names(browser: &Browser, topic: &str) -> Vec<String> {
        topic_json(browser, topic)["fields"]
            .as_array()
            .map(|fields| {
                fields
                    .iter()
                    .filter_map(|field| field["field"].as_str().map(str::to_owned))
                    .collect()
            })
            .unwrap_or_default()
    }

    /// The first field listed for a single message on topic "t".
    fn first_field(payload: &[u8]) -> Value {
        let mut browser = Browser::default();
        browser.add(0, "t", payload, false);
        topic_json(&browser, "t")["fields"][0].clone()
    }

    #[test]
    fn plain_text_is_one_field_with_an_empty_pointer() {
        let mut browser = Browser::default();
        browser.add(0, "sensor/temp", b" 22.5 \n", false);
        assert_eq!(
            browser.topics(),
            vec![json!({
                "topic": "sensor/temp",
                "retained": false,
                "fields": [{"field": "", "text": "22.5", "kinds": ["numeric"]}],
                "availability_topic": "",
                "received_at_ms": 0
            })]
        );
        assert!(!browser.truncated());
    }

    #[test]
    fn json_object_leaves_are_fields_with_pointers() {
        let mut browser = Browser::default();
        browser.add(
            0,
            "zigbee2mqtt/office",
            br#"{"illuminance": 142, "occupancy": true}"#,
            true,
        );
        assert_eq!(
            browser.topics(),
            vec![json!({
                "topic": "zigbee2mqtt/office",
                "retained": true,
                "fields": [
                    {"field": "/illuminance", "text": "142", "kinds": ["numeric"]},
                    {"field": "/occupancy", "text": "true", "kinds": ["boolean"],
                     "pair": ["true", "false"]}
                ],
                "availability_topic": "",
                "received_at_ms": 0
            })]
        );
    }

    #[test]
    fn zigbee2mqtt_device_suggests_its_availability_topic() {
        let mut browser = Browser::default();
        browser.add(0, "zigbee2mqtt/office", br#"{"illuminance": 142}"#, true);
        browser.add(
            0,
            "zigbee2mqtt/office/availability",
            br#"{"state":"online"}"#,
            false,
        );
        assert_eq!(
            browser.topics(),
            vec![
                json!({
                    "topic": "zigbee2mqtt/office",
                    "retained": true,
                    "fields": [{"field": "/illuminance", "text": "142", "kinds": ["numeric"]}],
                    "availability_topic": "zigbee2mqtt/office/availability",
                    "received_at_ms": 0
                }),
                json!({
                    "topic": "zigbee2mqtt/office/availability",
                    "retained": false,
                    "fields": [{"field": "/state", "text": "online", "kinds": []}],
                    "availability_topic": "",
                    "received_at_ms": 0
                }),
            ]
        );
    }

    #[test]
    fn esphome_sensor_suggests_the_device_status_topic() {
        let mut browser = Browser::default();
        browser.add(0, "room/sensor/lux/state", b"142.5", true);
        browser.add(0, "room/status", b"online", true);
        assert_eq!(
            topic_json(&browser, "room/sensor/lux/state")["availability_topic"],
            "room/status"
        );
        assert_eq!(
            topic_json(&browser, "room/status")["availability_topic"],
            ""
        );
    }

    #[test]
    fn tasmota_telemetry_suggests_the_lwt_topic() {
        let mut browser = Browser::default();
        browser.add(0, "tele/plug/SENSOR", br#"{"ENERGY":{"Power":5.5}}"#, false);
        browser.add(0, "tele/plug/LWT", b"Online", true);
        assert_eq!(
            topic_json(&browser, "tele/plug/SENSOR"),
            json!({
                "topic": "tele/plug/SENSOR",
                "retained": false,
                "fields": [{"field": "/ENERGY/Power", "text": "5.5", "kinds": ["numeric"]}],
                "availability_topic": "tele/plug/LWT",
                "received_at_ms": 0
            })
        );
        // A topic is never its own availability topic.
        assert_eq!(
            topic_json(&browser, "tele/plug/LWT")["availability_topic"],
            ""
        );
    }

    #[test]
    fn tasmota_state_topic_suggests_the_lwt_topic() {
        let mut browser = Browser::default();
        browser.add(0, "tele/plug/STATE", br#"{"POWER":"ON"}"#, false);
        browser.add(0, "tele/plug/LWT", b"Online", true);
        assert_eq!(
            topic_json(&browser, "tele/plug/STATE")["availability_topic"],
            "tele/plug/LWT"
        );
    }

    #[test]
    fn suggestion_skips_listed_topics_that_are_not_availability_messages() {
        let mut browser = Browser::default();
        browser.add(0, "zigbee2mqtt/office", br#"{"illuminance": 142}"#, true);
        browser.add(0, "zigbee2mqtt/office/availability", b"hello", false);
        browser.add(0, "zigbee2mqtt/status", b"offline", true);
        assert_eq!(
            topic_json(&browser, "zigbee2mqtt/office")["availability_topic"],
            "zigbee2mqtt/status"
        );
    }

    #[test]
    fn own_availability_topic_comes_before_the_parents() {
        let mut browser = Browser::default();
        browser.add(0, "x/y", b"1", false);
        browser.add(0, "x/y/availability", b"online", false);
        browser.add(0, "x/availability", b"online", false);
        assert_eq!(
            topic_json(&browser, "x/y")["availability_topic"],
            "x/y/availability"
        );
    }

    #[test]
    fn nearest_parent_comes_before_further_ones() {
        let mut browser = Browser::default();
        browser.add(0, "a/b/c", b"1", false);
        browser.add(0, "a/status", b"online", false);
        browser.add(0, "a/b/availability", b"online", false);
        assert_eq!(
            topic_json(&browser, "a/b/c")["availability_topic"],
            "a/b/availability"
        );
    }

    #[test]
    fn parent_suffixes_are_tried_in_order() {
        let mut browser = Browser::default();
        browser.add(0, "a/b", b"1", false);
        browser.add(0, "a/LWT", b"online", false);
        browser.add(0, "a/status", b"offline", false);
        assert_eq!(
            topic_json(&browser, "a/b")["availability_topic"],
            "a/status"
        );
    }

    #[test]
    fn a_topic_is_not_suggested_as_its_own_availability_topic() {
        let mut browser = Browser::default();
        browser.add(0, "a/LWT", b"online", false);
        assert_eq!(topic_json(&browser, "a/LWT")["availability_topic"], "");
    }

    #[test]
    fn a_suggestion_must_be_listed() {
        let mut browser = Browser::default();
        browser.add(0, "x/y", b"1", false);
        assert_eq!(topic_json(&browser, "x/y")["availability_topic"], "");
    }

    #[test]
    fn pointer_escapes_tilde_and_slash() {
        let mut browser = Browser::default();
        browser.add(0, "t", br#"{"a/b": 1, "m~n": 2}"#, false);
        assert_eq!(field_names(&browser, "t"), vec!["/a~1b", "/m~0n"]);
    }

    #[test]
    fn arrays_use_indices_and_nulls_are_skipped() {
        let mut browser = Browser::default();
        browser.add(0, "t", br#"[10, null, "x", true]"#, false);
        assert_eq!(
            topic_json(&browser, "t")["fields"],
            json!([
                {"field": "/0", "text": "10", "kinds": ["numeric"]},
                {"field": "/2", "text": "x", "kinds": []},
                {"field": "/3", "text": "true", "kinds": ["boolean"], "pair": ["true", "false"]}
            ])
        );
        assert!(!browser.truncated());
    }

    #[test]
    fn empty_object_has_no_fields_and_is_not_truncated() {
        let mut browser = Browser::default();
        browser.add(0, "t", b"{}", false);
        assert!(field_names(&browser, "t").is_empty());
        assert!(!browser.truncated());
    }

    #[test]
    fn json_scalars_are_plain_text_fields() {
        // A quoted string keeps its quotes: the whole text is the field.
        assert_eq!(
            first_field(b"\"22.5\""),
            json!({"field": "", "text": "\"22.5\"", "kinds": []})
        );
        assert_eq!(
            first_field(b"42"),
            json!({"field": "", "text": "42", "kinds": ["numeric"]})
        );
    }

    #[test]
    fn leaves_nested_four_levels_are_kept() {
        let mut browser = Browser::default();
        browser.add(0, "t", br#"{"a":{"b":{"c":{"d":1}}}}"#, false);
        assert_eq!(field_names(&browser, "t"), vec!["/a/b/c/d"]);
        assert!(!browser.truncated());
    }

    #[test]
    fn leaves_deeper_than_four_levels_are_dropped_and_truncate() {
        let mut browser = Browser::default();
        browser.add(0, "t", br#"{"a":{"b":{"c":{"d":7,"e":{"f":2}}}}}"#, false);
        assert_eq!(
            topic_json(&browser, "t")["fields"],
            json!([{"field": "/a/b/c/d", "text": "7", "kinds": ["numeric"]}])
        );
        assert!(browser.truncated());
    }

    #[test]
    fn deep_containers_without_leaves_do_not_truncate() {
        let mut browser = Browser::default();
        browser.add(0, "t", br#"{"a":{"b":{"c":{"d":{"e":null}}}}}"#, false);
        assert!(field_names(&browser, "t").is_empty());
        assert!(!browser.truncated());
    }

    #[test]
    fn boolean_pairs_and_numeric_kinds() {
        assert_eq!(
            first_field(b"1"),
            json!({"field": "", "text": "1", "kinds": ["numeric", "boolean"], "pair": ["1", "0"]})
        );
        assert_eq!(
            first_field(b"ON"),
            json!({"field": "", "text": "ON", "kinds": ["boolean"], "pair": ["on", "off"]})
        );
        assert_eq!(
            first_field(b"Yes"),
            json!({"field": "", "text": "Yes", "kinds": ["boolean"], "pair": ["yes", "no"]})
        );
        assert_eq!(
            first_field(b"Present"),
            json!({"field": "", "text": "Present", "kinds": ["boolean"], "pair": ["present", "absent"]})
        );
        // The first matching pair wins: "clear" belongs to occupied/clear before detected/clear.
        assert_eq!(
            first_field(b"Clear"),
            json!({"field": "", "text": "Clear", "kinds": ["boolean"], "pair": ["occupied", "clear"]})
        );
        assert_eq!(
            first_field(b"0.0"),
            json!({"field": "", "text": "0.0", "kinds": ["numeric"]})
        );
        assert_eq!(
            first_field(b"-1"),
            json!({"field": "", "text": "-1", "kinds": ["numeric"]})
        );
        for text in ["nan", "NaN", "inf", "infinity", "maybe"] {
            assert_eq!(
                first_field(text.as_bytes()),
                json!({"field": "", "text": text, "kinds": []}),
                "{text}"
            );
        }
    }

    #[test]
    fn kinds_are_decided_on_the_full_text_while_the_text_is_cut() {
        let text = format!("1{}", "0".repeat(99));
        let mut browser = Browser::default();
        browser.add(0, "t", text.as_bytes(), false);
        let field = topic_json(&browser, "t")["fields"][0].clone();
        assert_eq!(field["kinds"], json!(["numeric"]));
        assert_eq!(field["text"].as_str().map(|s| s.chars().count()), Some(64));
        assert!(browser.truncated());
    }

    #[test]
    fn shown_text_is_cut_to_64_characters_at_a_char_boundary() {
        let text = "é".repeat(70);
        let mut browser = Browser::default();
        browser.add(0, "t", text.as_bytes(), false);
        let field = topic_json(&browser, "t")["fields"][0].clone();
        assert_eq!(field["text"], "é".repeat(64).as_str());
        assert_eq!(field["kinds"], json!([]));
        assert!(browser.truncated());
    }

    #[test]
    fn shown_text_of_exactly_64_characters_is_not_truncated() {
        let text = "a".repeat(64);
        let mut browser = Browser::default();
        browser.add(0, "t", text.as_bytes(), false);
        assert!(!browser.truncated());
    }

    #[test]
    fn at_most_64_fields_per_message() {
        let object: Map<String, Value> = (0..=MAX_FIELDS)
            .map(|index| (format!("k{index:02}"), json!(index)))
            .collect();
        let mut browser = Browser::default();
        browser.add(0, "t", Value::Object(object).to_string().as_bytes(), false);
        let names = field_names(&browser, "t");
        assert_eq!(names.len(), MAX_FIELDS);
        assert_eq!(names.last().map(String::as_str), Some("/k63"));
        assert!(browser.truncated());
    }

    #[test]
    fn field_pointer_longer_than_256_bytes_is_skipped() {
        let fits = "k".repeat(255);
        let too_long = "k".repeat(256);

        let mut browser = Browser::default();
        let mut object = Map::new();
        object.insert(fits.clone(), json!(1));
        browser.add(0, "t", Value::Object(object).to_string().as_bytes(), false);
        assert_eq!(field_names(&browser, "t"), vec![format!("/{fits}")]);
        assert!(!browser.truncated());

        let mut browser = Browser::default();
        let mut object = Map::new();
        object.insert(too_long, json!(1));
        browser.add(0, "t", Value::Object(object).to_string().as_bytes(), false);
        assert!(field_names(&browser, "t").is_empty());
        assert!(browser.truncated());
    }

    #[test]
    fn topic_longer_than_256_bytes_is_skipped() {
        let mut browser = Browser::default();
        browser.add(0, &"a".repeat(257), b"1", false);
        assert!(browser.topics().is_empty());
        assert!(browser.truncated());

        browser.clear();
        browser.add(0, &"a".repeat(256), b"1", false);
        assert_eq!(browser.topics().len(), 1);
        assert!(!browser.truncated());
    }

    #[test]
    fn non_utf8_payload_lists_the_topic_without_fields() {
        let mut browser = Browser::default();
        browser.add(0, "bin/x", &[0xC3, 0x28], true);
        assert_eq!(
            browser.topics(),
            vec![json!({
                "topic": "bin/x",
                "retained": true,
                "fields": [],
                "availability_topic": "",
                "received_at_ms": 0
            })]
        );
        assert!(!browser.truncated());
    }

    #[test]
    fn payload_over_64_kib_lists_the_topic_without_fields_and_truncates() {
        let mut payload = b"12".to_vec();
        payload.resize(MAX_MESSAGE, b' ');
        let mut browser = Browser::default();
        browser.add(0, "big/x", &payload, false);
        assert_eq!(field_names(&browser, "big/x"), vec![""]);
        assert!(!browser.truncated());

        payload.push(b' ');
        browser.add(0, "big/x", &payload, false);
        assert!(field_names(&browser, "big/x").is_empty());
        assert_eq!(topic_json(&browser, "big/x")["topic"], "big/x");
        assert!(browser.truncated());
    }

    #[test]
    fn new_topics_stop_at_the_limit_but_known_topics_still_update() {
        let mut browser = Browser::default();
        for index in 0..MAX_TOPICS {
            browser.add(0, &format!("t/{index}"), b"1", false);
        }
        assert!(!browser.truncated());

        browser.add(0, "t/extra", b"1", false);
        assert!(browser.truncated());
        assert_eq!(browser.topics().len(), MAX_TOPICS);
        assert!(topic_json(&browser, "t/extra").is_null());

        browser.add(0, "t/0", b"2", true);
        assert_eq!(browser.topics().len(), MAX_TOPICS);
        assert_eq!(
            topic_json(&browser, "t/0"),
            json!({
                "topic": "t/0",
                "retained": true,
                "fields": [{"field": "", "text": "2", "kinds": ["numeric"]}],
                "availability_topic": "",
                "received_at_ms": 0
            })
        );
    }

    #[test]
    fn a_new_message_replaces_the_previous_one() {
        let mut browser = Browser::default();
        browser.add(0, "t/x", b"1", true);
        browser.add(0, "t/x", b"two", false);
        assert_eq!(
            browser.topics(),
            vec![json!({
                "topic": "t/x",
                "retained": false,
                "fields": [{"field": "", "text": "two", "kinds": []}],
                "availability_topic": "",
                "received_at_ms": 0
            })]
        );
    }

    #[test]
    fn topics_are_sorted_by_topic() {
        let mut browser = Browser::default();
        browser.add(0, "b/x", b"1", false);
        browser.add(0, "a/x", b"1", false);
        browser.add(0, "c/x", b"1", false);
        let order: Vec<Value> = browser
            .topics()
            .iter()
            .map(|t| t["topic"].clone())
            .collect();
        assert_eq!(order, vec![json!("a/x"), json!("b/x"), json!("c/x")]);
    }

    #[test]
    fn received_at_ms_is_the_time_of_the_last_message_on_the_topic() {
        let mut browser = Browser::default();
        browser.add(100, "t/x", b"1", false);
        browser.add(250, "t/x", b"2", false);
        browser.add(300, "t/y", b"3", false);
        assert_eq!(topic_json(&browser, "t/x")["received_at_ms"], 250);
        assert_eq!(topic_json(&browser, "t/y")["received_at_ms"], 300);
    }

    #[test]
    fn clear_forgets_topics_and_truncated() {
        let mut browser = Browser::default();
        browser.add(0, &"a".repeat(300), b"1", false);
        browser.add(0, "t", b"1", false);
        assert!(browser.truncated());
        browser.clear();
        assert!(browser.topics().is_empty());
        assert!(!browser.truncated());
    }
}

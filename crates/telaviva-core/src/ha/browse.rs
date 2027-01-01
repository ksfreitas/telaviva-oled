//! The one-shot entity list of the browse session: the states of one get_states answer, reduced
//! to the entities that the add-sensor dialog shows, with their names, values and units. The rules
//! are in specs/archived/home-assistant-sensors/contracts.md (browse).

use crate::sensors::settings::{entity_domain, SensorKind};
use serde_json::{json, Value};

/// Most entities listed. Relevant ones are kept first.
pub(crate) const MAX_ENTITIES: usize = 1000;
// Longest shown name, state text and unit, in characters.
const MAX_TEXT_CHARS: usize = 64;

/// The entities of one get_states answer, in the order the dialog shows them.
#[derive(Default)]
pub(crate) struct Browser {
    entries: Vec<Entry>,
    truncated: bool,
}

struct Entry {
    entity_id: String,
    name: String,
    kind: SensorKind,
    device_class: Option<String>,
    unit: Option<String>,
    text: String,
    relevant: bool,
}

impl Browser {
    /// Lists the states of one answer. Entities of other domains, entity IDs that the settings
    /// refuse and states that are not objects are left out. Relevant entities come first, then the
    /// names ignoring case, then the entity IDs; the list keeps the first `MAX_ENTITIES`.
    pub(crate) fn from_states(states: &[Value]) -> Self {
        let mut entries: Vec<Entry> = states.iter().filter_map(entry_of).collect();
        entries.sort_by(|a, b| {
            (!a.relevant)
                .cmp(&!b.relevant)
                .then_with(|| a.name.to_lowercase().cmp(&b.name.to_lowercase()))
                .then_with(|| a.entity_id.cmp(&b.entity_id))
        });
        let truncated = entries.len() > MAX_ENTITIES;
        entries.truncate(MAX_ENTITIES);
        Self { entries, truncated }
    }

    /// True when some entities were left out because of the limit.
    pub(crate) fn truncated(&self) -> bool {
        self.truncated
    }

    /// Every listed entity, as the `entities` array of the browse answer.
    pub(crate) fn entities(&self) -> Vec<Value> {
        self.entries.iter().map(entry_json).collect()
    }
}

/// The listed form of one state, or None when the entity is not listed.
fn entry_of(state: &Value) -> Option<Entry> {
    let entity_id = state.get("entity_id")?.as_str()?;
    let text = state.get("state")?.as_str()?;
    let domain = entity_domain(entity_id)?;
    let kind = SensorKind::of_domain(domain)?;
    let attributes = state.get("attributes");
    let attribute = |key: &str| {
        attributes
            .and_then(|map| map.get(key))
            .and_then(Value::as_str)
    };
    let unit = attribute("unit_of_measurement");
    let device_class = attribute("device_class");
    // A numeric entity is listed when it has a finite number as state or a unit.
    let finite = text.parse::<f64>().is_ok_and(f64::is_finite);
    if kind == SensorKind::Numeric && !finite && unit.is_none() {
        return None;
    }
    let relevant = match (kind, domain) {
        (SensorKind::Numeric, _) => device_class == Some("illuminance") || unit == Some("lx"),
        (SensorKind::Boolean, "binary_sensor") => {
            matches!(device_class, Some("occupancy" | "motion" | "presence"))
        }
        (SensorKind::Boolean, "person" | "input_boolean") => true,
        (SensorKind::Boolean, _) => false,
    };
    // The friendly name, without control characters and spaces at the ends; else the entity ID.
    let visible: String = attribute("friendly_name")
        .unwrap_or_default()
        .chars()
        .filter(|c| !c.is_control())
        .collect();
    let friendly = visible.trim();
    let name = if friendly.is_empty() {
        entity_id
    } else {
        friendly
    };
    Some(Entry {
        entity_id: entity_id.to_owned(),
        name: cut(name),
        kind,
        device_class: device_class.map(str::to_owned),
        unit: unit.map(cut),
        text: cut(text),
        relevant,
    })
}

/// The first characters of `text`, at most `MAX_TEXT_CHARS`, on a character boundary.
fn cut(text: &str) -> String {
    text.chars().take(MAX_TEXT_CHARS).collect()
}

fn entry_json(entry: &Entry) -> Value {
    let kind = match entry.kind {
        SensorKind::Numeric => "numeric",
        SensorKind::Boolean => "boolean",
    };
    json!({
        "entity_id": entry.entity_id,
        "name": entry.name,
        "kind": kind,
        "device_class": entry.device_class,
        "unit": entry.unit,
        "text": entry.text,
        "relevant": entry.relevant,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn state(entity_id: &str, text: &str, attributes: Value) -> Value {
        json!({"entity_id": entity_id, "state": text, "attributes": attributes})
    }

    fn names(browser: &Browser) -> Vec<String> {
        browser
            .entities()
            .iter()
            .filter_map(|entity| entity["entity_id"].as_str().map(str::to_owned))
            .collect()
    }

    #[test]
    fn a_light_sensor_is_listed_with_its_friendly_name_value_and_unit() {
        let browser = Browser::from_states(&[state(
            "sensor.office_illuminance",
            "52",
            json!({"friendly_name": "Office light", "device_class": "illuminance", "unit_of_measurement": "lx"}),
        )]);
        assert_eq!(
            browser.entities(),
            vec![json!({
                "entity_id": "sensor.office_illuminance",
                "name": "Office light",
                "kind": "numeric",
                "device_class": "illuminance",
                "unit": "lx",
                "text": "52",
                "relevant": true
            })]
        );
        assert!(!browser.truncated());
    }

    #[test]
    fn numeric_entities_need_a_finite_state_or_a_unit_and_other_domains_are_left_out() {
        let browser = Browser::from_states(&[
            state("sensor.text_only", "Home", json!({})),
            state(
                "sensor.with_unit",
                "unavailable",
                json!({"unit_of_measurement": "W"}),
            ),
            state("sensor.number_only", "3.5", json!({})),
            state("light.kitchen", "on", json!({})),
            state("switch.fan", "off", json!({})),
            state("number.setpoint", "20", json!({})),
            state("input_number.level", "7", json!({})),
        ]);
        assert_eq!(
            names(&browser),
            vec![
                "input_number.level",
                "number.setpoint",
                "sensor.number_only",
                "sensor.with_unit",
            ]
        );
    }

    #[test]
    fn boolean_domains_are_listed_whatever_their_state_and_relevant_ones_come_first() {
        let browser = Browser::from_states(&[
            state(
                "device_tracker.phone",
                "home",
                json!({"friendly_name": "Phone"}),
            ),
            state(
                "binary_sensor.desk",
                "on",
                json!({"device_class": "occupancy", "friendly_name": "Desk"}),
            ),
            state(
                "binary_sensor.door",
                "off",
                json!({"device_class": "door", "friendly_name": "Door"}),
            ),
            state("person.ana", "not_home", json!({"friendly_name": "Ana"})),
            state(
                "input_boolean.guest",
                "off",
                json!({"friendly_name": "Guest mode"}),
            ),
        ]);
        assert_eq!(
            names(&browser),
            vec![
                "person.ana",
                "binary_sensor.desk",
                "input_boolean.guest",
                "binary_sensor.door",
                "device_tracker.phone",
            ]
        );
        let relevant: Vec<Value> = browser
            .entities()
            .iter()
            .map(|entity| entity["relevant"].clone())
            .collect();
        assert_eq!(
            relevant,
            vec![
                json!(true),
                json!(true),
                json!(true),
                json!(false),
                json!(false)
            ]
        );
    }

    #[test]
    fn the_name_falls_back_to_the_entity_id_and_is_cut_to_64_characters() {
        let long = "é".repeat(70);
        let browser = Browser::from_states(&[
            state("sensor.no_name", "1", json!({"unit_of_measurement": "W"})),
            state(
                "sensor.blank_name",
                "1",
                json!({"friendly_name": "  \n ", "unit_of_measurement": "W"}),
            ),
            state("sensor.long", "1", json!({"friendly_name": long})),
        ]);
        let entities = browser.entities();
        let named = |id: &str| {
            entities
                .iter()
                .find(|entity| entity["entity_id"] == id)
                .cloned()
                .unwrap_or(Value::Null)
        };
        let long_name = named("sensor.long")["name"].clone();
        assert_eq!(long_name.as_str().map(|s| s.chars().count()), Some(64));
        assert_eq!(named("sensor.blank_name")["name"], "sensor.blank_name");
        assert_eq!(named("sensor.no_name")["name"], "sensor.no_name");
    }

    #[test]
    fn text_and_unit_are_cut_to_64_characters() {
        let text = "x".repeat(100);
        let browser = Browser::from_states(&[state(
            "sensor.cut",
            &text,
            json!({"friendly_name": "Cut", "unit_of_measurement": "u".repeat(80)}),
        )]);
        let entity = &browser.entities()[0];
        assert_eq!(entity["text"].as_str().map(str::len), Some(64));
        assert_eq!(entity["unit"].as_str().map(str::len), Some(64));
    }

    #[test]
    fn names_are_ordered_ignoring_case_then_by_entity_id() {
        let browser = Browser::from_states(&[
            state(
                "sensor.b",
                "1",
                json!({"friendly_name": "beta", "unit_of_measurement": "W"}),
            ),
            state(
                "sensor.c",
                "1",
                json!({"friendly_name": "Alpha", "unit_of_measurement": "W"}),
            ),
            state(
                "sensor.a",
                "1",
                json!({"friendly_name": "alpha", "unit_of_measurement": "W"}),
            ),
        ]);
        assert_eq!(names(&browser), vec!["sensor.a", "sensor.c", "sensor.b"]);
    }

    #[test]
    fn malformed_states_and_invalid_entity_ids_are_left_out() {
        let browser = Browser::from_states(&[
            json!("sensor.text"),
            json!({"state": "1", "attributes": {}}),
            json!({"entity_id": "sensor.no_state", "attributes": {}}),
            state("sensor.Upper", "1", json!({"unit_of_measurement": "W"})),
            state("sensor", "1", json!({"unit_of_measurement": "W"})),
            state("binary_sensor.ok", "on", json!({})),
        ]);
        assert_eq!(names(&browser), vec!["binary_sensor.ok"]);
    }

    #[test]
    fn more_than_1000_entities_keep_the_relevant_ones_and_set_truncated() {
        let mut states: Vec<Value> = (0..1000)
            .map(|index| {
                state(
                    &format!("sensor.plain_{index:04}"),
                    "1",
                    json!({"unit_of_measurement": "W"}),
                )
            })
            .collect();
        states.push(state(
            "sensor.zz_light",
            "1",
            json!({"unit_of_measurement": "lx"}),
        ));
        let browser = Browser::from_states(&states);
        assert!(browser.truncated());
        let listed = names(&browser);
        assert_eq!(listed.len(), MAX_ENTITIES);
        assert_eq!(listed[0], "sensor.zz_light");
        assert!(!listed.contains(&"sensor.plain_0999".to_owned()));
    }

    #[test]
    fn an_empty_answer_lists_nothing() {
        let browser = Browser::from_states(&[]);
        assert!(browser.entities().is_empty());
        assert!(!browser.truncated());
    }
}

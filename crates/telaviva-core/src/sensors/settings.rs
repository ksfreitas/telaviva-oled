use crate::ha::url::{self, MAX_URL_BYTES};
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;

// Limits of the sensors object, from specs/archived/home-assistant-sensors/contracts.md
// (settings.sensors).
const MAX_ITEMS: usize = 32;
const MAX_ITEM_ID_BYTES: usize = 32;
const MAX_NAME_CHARS: usize = 64;
const MAX_ENTITY_ID_BYTES: usize = 255;
const MAX_MONITORS: usize = 128;
const MAX_MONITOR_ID_BYTES: usize = 512;
const MAX_CURVES: usize = 16;
const MAX_CURVE_POINTS: usize = 32;
const MAX_ABSENCE_WAIT_S: u32 = 600;
// A command is limited to 64 KiB, so the stored object is limited well below it.
const MAX_OBJECT_BYTES: usize = 48 * 1024;
const DEFAULT_ABSENCE_WAIT_S: u32 = 5;
// The domains of each sensor kind.
const NUMERIC_DOMAINS: [&str; 3] = ["sensor", "number", "input_number"];
const BOOLEAN_DOMAINS: [&str; 4] = ["binary_sensor", "input_boolean", "person", "device_tracker"];

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields, default)]
pub struct SensorSettings {
    pub server: ServerSettings,
    pub items: Vec<SensorItem>,
    pub brightness_enabled: bool,
    pub monitors: BTreeMap<String, MonitorSensor>,
    pub presence_source: PresenceSource,
    pub presence_sensor_id: Option<String>,
    pub absence_wait_s: u32,
}

// The access token is never part of this object. It is kept in the operating system's credential
// store.
#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields, default)]
pub struct ServerSettings {
    pub enabled: bool,
    /// The normalized address of the Home Assistant server, or empty. See `ha::url`.
    pub url: String,
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct SensorItem {
    pub id: String,
    pub name: String,
    pub kind: SensorKind,
    pub entity_id: String,
}

#[derive(Clone, Copy, Debug, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum SensorKind {
    Numeric,
    Boolean,
}

impl SensorKind {
    /// The kind that the entities of `domain` have, or None for a domain that no sensor may use.
    pub(crate) fn of_domain(domain: &str) -> Option<Self> {
        if NUMERIC_DOMAINS.contains(&domain) {
            Some(Self::Numeric)
        } else if BOOLEAN_DOMAINS.contains(&domain) {
            Some(Self::Boolean)
        } else {
            None
        }
    }
}

/// The domain of an entity ID, which is `<domain>.<object>` with both parts made of `a`-`z`, `0`-`9`
/// and `_`. None for anything else.
pub(crate) fn entity_domain(entity_id: &str) -> Option<&str> {
    if entity_id.len() > MAX_ENTITY_ID_BYTES {
        return None;
    }
    let (domain, object) = entity_id.split_once('.')?;
    let part_valid = |part: &str| {
        !part.is_empty()
            && part
                .bytes()
                .all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'_')
    };
    (part_valid(domain) && part_valid(object)).then_some(domain)
}

// One monitor's sensor curves. Each curve maps a numeric sensor's value to a monitor brightness.
#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields, default)]
pub struct MonitorSensor {
    pub sensor_id: Option<String>,
    pub curves: BTreeMap<String, Vec<SensorPoint>>,
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct SensorPoint {
    pub value: f64,
    pub brightness: f64,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum PresenceSource {
    #[default]
    Camera,
    Sensor,
    CameraAndSensor,
}

impl Default for SensorSettings {
    fn default() -> Self {
        Self {
            server: ServerSettings::default(),
            items: Vec::new(),
            brightness_enabled: false,
            monitors: BTreeMap::new(),
            presence_source: PresenceSource::default(),
            presence_sensor_id: None,
            absence_wait_s: DEFAULT_ABSENCE_WAIT_S,
        }
    }
}

// Every error message is fixed text: none of them echoes an address, entity ID or sensor name.
impl SensorSettings {
    pub(crate) fn is_default(&self) -> bool {
        *self == Self::default()
    }

    pub(crate) fn validate(&self) -> Result<(), String> {
        self.server.validate()?;
        if self.items.len() > MAX_ITEMS {
            return Err("too many sensors".into());
        }
        let mut kinds: BTreeMap<&str, SensorKind> = BTreeMap::new();
        for item in &self.items {
            item.validate()?;
            if kinds.insert(item.id.as_str(), item.kind).is_some() {
                return Err("sensor IDs must be unique".into());
            }
        }
        let is_numeric = |id: &str| kinds.get(id) == Some(&SensorKind::Numeric);
        let is_boolean = |id: &str| kinds.get(id) == Some(&SensorKind::Boolean);

        if self.monitors.len() > MAX_MONITORS {
            return Err("too many monitors".into());
        }
        for (id, monitor) in &self.monitors {
            if id.is_empty() || id.len() > MAX_MONITOR_ID_BYTES {
                return Err("invalid monitor ID".into());
            }
            if let Some(sensor_id) = &monitor.sensor_id {
                if !is_numeric(sensor_id.as_str()) {
                    return Err("monitor sensor must be a numeric sensor".into());
                }
            }
            if monitor.curves.len() > MAX_CURVES {
                return Err("too many curves for a monitor".into());
            }
            for (sensor_id, points) in &monitor.curves {
                if !is_numeric(sensor_id.as_str()) {
                    return Err("curves must belong to numeric sensors".into());
                }
                validate_curve(points)?;
            }
        }

        if let Some(sensor_id) = &self.presence_sensor_id {
            if !is_boolean(sensor_id.as_str()) {
                return Err("presence sensor must be a boolean sensor".into());
            }
        }
        if self.absence_wait_s > MAX_ABSENCE_WAIT_S {
            return Err("absence wait out of range".into());
        }
        let bytes = serde_json::to_vec(self).map_err(|_| "invalid sensor settings".to_owned())?;
        if bytes.len() > MAX_OBJECT_BYTES {
            return Err("sensor settings exceed their size limit".into());
        }
        Ok(())
    }
}

impl ServerSettings {
    /// Empty is allowed unless the server is enabled. Otherwise the address must already be in
    /// the normalized form, so that the token key and the connection always use the same text.
    fn validate(&self) -> Result<(), String> {
        if self.url.is_empty() {
            if self.enabled {
                return Err("Home Assistant address is required when the server is enabled".into());
            }
            return Ok(());
        }
        if self.url.len() > MAX_URL_BYTES || !url::is_normalized(&self.url) {
            return Err("invalid Home Assistant address".into());
        }
        Ok(())
    }
}

impl SensorItem {
    /// A copy with an empty name. Two items that differ only in their names compare equal.
    pub(crate) fn without_name(&self) -> SensorItem {
        SensorItem {
            name: String::new(),
            ..self.clone()
        }
    }

    fn validate(&self) -> Result<(), String> {
        if !valid_item_id(&self.id) {
            return Err("invalid sensor ID".into());
        }
        let name = self.name.trim();
        if name.is_empty()
            || name.chars().count() > MAX_NAME_CHARS
            || name.chars().any(char::is_control)
        {
            return Err("invalid sensor name".into());
        }
        let domain = entity_domain(&self.entity_id).ok_or("invalid sensor entity ID")?;
        if SensorKind::of_domain(domain) != Some(self.kind) {
            return Err("sensor kind does not match its entity domain".into());
        }
        Ok(())
    }
}

fn valid_item_id(id: &str) -> bool {
    (1..=MAX_ITEM_ID_BYTES).contains(&id.len())
        && id
            .bytes()
            .all(|b| matches!(b, b'a'..=b'z' | b'0'..=b'9' | b'-'))
}

fn validate_curve(points: &[SensorPoint]) -> Result<(), String> {
    if points.len() > MAX_CURVE_POINTS {
        return Err("too many curve points".into());
    }
    let mut previous: Option<f64> = None;
    for point in points {
        if !point.value.is_finite()
            || !point.brightness.is_finite()
            || !(1.0..=100.0).contains(&point.brightness)
        {
            return Err("invalid curve point".into());
        }
        if previous.is_some_and(|prev| point.value <= prev) {
            return Err("curve values must be strictly ascending".into());
        }
        previous = Some(point.value);
    }
    Ok(())
}

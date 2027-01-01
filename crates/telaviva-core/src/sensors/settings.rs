use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;

// Limits of the sensors object, from specs/archived/mqtt-sensor-sources/contracts.md (Data Models).
const MAX_SERVER_HOST_BYTES: usize = 253;
const MAX_USERNAME_BYTES: usize = 128;
const MAX_ITEMS: usize = 32;
const MAX_ITEM_ID_BYTES: usize = 32;
const MAX_NAME_CHARS: usize = 64;
const MAX_TOPIC_BYTES: usize = 256;
const MAX_FIELD_BYTES: usize = 256;
const MAX_STATE_CHARS: usize = 64;
const MAX_MONITORS: usize = 128;
const MAX_MONITOR_ID_BYTES: usize = 512;
const MAX_CURVES: usize = 16;
const MAX_CURVE_POINTS: usize = 32;
const MAX_ABSENCE_WAIT_S: u32 = 600;
// A command is limited to 64 KiB, so the stored object is limited well below it.
const MAX_OBJECT_BYTES: usize = 48 * 1024;
const DEFAULT_PORT: u16 = 1883;
const DEFAULT_ABSENCE_WAIT_S: u32 = 5;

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

// The password is never part of this object. It is kept in the operating system's credential store.
#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields, default)]
pub struct ServerSettings {
    pub enabled: bool,
    pub host: String,
    pub port: u16,
    pub username: String,
    pub tls: bool,
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct SensorItem {
    pub id: String,
    pub name: String,
    pub kind: SensorKind,
    pub topic: String,
    #[serde(default)]
    pub field: String,
    #[serde(default)]
    pub availability_topic: String,
    // Boolean sensors only: the text of the topic's value that means present, and the one that
    // means absent.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub present: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub absent: Option<String>,
}

#[derive(Clone, Copy, Debug, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum SensorKind {
    Numeric,
    Boolean,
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

impl Default for ServerSettings {
    fn default() -> Self {
        Self {
            enabled: false,
            host: String::new(),
            port: DEFAULT_PORT,
            username: String::new(),
            tls: false,
        }
    }
}

// Every error message is fixed text: none of them echoes a host, user name, topic or sensor name.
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
    fn validate(&self) -> Result<(), String> {
        if self.host.len() > MAX_SERVER_HOST_BYTES
            || self
                .host
                .chars()
                .any(|c| c.is_whitespace() || c.is_control() || matches!(c, '/' | '@'))
        {
            return Err("invalid MQTT server host".into());
        }
        if self.enabled && self.host.is_empty() {
            return Err("MQTT server host is required when the server is enabled".into());
        }
        if self.port == 0 {
            return Err("MQTT server port out of range".into());
        }
        if self.username.len() > MAX_USERNAME_BYTES || self.username.contains('\0') {
            return Err("invalid MQTT user name".into());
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
        if self.topic.is_empty() || !valid_topic(&self.topic) {
            return Err("invalid sensor topic".into());
        }
        if !valid_topic(&self.availability_topic) {
            return Err("invalid sensor availability topic".into());
        }
        if !valid_field(&self.field) {
            return Err("invalid sensor field".into());
        }
        match self.kind {
            SensorKind::Numeric => {
                if self.present.is_some() || self.absent.is_some() {
                    return Err("numeric sensors have no present or absent value".into());
                }
            }
            SensorKind::Boolean => {
                let (Some(present), Some(absent)) = (&self.present, &self.absent) else {
                    return Err("boolean sensors need present and absent values".into());
                };
                if !valid_state_text(present) || !valid_state_text(absent) {
                    return Err("invalid present or absent value".into());
                }
                if present.to_lowercase() == absent.to_lowercase() {
                    return Err("present and absent values must differ".into());
                }
            }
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

fn valid_topic(topic: &str) -> bool {
    topic.len() <= MAX_TOPIC_BYTES && !topic.contains(['#', '+', '\0'])
}

// Empty means the whole message. Otherwise it is a JSON Pointer (RFC 6901): "/" starts it, and "~"
// is only written as "~0" or "~1".
fn valid_field(field: &str) -> bool {
    if field.len() > MAX_FIELD_BYTES {
        return false;
    }
    if field.is_empty() {
        return true;
    }
    if !field.starts_with('/') {
        return false;
    }
    let mut chars = field.chars();
    while let Some(c) = chars.next() {
        if c == '~' && !matches!(chars.next(), Some('0' | '1')) {
            return false;
        }
    }
    true
}

fn valid_state_text(text: &str) -> bool {
    (1..=MAX_STATE_CHARS).contains(&text.chars().count())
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

use crate::builtin;
use crate::diagnostics::{self, Diagnostics};
use crate::infrared::{self, InfraredState};
use crate::keep_awake::KeepAwakePresence;
use crate::lock::{AbsenceAction, LockFacts, LockStage};
use crate::sensors::follow::FollowState;
use crate::sensors::presence::{self, CameraPart, SensorPresence, Verdict};
use crate::sensors::settings::PresenceSource;
use crate::sensors::{FollowSubject, SensorRuntime};
use crate::settings::{self, AmbientCurve, Settings};
use serde::{
    de::{MapAccess, SeqAccess, Visitor},
    Deserialize, Deserializer,
};
use serde_json::{json, Map, Number, Value};
use std::{
    collections::{BTreeMap, BTreeSet, VecDeque},
    path::PathBuf,
    time::{Instant, SystemTime, UNIX_EPOCH},
};

const MAX_ACTIONS: usize = 128;
const MAX_MONITORS: usize = 64;
const MAX_RESTORE_FAILURES: u8 = 3;
// Dims kept for disconnected or replaced monitors. Runtime only, never persisted.
const MAX_PARKED_DIMS: usize = 16;
// First face sample after a resume edge (display wake, battery to AC, protection re-enabled).
const RESUME_FIRST_SAMPLE_MS: f64 = 1000.0;
// No-face checks, one per ABSENCE_CONFIRM_INTERVAL_MS, that must follow the first one after a
// face before the absence counts (ADR 0057).
const ABSENCE_CONFIRM_CHECKS: u8 = 3;
const ABSENCE_CONFIRM_INTERVAL_MS: f64 = 1000.0;
// Waits before each camera retry after busy or unavailable; the last one repeats.
const CAMERA_RETRY_MS: [f64; 3] = [30_000.0, 60_000.0, 300_000.0];
// Tick interval, in sensor-clock milliseconds, while the armed lock stage waits for its delay.
const ARMED_TICK_MS: u64 = 1000;

#[derive(Clone, Debug, Default)]
pub struct CoreOptions {
    pub config_path: Option<PathBuf>,
    pub os_locale: Option<String>,
}

#[derive(Clone, Debug)]
struct Feature {
    supported: bool,
    observed: Option<f64>,
    raw: Option<f64>,
    min: f64,
    max: f64,
    desired: Option<f64>,
    status: String,
    owned: bool,
    ownership_checked_target: Option<f64>,
    reasons: Vec<String>,
}

#[derive(Clone, Debug)]
struct Monitor {
    id: String,
    name: String,
    identity: String,
    path: String,
    generation: u64,
    display_state: String,
    brightness: Feature,
    volume: Feature,
    baseline: Option<f64>,
    // Ambient follow target for the current built-in level. Runtime only.
    follow_raw: Option<f64>,
    presence_dimmed: bool,
    saver_dimmed: bool,
    // Consecutive failed wake readbacks or restore writes while ownership is kept.
    restore_failures: u8,
    manual_override: bool,
    wake_ownership_check: bool,
    // Main display flag from the shell (macOS CGDisplayIsMain). Only Automatic monitored display
    // reads it; re-discovery replaces it with the reported value.
    primary: bool,
}

// The screen that represents "I am looking at it" for the camera. Resolved on every snapshot.
#[derive(Clone, Debug, PartialEq, Eq)]
enum Monitored {
    BuiltIn,
    Monitor(String),
}

#[derive(Clone, Debug)]
struct Action {
    id: u64,
    monitor_id: String,
    generation: u64,
    kind: String,
    value: Option<f64>,
    target: Option<f64>,
}

// A dim this core left on a monitor that was disconnected or replaced. Runtime only, never persisted.
#[derive(Clone, Debug)]
struct ParkedDim {
    // The user's level, rounded to a whole raw unit.
    baseline: f64,
    // The raw value this core wrote, which the device still held when the monitor went away.
    dimmed_raw: f64,
}

pub struct Core {
    settings: Settings,
    config_path: Option<PathBuf>,
    // Accepted by tv_create for ABI compatibility; no longer affects snapshot content.
    #[allow(dead_code)]
    os_locale: String,
    monitors: BTreeMap<String, Monitor>,
    connection_generations: BTreeMap<String, u64>,
    actions: VecDeque<Action>,
    revision: u64,
    next_id: u64,
    camera_generation: u64,
    camera_status: String,
    // Consecutive busy or unavailable reports. Runtime only; reset by a sample or a resume.
    camera_failures: u32,
    on_battery: Option<bool>,
    saver_state: String,
    low_light: bool,
    usable_light_samples: u8,
    resume_pending: bool,
    last_presence_ms: u64,
    // Result of the latest accepted face-mode sample; cleared on any camera generation change.
    last_presence: Option<&'static str>,
    // Monotonic positive evidence for the independent keep-awake consumer. Snapshot reads never
    // renew the lease.
    keep_awake_presence: KeepAwakePresence,
    session_active: bool,
    // True only after the shell reported the session inactive. Runtime only, never persisted.
    session_inactive_reported: bool,
    // Lock-on-absence stage. Runtime only, never persisted.
    lock: crate::lock::LockState,
    closed: bool,
    // Built-in display state reported by the shell. Runtime only, never persisted.
    builtin_available: bool,
    builtin_percent: Option<f64>,
    calibrating: bool,
    // Built-in protection opt-in and hold state from the shell. Runtime only, never persisted.
    builtin: builtin::BuiltIn,
    // Monitors at or below the presence brightness threshold. Runtime only, never persisted.
    below_threshold: BTreeSet<String>,
    // Dims left on monitors that were disconnected or replaced, keyed by monitor id. Runtime only.
    parked_dims: BTreeMap<String, ParkedDim>,
    // Decision lines for the shell to drain. Runtime only, never persisted.
    diagnostics: Diagnostics,
    // Infrared sensor state for the selected camera. Runtime only, never persisted.
    infrared: InfraredState,
    // Capture time of the latest accepted infrared_status, for ordering. Runtime only.
    last_infrared_ms: u64,
    // Largest captured_at_ms of any accepted presence_observation or infrared_status: the clock
    // of the sensor policy. Runtime only.
    last_accepted_ms: u64,
    // Sensor of the accepted observation behind last_presence: "color" or "infrared".
    last_presence_sensor: Option<&'static str>,
    // Detector confidence of the accepted observation behind last_presence; never persisted or logged.
    last_face_confidence: Option<f64>,
    // Absence confirmation of the camera. None: no presence to lose, so a no-face check is an
    // absence at once. Some(0): the last valid result was a face. Some(1..=3): that many no-face
    // checks since the face; the next one after Some(3) confirms the absence. Runtime only.
    misses_since_face: Option<u8>,
    // Home Assistant sensor state from the sensor_state commands. Runtime only, never persisted.
    sensors: SensorRuntime,
    // Presence from the boolean sensor and the verdict it last reported. Runtime only.
    sensor_presence: SensorPresence,
    // An absence could arm the lock, but the command was not a sensor command, and only those move the
    // sensor clock. The shell is asked for a sensor tick until the next sensor command. Runtime only.
    lock_arm_needs_tick: bool,
}

impl Core {
    fn bump_camera_generation(&mut self) {
        self.camera_generation = self.camera_generation.saturating_add(1);
        self.last_presence = None;
        self.last_presence_sensor = None;
        self.last_face_confidence = None;
        // The infrared retry wait is not ended here. Only a settings save and a camera resume end
        // it, so power, display, brightness and lock events keep a pending failure.
        self.keep_awake_presence.invalidate();
    }

    pub fn new(options: CoreOptions) -> Result<Self, String> {
        let settings = options
            .config_path
            .as_deref()
            .map(settings::load)
            .transpose()?
            .unwrap_or_default();
        let sensors = SensorRuntime::new(&settings.sensors.items);
        Ok(Self {
            settings,
            config_path: options.config_path,
            os_locale: options.os_locale.unwrap_or_else(|| "en-US".into()),
            monitors: BTreeMap::new(),
            connection_generations: BTreeMap::new(),
            actions: VecDeque::new(),
            revision: 1,
            next_id: 1,
            camera_generation: 1,
            camera_status: "unknown".into(),
            camera_failures: 0,
            on_battery: None,
            saver_state: "unknown".into(),
            low_light: false,
            usable_light_samples: 0,
            resume_pending: false,
            last_presence_ms: 0,
            last_presence: None,
            last_presence_sensor: None,
            last_face_confidence: None,
            misses_since_face: None,
            keep_awake_presence: KeepAwakePresence::default(),
            session_active: false,
            session_inactive_reported: false,
            lock: crate::lock::LockState::new(),
            closed: false,
            builtin_available: false,
            builtin_percent: None,
            calibrating: false,
            builtin: Default::default(),
            below_threshold: BTreeSet::new(),
            parked_dims: BTreeMap::new(),
            diagnostics: Diagnostics::default(),
            infrared: InfraredState::new(),
            last_infrared_ms: 0,
            last_accepted_ms: 0,
            sensors,
            sensor_presence: SensorPresence::new(),
            lock_arm_needs_tick: false,
        })
    }

    pub fn settings(&self) -> Result<Settings, String> {
        Ok(self.settings.clone())
    }

    pub fn submit_json(&mut self, bytes: &[u8]) -> Result<(), String> {
        if bytes.len() > 64 * 1024 {
            return Err("input exceeds 64 KiB".into());
        }
        let value = parse_json_unique(bytes)?;
        let kind = value
            .get("type")
            .and_then(Value::as_str)
            .ok_or("command type is required")?;
        reject_unknown_fields(
            &value,
            match kind {
                "monitor_discovered" => &["type", "monitor"][..],
                "monitor_disconnected" => &["type", "monitor_id"],
                "monitor_observed" => &["type", "monitor_id", "generation", "brightness", "volume"],
                "monitor_display_state" => &["type", "monitor_id", "generation", "state"],
                "presence_observation" => &[
                    "type",
                    "status",
                    "captured_at_ms",
                    "camera_generation",
                    "camera_status",
                    "sensor",
                    "confidence",
                ],
                "infrared_status" => &["type", "status", "captured_at_ms", "camera_generation"],
                "keep_awake_session" => &["type", "active"],
                "camera_status" => &["type", "status", "generation"],
                "power" => &["type", "on_battery"],
                "screensaver" => &["type", "state"],
                "set_brightness" | "set_volume" => &[
                    "type",
                    "monitor_id",
                    "value",
                    "revision",
                    "connection_generation",
                ],
                "update_settings" => &["type", "settings", "revision"],
                "hardware_result" => &["type", "action_id", "generation", "ok", "value", "error"],
                "builtin_display" => &[
                    "type",
                    "available",
                    "brightness",
                    "calibrating",
                    "protectable",
                    "holding",
                ],
                "lock_result" => &["type", "token", "ok", "error"],
                "sensor_state" => &["type", "at_ms", "connection", "error", "values"],
                "sensor_tick" => &["type", "at_ms"],
                "sensor_calibration" => &["type", "monitor_id", "active"],
                "shutdown" => &["type"],
                _ => return Err(format!("unknown command type: {kind}")),
            },
        )?;
        if self.closed && kind != "hardware_result" {
            return Err("core is shut down".into());
        }
        // Only the sensor commands move the sensor clock, so only they may arm the lock on an absence.
        let sensor_command = matches!(kind, "sensor_state" | "sensor_tick");
        match kind {
            "monitor_discovered" => self.discover(&value)?,
            "monitor_disconnected" => self.disconnect(&value)?,
            "monitor_observed" => self.observe_monitor(&value)?,
            "monitor_display_state" => self.display_state(&value)?,
            "presence_observation" => self.presence(&value)?,
            "infrared_status" => self.infrared_status(&value)?,
            "keep_awake_session" => self.keep_awake_session(&value)?,
            "power" => {
                if !value
                    .get("on_battery")
                    .map(|v| v.is_boolean() || v.is_null())
                    .unwrap_or(false)
                {
                    return Err("on_battery must be boolean or null".into());
                }
                let was_on_battery = self.on_battery == Some(true);
                self.on_battery = value.get("on_battery").and_then(Value::as_bool);
                self.bump_camera_generation();
                if self.settings.suspend_presence_on_battery
                    && self.on_battery != Some(false)
                    && !self.sensor_decides()
                {
                    for m in self.monitors.values_mut() {
                        m.presence_dimmed = false;
                    }
                    self.builtin.clear_presence();
                }
                if was_on_battery
                    && self.on_battery == Some(false)
                    && self.settings.suspend_presence_on_battery
                {
                    self.begin_camera_resume();
                }
                self.reconcile_camera();
                self.reconcile_all()?;
            }
            "camera_status" => {
                if let Some(gen) = value.get("generation").and_then(Value::as_u64) {
                    if gen != self.camera_generation {
                        return Ok(());
                    }
                }
                let status = string(&value, "status")?.to_owned();
                if ![
                    "unknown",
                    "ready",
                    "unavailable",
                    "busy",
                    "permission",
                    "error",
                ]
                .contains(&status.as_str())
                {
                    return Err("invalid camera status".into());
                }
                let previous_status = self.camera_status.clone();
                self.camera_status = status;
                if ["unavailable", "busy"].contains(&self.camera_status.as_str()) {
                    self.note_camera_failure();
                } else if self.camera_status == "unknown"
                    && ["unavailable", "busy"].contains(&previous_status.as_str())
                {
                    // Retry probe: sample after the resume delay, not the normal interval.
                    self.resume_pending = true;
                    self.diagnostics.push(
                        "camera_retry",
                        None,
                        &format!("failures={}", self.camera_failures),
                    );
                }
                self.reconcile_camera();
                if ["unavailable", "busy", "permission", "error"]
                    .contains(&self.camera_status.as_str())
                {
                    // A camera failure does not end the sensor's verdict, so the sensor keeps its dims.
                    if !self.sensor_decides() {
                        self.keep_awake_presence.invalidate();
                        for monitor in self.monitors.values_mut() {
                            monitor.presence_dimmed = false;
                        }
                        self.builtin.clear_presence();
                    }
                    self.reconcile_all()?;
                }
            }
            "screensaver" => {
                let state = value
                    .get("state")
                    .and_then(Value::as_str)
                    .ok_or("screensaver state required")?
                    .to_owned();
                if !["unknown", "inactive", "active", "unavailable"].contains(&state.as_str()) {
                    return Err("invalid screensaver state".into());
                }
                // The end of a screensaver is proof of presence: the sensor needs a new present first.
                let leaving_active = self.saver_state == "active" && state != "active";
                self.saver_state = state;
                if leaving_active {
                    self.note_someone_here_after_hold()?;
                }
                self.reconcile_all()?;
            }
            "set_brightness" | "set_volume" => {
                self.manual_set(kind, &value)?;
                if kind == "set_brightness" {
                    self.sensor_follow_refresh()?;
                }
            }
            "update_settings" => self.update_settings(&value)?,
            "hardware_result" => self.hardware_result(&value)?,
            "lock_result" => self.lock_result(&value)?,
            "builtin_display" => self.builtin_display(&value)?,
            "sensor_state" => {
                if let Some(fields) = self.sensors.apply_state(&value)? {
                    self.diagnostics.push("sensor_connection", None, &fields);
                }
                self.sensor_follow_refresh()?;
            }
            "sensor_tick" => {
                self.sensors.tick(&value)?;
                self.sensor_follow_refresh()?;
            }
            "sensor_calibration" => {
                let id = string(&value, "monitor_id")?.to_owned();
                let active = value
                    .get("active")
                    .and_then(Value::as_bool)
                    .ok_or("active must be boolean")?;
                self.sensors.set_calibrating(&id, active);
                self.sensor_follow_refresh()?;
            }
            "shutdown" => self.shutdown_policy()?,
            _ => return Err(format!("unknown command type: {kind}")),
        }
        if sensor_command {
            // The sensor clock has been read for this command, so a later absence may arm the lock.
            self.lock_arm_needs_tick = false;
        }
        // The sensor state comes first, since the camera mode and the threshold gate depend on it. The
        // verdict then sets the dims, keep awake and lock progress before the lock is synced.
        self.sync_sensor_presence();
        self.sync_brightness_gate();
        self.apply_sensor_presence(sensor_command)?;
        self.sync_lock();
        self.sync_builtin_diagnostics();
        self.revision = self.revision.saturating_add(1);
        Ok(())
    }

    fn discover(&mut self, v: &Value) -> Result<(), String> {
        let m = v.get("monitor").ok_or("monitor is required")?;
        reject_unknown_fields(
            m,
            &[
                "id",
                "name",
                "identity_status",
                "connection_path",
                "brightness",
                "volume",
                "primary",
            ],
        )?;
        let id = string(m, "id")?;
        let name = string(m, "name")?;
        let identity = string(m, "identity_status")?;
        let path = string(m, "connection_path")?;
        if !["stable", "ambiguous"].contains(&identity) {
            return Err("invalid identity_status".into());
        }
        if !self.monitors.contains_key(id) && self.monitors.len() >= MAX_MONITORS {
            return Err("monitor limit reached".into());
        }
        let mut brightness = feature(m.get("brightness"), identity)?;
        let volume = feature(m.get("volume"), identity)?;
        // Absent means not the main display. Validated before any state changes.
        let primary = match m.get("primary") {
            None => false,
            Some(flag) => flag.as_bool().ok_or("primary must be boolean")?,
        };
        let mut baseline = brightness.raw;
        let discovered_fields = format!(
            "raw={} baseline={}",
            diagnostics::number_or_none(brightness.raw),
            diagnostics::number_or_none(baseline)
        );
        let generation = self
            .connection_generations
            .get(id)
            .copied()
            .unwrap_or(0)
            .saturating_add(1);
        self.connection_generations
            .insert(id.to_owned(), generation);
        self.actions.retain(|a| a.monitor_id != id);
        self.bump_camera_generation();
        // A replacement drops the old Monitor, so a dim it still holds is parked before it goes.
        self.park_dim(id);
        // A discovered monitor starts without sensor follow state, as after a disconnect.
        self.sensors.forget_monitor(id);
        // A dim this core left on the device resumes only when the monitor returns at the same
        // dimmed level. Any other level is the monitor's or the user's, so it is adopted as before.
        // Only a stable, supported rediscovery consumes the entry. An ambiguous or unsupported
        // report cannot tell whether the device still holds the dim, so the entry stays parked.
        let resumed = if identity == "stable" && brightness.supported {
            self.parked_dims.remove(id).filter(|p| {
                brightness
                    .raw
                    .is_some_and(|raw| (raw - p.dimmed_raw).abs() <= 0.5)
            })
        } else {
            None
        };
        if let Some(p) = &resumed {
            baseline = Some(p.baseline);
            // Ownership makes reconcile read the device first, then write the baseline back.
            brightness.owned = true;
        }
        self.monitors.insert(
            id.into(),
            Monitor {
                id: id.into(),
                name: name.into(),
                identity: identity.into(),
                path: path.into(),
                generation,
                display_state: "unknown".into(),
                brightness,
                volume,
                baseline,
                follow_raw: None,
                presence_dimmed: false,
                saver_dimmed: false,
                restore_failures: 0,
                manual_override: false,
                wake_ownership_check: false,
                primary,
            },
        );
        self.diagnostics
            .push("monitor_discovered", Some(id), &discovered_fields);
        if resumed.is_some() {
            self.diagnostics.push(
                "dim_resumed",
                Some(id),
                &format!("baseline={}", diagnostics::number_or_none(baseline)),
            );
        }
        // Follow runs after discovery sets the baseline, so the response carries the write.
        if self.settings.sensors.brightness_enabled {
            return self.refresh_follow();
        }
        self.recompute_follow(Some(id));
        if resumed.is_some()
            || self
                .monitors
                .get(id)
                .is_some_and(|m| m.follow_raw.is_some())
        {
            self.reconcile_all()?;
        }
        Ok(())
    }

    fn disconnect(&mut self, v: &Value) -> Result<(), String> {
        let id = string(v, "monitor_id")?.to_owned();
        let generation = self.connection_generations.entry(id.clone()).or_default();
        *generation = generation.saturating_add(1);
        // The Monitor is about to be dropped, so a dim it still holds is parked before its state goes.
        self.park_dim(&id);
        self.monitors.remove(&id);
        self.sensors.forget_monitor(&id);
        self.diagnostics
            .push("monitor_disconnected", Some(id.as_str()), "");
        self.actions.retain(|a| a.monitor_id != id);
        self.reconcile_camera();
        Ok(())
    }

    // Remembers a dim this core still holds on a monitor, so that losing the Monitor does not adopt
    // the dimmed level as the user's choice. Only a value this core wrote that differs from the
    // baseline is parked. Called before the Monitor is dropped or replaced.
    fn park_dim(&mut self, id: &str) {
        let Some(m) = self.monitors.get(id) else {
            return;
        };
        if !m.brightness.owned {
            return;
        }
        let (Some(baseline), Some(dimmed_raw)) = (m.baseline, m.brightness.raw) else {
            return;
        };
        if (dimmed_raw - baseline).abs() <= 0.5 {
            return;
        }
        if !self.parked_dims.contains_key(id) && self.parked_dims.len() >= MAX_PARKED_DIMS {
            // BTreeMap keeps no insertion order, so the first id in key order is dropped.
            if let Some(first) = self.parked_dims.keys().next().cloned() {
                self.parked_dims.remove(&first);
            }
        }
        self.parked_dims.insert(
            id.to_owned(),
            ParkedDim {
                baseline: baseline.round(),
                dimmed_raw,
            },
        );
    }

    fn observe_monitor(&mut self, v: &Value) -> Result<(), String> {
        let id = string(v, "monitor_id")?.to_owned();
        let generation = number_u64(v, "generation")?;
        let monitor = self.monitors.get_mut(&id).ok_or("unknown monitor")?;
        if generation != monitor.generation {
            return Ok(());
        }
        for key in ["brightness", "volume"] {
            if let Some(obj) = v.get(key) {
                if let Some(val) = obj
                    .get("raw")
                    .and_then(Value::as_f64)
                    .or_else(|| obj.get("value").and_then(Value::as_f64))
                {
                    let feature = if key == "brightness" {
                        &mut monitor.brightness
                    } else {
                        &mut monitor.volume
                    };
                    if key == "brightness"
                        && feature.owned
                        && feature
                            .raw
                            .map(|last| (last - val).abs() > 0.0001)
                            .unwrap_or(false)
                    {
                        monitor.baseline = Some(val);
                        if monitor.presence_dimmed || monitor.saver_dimmed {
                            monitor.manual_override = true;
                        }
                        feature.owned = false;
                    }
                    feature.observed = Some(val);
                    feature.raw = Some(val);
                    feature.status = "ready".into();
                }
            }
        }
        Ok(())
    }

    fn display_state(&mut self, v: &Value) -> Result<(), String> {
        let id = string(v, "monitor_id")?.to_owned();
        let generation = number_u64(v, "generation")?;
        let state = string(v, "state")?;
        if !["unknown", "awake", "asleep"].contains(&state) {
            return Err("invalid display state".into());
        }
        let protected = self.is_protected(&id);
        let monitor = self.monitors.get_mut(&id).ok_or("unknown monitor")?;
        if generation != monitor.generation {
            return Ok(());
        }
        if monitor.display_state == state {
            return Ok(());
        }
        let was_asleep = monitor.display_state == "asleep";
        monitor.display_state = state.into();
        self.diagnostics.push(
            "display_state",
            Some(id.as_str()),
            &format!("state={state}"),
        );
        monitor.restore_failures = 0;
        monitor.presence_dimmed = false;
        monitor.brightness.ownership_checked_target = None;
        monitor.wake_ownership_check = if state == "asleep" {
            false
        } else {
            was_asleep || monitor.wake_ownership_check
        };
        let resumed_display =
            was_asleep && state == "awake" && Self::monitor_is_camera_eligible(monitor, protected);
        self.actions.retain(|action| action.monitor_id != id);
        self.bump_camera_generation();
        if resumed_display {
            self.begin_camera_resume();
        }
        self.reconcile_camera();
        self.recompute_follow(Some(id.as_str()));
        self.reconcile_all()
    }

    fn manual_set(&mut self, kind: &str, v: &Value) -> Result<(), String> {
        let id = string(v, "monitor_id")?.to_owned();
        let value = number(v, "value")?;
        if !(0.0..=100.0).contains(&value) {
            return Err("control value must be in 0..=100".into());
        }
        reject_unknown_fields(
            v,
            &[
                "type",
                "monitor_id",
                "value",
                "revision",
                "connection_generation",
            ],
        )?;
        let expected_generation = if v.get("connection_generation").is_some() {
            Some(number_u64(v, "connection_generation")?)
        } else {
            None
        };
        let action_generation = self.revision.saturating_add(1);
        let m = self.monitors.get_mut(&id).ok_or("unknown monitor")?;
        if expected_generation.is_some_and(|generation| generation != m.generation) {
            return Err("stale connection_generation".into());
        }
        if m.identity != "stable" {
            return Ok(());
        }
        let feature = if kind == "set_brightness" {
            &mut m.brightness
        } else {
            &mut m.volume
        };
        if !feature.supported {
            feature.status = "unsupported".into();
            return Ok(());
        }
        if m.display_state == "asleep" {
            feature.status = "suspended_display_sleep".into();
            return Ok(());
        }
        // DDC devices report whole raw units, so the stored level is rounded like the write. An
        // unrounded baseline never matches the readback and makes ownership checks loop.
        let raw = map_normalized(value, feature.min, feature.max)
            .round()
            .clamp(feature.min, feature.max);
        // Reserve the action before changing desired values or brightness ownership. A full
        // bounded queue must leave keyboard intent and protection state untouched.
        enqueue(
            &mut self.actions,
            &mut self.next_id,
            &id,
            action_generation,
            kind,
            Some(raw),
            None,
        )?;
        feature.desired = Some(raw);
        feature.status = "pending".into();
        if kind == "set_brightness" {
            m.baseline = Some(raw);
            m.manual_override = true;
            m.restore_failures = 0;
            // A sensor-following monitor holds at the value the user set, so a later reconcile does
            // not write the sensor's target over it.
            if self.sensors.hold(&id) {
                m.follow_raw = None;
            }
            // Defensive: clears a stale entry if a shell ever sets brightness for a parked id. A
            // parked id never has a stable, supported Monitor, so the checks above return first.
            self.parked_dims.remove(&id);
            self.diagnostics
                .push("manual_set", Some(id.as_str()), &format!("raw={raw}"));
        }
        Ok(())
    }

    fn update_settings(&mut self, v: &Value) -> Result<(), String> {
        let mut next = self.settings.clone();
        let obj = v
            .get("settings")
            .and_then(Value::as_object)
            .ok_or("settings object required")?;
        for (key, val) in obj {
            match key.as_str() {
                "schema_version" => {
                    next.schema_version =
                        val.as_u64().ok_or("schema_version must be integer")? as u32
                }
                "locale" => next.locale = val.as_str().ok_or("locale must be string")?.to_owned(),
                "presence_sampling_interval_s" => {
                    next.presence_sampling_interval_s =
                        val.as_f64().ok_or("interval must be number")?
                }
                "return_sampling_interval_s" => {
                    next.return_sampling_interval_s =
                        val.as_f64().ok_or("interval must be number")?
                }
                "suspend_presence_on_battery" => {
                    next.suspend_presence_on_battery =
                        val.as_bool().ok_or("setting must be boolean")?
                }
                "presence_protection_enabled" => {
                    next.presence_protection_enabled =
                        val.as_bool().ok_or("setting must be boolean")?
                }
                "keep_awake_with_presence" => {
                    next.keep_awake_with_presence =
                        val.as_bool().ok_or("setting must be boolean")?
                }
                "lock_on_absence" => {
                    next.lock_on_absence = val.as_bool().ok_or("setting must be boolean")?
                }
                "lock_delay_s" => {
                    next.lock_delay_s = val.as_f64().ok_or("lock delay must be number")?
                }
                "face_confidence_percent" => {
                    next.face_confidence_percent =
                        val.as_f64().ok_or("face confidence must be number")?
                }
                // A non-string fails the whole update. validate() rejects unknown strings.
                "absence_action" => {
                    next.absence_action =
                        val.as_str().ok_or("unsupported absence action")?.to_owned()
                }
                "presence_min_brightness_percent" => {
                    next.presence_min_brightness_percent =
                        val.as_f64().ok_or("threshold must be number")?
                }
                "always_on_camera" => {
                    next.always_on_camera = val.as_bool().ok_or("setting must be boolean")?
                }
                "screensaver_protection_enabled" => {
                    next.screensaver_protection_enabled =
                        val.as_bool().ok_or("setting must be boolean")?
                }
                "launch_at_login" => {
                    next.launch_at_login = val.as_bool().ok_or("setting must be boolean")?
                }
                "hardware_keys_enabled" => {
                    next.hardware_keys_enabled = val.as_bool().ok_or("setting must be boolean")?
                }
                "osd_brightness_enabled" => {
                    next.osd_brightness_enabled = val.as_bool().ok_or("setting must be boolean")?
                }
                "osd_volume_enabled" => {
                    next.osd_volume_enabled = val.as_bool().ok_or("setting must be boolean")?
                }
                "brightness_key_step" => {
                    let n = val.as_u64().ok_or("key step must be integer")?;
                    next.brightness_key_step =
                        u8::try_from(n).map_err(|_| "key step out of range")?;
                }
                "volume_key_step" => {
                    let n = val.as_u64().ok_or("key step must be integer")?;
                    next.volume_key_step = u8::try_from(n).map_err(|_| "key step out of range")?;
                }
                "inference_device" => {
                    next.inference_device = val
                        .as_str()
                        .ok_or("inference_device must be string")?
                        .to_owned()
                }
                "selected_camera_id" => {
                    if val.is_null() {
                        next.selected_camera_id = None;
                        next.camera_history.clear();
                    } else {
                        let id = val
                            .as_str()
                            .ok_or("selected_camera_id must be string or null")?;
                        // Most recent first, deduplicated and bounded. The history is derived
                        // from selections only, so clients cannot set it directly.
                        next.camera_history.retain(|known| known.as_str() != id);
                        next.camera_history.insert(0, id.to_owned());
                        next.camera_history.truncate(settings::MAX_CAMERA_HISTORY);
                        next.selected_camera_id = Some(id.to_owned());
                    }
                }
                "camera_history" => return Err("camera_history is read-only".into()),
                // Same rules as the webcam selection: null is Automatic, a string moves to the front.
                "monitored_display_id" => {
                    if val.is_null() {
                        next.monitored_display_id = None;
                        next.monitored_display_history.clear();
                    } else {
                        let id = val
                            .as_str()
                            .ok_or("monitored_display_id must be string or null")?;
                        next.monitored_display_history
                            .retain(|known| known.as_str() != id);
                        next.monitored_display_history.insert(0, id.to_owned());
                        next.monitored_display_history
                            .truncate(settings::MAX_MONITORED_HISTORY);
                        next.monitored_display_id = Some(id.to_owned());
                    }
                }
                "monitored_display_history" => {
                    return Err("monitored_display_history is read-only".into())
                }
                "screensaver_targets" => {
                    next.screensaver_targets =
                        serde_json::from_value(val.clone()).map_err(|e| e.to_string())?
                }
                // Replaces the whole map, like screensaver_targets. Entries for displays that are
                // not connected are kept and checked by validate().
                "presence_min_brightness_by_display" => {
                    next.presence_min_brightness_by_display =
                        serde_json::from_value(val.clone()).map_err(|e| e.to_string())?
                }
                "ambient_follow_enabled" => {
                    next.ambient_follow_enabled = val.as_bool().ok_or("setting must be boolean")?
                }
                "ambient_curves" => {
                    next.ambient_curves =
                        serde_json::from_value(val.clone()).map_err(|e| e.to_string())?
                }
                "protection_disabled" => {
                    next.protection_disabled =
                        serde_json::from_value(val.clone()).map_err(|e| e.to_string())?
                }
                "builtin_auto_brightness_off_on_protection" => {
                    next.builtin_auto_brightness_off_on_protection =
                        val.as_bool().ok_or("setting must be boolean")?
                }
                "infrared_presence" => {
                    next.infrared_presence = val.as_bool().ok_or("setting must be boolean")?
                }
                // Replaces the whole object. The message is fixed so it never echoes an address,
                // token, entity ID or sensor name; validate() below checks the rules.
                "sensors" => {
                    next.sensors = serde_json::from_value(val.clone())
                        .map_err(|_| "invalid sensors settings".to_owned())?
                }
                _ => return Err(format!("unknown setting: {key}")),
            }
        }
        next.validate()?;
        if let Some(path) = &self.config_path {
            settings::store(path, &next)?;
        }
        let camera_changed = next.selected_camera_id != self.settings.selected_camera_id;
        let presence_reenabled =
            !self.settings.presence_protection_enabled && next.presence_protection_enabled;
        let keep_awake_reenabled =
            !self.settings.keep_awake_with_presence && next.keep_awake_with_presence;
        // A save that changes nothing (for example reselecting the current front) keeps the
        // camera generation, so in-flight samples and the camera session are not restarted.
        // The monitored display is not camera input until its gating step, so changing it must not
        // restart the camera. It is left out of the comparison.
        let mut camera_next = next.clone();
        camera_next.monitored_display_id = self.settings.monitored_display_id.clone();
        camera_next.monitored_display_history = self.settings.monitored_display_history.clone();
        // The on-screen indicator switches are read by the shells only, so they are left out too.
        camera_next.osd_brightness_enabled = self.settings.osd_brightness_enabled;
        camera_next.osd_volume_enabled = self.settings.osd_volume_enabled;
        // The shells read the minimum from every snapshot, so a new value applies to the next
        // check. A new camera generation would drop the reading the user is calibrating against.
        camera_next.face_confidence_percent = self.settings.face_confidence_percent;
        // Only these three sensor fields change the camera. Other sensor changes, such as the items,
        // keep the camera generation as well.
        if next.sensors.presence_source == self.settings.sensors.presence_source
            && next.sensors.presence_sensor_id == self.settings.sensors.presence_sensor_id
            && next.sensors.absence_wait_s == self.settings.sensors.absence_wait_s
        {
            camera_next.sensors = self.settings.sensors.clone();
        }
        let settings_changed = camera_next != self.settings;
        // An armed lock timed its absence on the clock of the presence source it was armed by, so a
        // change of source or of the bound sensor starts its wait again.
        let presence_changed = next.sensors.presence_source
            != self.settings.sensors.presence_source
            || next.sensors.presence_sensor_id != self.settings.sensors.presence_sensor_id;
        // Per-monitor protection: a monitor that becomes unprotected drops its dims (reconcile_all
        // restores it).
        for m in self.monitors.values_mut() {
            let was_protected = !self.settings.protection_disabled.contains(&m.id);
            let now_protected = !next.protection_disabled.contains(&m.id);
            if was_protected && !now_protected {
                m.presence_dimmed = false;
                m.saver_dimmed = false;
            }
        }
        let b_was = !self
            .settings
            .protection_disabled
            .contains(builtin::BUILTIN_ID);
        let b_now = !next.protection_disabled.contains(builtin::BUILTIN_ID);
        if b_was && !b_now {
            self.builtin.presence_dimmed = false;
        }
        self.settings = next;
        self.sensors.configure(&self.settings.sensors.items);
        if presence_changed {
            self.lock.forget_arming();
        }
        if settings_changed {
            self.bump_camera_generation();
            // A settings save ends an infrared retry wait.
            self.infrared.on_generation_change();
        }
        if camera_changed {
            self.camera_status = "unknown".into();
            self.last_presence_ms = 0;
            self.last_presence = None;
            self.last_presence_sensor = None;
            self.last_face_confidence = None;
            self.misses_since_face = None;
            self.low_light = false;
            self.usable_light_samples = 0;
            // The infrared capability belongs to the old camera; the shell reports it again.
            self.last_infrared_ms = 0;
            self.infrared.on_camera_change();
        }
        if presence_reenabled || keep_awake_reenabled {
            self.begin_camera_resume();
        }
        self.reconcile_camera();
        self.refresh_follow()
    }

    fn keep_awake_session(&mut self, v: &Value) -> Result<(), String> {
        let active = v
            .get("active")
            .and_then(Value::as_bool)
            .ok_or("active must be boolean")?;
        // Recorded even when keep-awake is off, so the lock stage still sees the session state.
        // Going from locked to active is an unlock: the sensor needs a new present first (FR-027a).
        let unlocked = active && self.session_inactive_reported;
        self.session_inactive_reported = !active;
        if active == self.session_active {
            return Ok(());
        }
        self.session_active = active;
        if unlocked {
            self.note_someone_here_after_hold()?;
        }
        if !self.settings.keep_awake_with_presence {
            self.reconcile_camera();
            return Ok(());
        }
        self.bump_camera_generation();
        // While a screensaver hold runs, the presence dims stay: the brightness stays reduced under
        // the screensaver (decision D3). The other clears still end the hold. The sensor's verdict
        // owns its dims, so the session change does not clear them.
        if !active && !self.lock.screensaver_held() && !self.sensor_decides() {
            for monitor in self.monitors.values_mut() {
                monitor.presence_dimmed = false;
            }
            self.builtin.clear_presence();
        }
        if active {
            self.begin_camera_resume();
        }
        self.reconcile_camera();
        self.reconcile_all()
    }

    fn presence(&mut self, v: &Value) -> Result<(), String> {
        let status = string(v, "status")?;
        let ts = number_u64(v, "captured_at_ms")?;
        let gen = number_u64(v, "camera_generation")?;
        // Optional sensor of the observation. Absent, null or "color" is the color sensor.
        let infrared_sensor = match v.get("sensor") {
            None | Some(Value::Null) => false,
            Some(sensor) => match sensor.as_str() {
                Some("color") => false,
                Some("infrared") => true,
                _ => return Err("invalid presence sensor".into()),
            },
        };
        if ![
            "present",
            "absent",
            "insufficient_light",
            "unavailable",
            "usable_light",
        ]
        .contains(&status)
        {
            return Err("invalid presence status".into());
        }
        // Infrared failures are reported through infrared_status, never as presence statuses.
        if infrared_sensor && !["present", "absent"].contains(&status) {
            return Err("invalid infrared presence status".into());
        }
        if status == "unavailable" {
            let camera_status = v
                .get("camera_status")
                .and_then(Value::as_str)
                .unwrap_or("unavailable");
            if !["unavailable", "busy", "permission", "error"].contains(&camera_status) {
                return Err("invalid unavailable camera status".into());
            }
        }
        // Optional detector confidence. Only a face result carries it, and a present key must be a
        // number, so null and strings are rejected. All of this runs before any state changes.
        let confidence = match v.get("confidence") {
            None => None,
            Some(value) => {
                let number = value
                    .as_f64()
                    .filter(|n| (0.0..=1.0).contains(n))
                    .ok_or("invalid presence confidence")?;
                if !["present", "absent"].contains(&status) {
                    return Err("invalid presence confidence".into());
                }
                Some(number)
            }
        };
        let now = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map_err(|e| e.to_string())?
            .as_millis() as u64;
        if gen != self.camera_generation
            || matches!(self.camera_mode(), "disabled" | "suspended")
            || ts <= self.last_presence_ms
            || ts > now
            || now.saturating_sub(ts) > 60_000
        {
            return Ok(());
        }
        self.last_presence_ms = ts;
        self.last_accepted_ms = self.last_accepted_ms.max(ts);
        let decides = self.sensor_decides();
        self.resume_pending = false;
        if status != "unavailable" {
            self.camera_status = "ready".into();
            self.camera_failures = 0;
        }
        // An infrared result restarts the infrared retry clock and clears the pending fallback.
        // A color result clears the pending fallback only.
        self.infrared.on_result(infrared_sensor);
        let sensor: &'static str = if infrared_sensor { "infrared" } else { "color" };
        match status {
            "present" => {
                if let Some(misses) = self.misses_since_face.filter(|&n| n > 0) {
                    self.diagnostics.push(
                        "absence_check_cancelled",
                        None,
                        &format!("misses={misses}"),
                    );
                }
                self.misses_since_face = Some(0);
                self.last_presence = Some("present");
                self.last_presence_sensor = Some(sensor);
                self.last_face_confidence = confidence;
                // Infrared results never clear low light; only color observations do.
                if !infrared_sensor {
                    self.low_light = false;
                    self.usable_light_samples = 0;
                }
                // With a sensor source the verdict applies the effects, so the camera adds none.
                if !decides {
                    self.apply_present_effects(ts, gen)?;
                }
            }
            "absent" => {
                if self.camera_mode() != "face" {
                    if !decides {
                        self.keep_awake_presence.invalidate();
                    }
                    return Ok(());
                }
                // After a face, an absence needs more no-face checks. Until then everything still
                // reports presence: keep awake, the dims and the lock stay as they are.
                if let Some(misses) = self
                    .misses_since_face
                    .filter(|&n| n < ABSENCE_CONFIRM_CHECKS)
                {
                    if misses == 0 {
                        self.diagnostics.push("absence_check_started", None, "");
                    }
                    self.misses_since_face = Some(misses + 1);
                    self.last_face_confidence = confidence;
                    return Ok(());
                }
                self.misses_since_face = None;
                if !decides {
                    self.keep_awake_presence.invalidate();
                }
                self.last_presence = Some("absent");
                self.last_presence_sensor = Some(sensor);
                self.last_face_confidence = confidence;
                if !decides {
                    self.apply_absent_effects(ts)?;
                }
            }
            "insufficient_light" => {
                if !decides {
                    self.keep_awake_presence.invalidate();
                }
                self.misses_since_face = None;
                self.last_presence = None;
                self.last_presence_sensor = None;
                self.last_face_confidence = None;
                self.low_light = true;
                self.usable_light_samples = 0;
                if !decides && self.brightness_presence_active() {
                    self.release_presence_dims();
                }
                self.reconcile_camera();
                self.reconcile_all()?;
            }
            "unavailable" => {
                if !decides {
                    self.keep_awake_presence.invalidate();
                }
                self.misses_since_face = None;
                self.last_presence = None;
                self.last_presence_sensor = None;
                self.last_face_confidence = None;
                self.camera_status = v
                    .get("camera_status")
                    .and_then(Value::as_str)
                    .unwrap_or("unavailable")
                    .into();
                if ["unavailable", "busy"].contains(&self.camera_status.as_str()) {
                    self.note_camera_failure();
                }
                if !decides && self.brightness_presence_active() {
                    self.release_presence_dims();
                }
                self.reconcile_camera();
                self.reconcile_all()?;
            }
            "usable_light" => {
                if !decides {
                    self.keep_awake_presence.invalidate();
                }
                self.usable_light_samples = self.usable_light_samples.saturating_add(1);
                if self.usable_light_samples >= 2 {
                    self.low_light = false;
                    self.usable_light_samples = 0;
                }
                self.reconcile_camera();
            }
            _ => return Err("invalid presence status".into()),
        }
        Ok(())
    }

    // Keep-awake evidence of a present sample, then the presence dims cleared while protection
    // is active. The camera generation tags the keep-awake evidence.
    fn apply_present_effects(&mut self, ts: u64, gen: u64) -> Result<(), String> {
        if self.settings.keep_awake_with_presence && self.session_active {
            self.keep_awake_presence.observe_present(
                ts,
                gen,
                self.settings.presence_sampling_interval_s,
                Instant::now(),
            );
        } else {
            self.keep_awake_presence.invalidate();
        }
        if self.brightness_presence_active() {
            self.clear_presence_dims_for_present();
        }
        self.reconcile_all()
    }

    // Dims the protected monitors and the built-in after a confirmed absence, then arms or
    // requests the lock at the clock value of that sample.
    fn apply_absent_effects(&mut self, ts: u64) -> Result<(), String> {
        if !self.brightness_presence_active() {
            return Ok(());
        }
        self.apply_absence_effects(ts, true)
    }

    // The dims and lock progress of a sensor verdict of absence, at the sensor clock value. The lock
    // arms only on a sensor command (see apply_sensor_presence).
    fn apply_sensor_absence(&mut self, at_ms: u64, sensor_command: bool) -> Result<(), String> {
        if !self.sensor_protection_active() {
            return Ok(());
        }
        // A stage that already runs is progressed as before; only an Idle stage waits for a sensor command.
        let may_arm = sensor_command || self.lock.stage() != LockStage::Idle;
        self.apply_absence_effects(at_ms, may_arm)
    }

    // Shared body of an absence: dims the monitors, then progresses the lock at the clock value of the
    // absence. `may_arm` false leaves an Idle stage alone.
    fn apply_absence_effects(&mut self, ts: u64, may_arm: bool) -> Result<(), String> {
        self.set_absence_dims();
        // Queues the dim writes of this sample first, so presence_dims_settled() sees them
        // when the lock facts are built in observe_lock_absence().
        self.reconcile_all()?;
        self.observe_lock_absence(ts, may_arm);
        Ok(())
    }

    // Marks the protected monitors and the built-in display as presence-dimmed for an absence.
    fn set_absence_dims(&mut self) {
        let protection_disabled = &self.settings.protection_disabled;
        for m in self.monitors.values_mut() {
            if m.display_state == "asleep" || protection_disabled.contains(&m.id) {
                continue;
            }
            if !m.presence_dimmed {
                self.diagnostics
                    .push("presence_dim", Some(m.id.as_str()), "");
            }
            m.presence_dimmed = true;
        }
        // Only a shell that reported the built-in as adjustable has one to dim.
        if self.builtin_available && self.builtin_protected() {
            if !self.builtin.presence_dimmed {
                self.diagnostics
                    .push("presence_dim", Some(builtin::BUILTIN_ID), "");
            }
            self.builtin.presence_dimmed = true;
        }
    }

    // Arms or requests the lock on an absence at this clock value. The stage arms on the absent
    // sample that produced the dim, then requests after the configured delay.
    fn observe_lock_absence(&mut self, ts: u64, may_arm: bool) {
        let before = self.lock.stage();
        if !may_arm && before == LockStage::Idle {
            // The clock of a non-sensor command is stale, so arming waits for the next sensor command.
            // The tick is asked for only while the option is on, so it is not requested forever.
            if self.settings.lock_on_absence {
                self.lock_arm_needs_tick = true;
            }
            return;
        }
        let delay_ms = (self.settings.lock_delay_s * 1000.0) as u64;
        let facts = self.lock_facts();
        self.lock.observe_absent(ts, delay_ms, facts);
        let after = self.lock.stage();
        if !matches!(before, LockStage::Armed { .. }) && matches!(after, LockStage::Armed { .. }) {
            let fields = format!("action={}", facts.action.as_str());
            self.diagnostics.push("lock_armed", None, &fields);
        }
        if !matches!(before, LockStage::Requested { .. })
            && matches!(after, LockStage::Requested { .. })
        {
            let action = self.lock.action(facts.action);
            let fields = format!("action={}", action.as_str());
            self.diagnostics.push("lock_requested", None, &fields);
        }
    }

    // Clears the presence dim on every monitor and on the built-in display.
    fn release_presence_dims(&mut self) {
        for m in self.monitors.values_mut() {
            clear_presence_dim(&mut self.diagnostics, m);
        }
        self.builtin.clear_presence();
    }

    // Someone is here again after an unlock or the end of a screensaver. The sensor needs a new present
    // first. With a sensor that decides, its dims go and the camera's old result is forgotten, so an
    // absence seen before the hold cannot dim or lock again.
    fn note_someone_here_after_hold(&mut self) -> Result<(), String> {
        self.sensor_presence.note_someone_here();
        if self.sensor_decides() {
            self.release_presence_dims();
            self.last_presence = None;
            self.last_presence_sensor = None;
            self.misses_since_face = None;
            self.reconcile_all()?;
        }
        Ok(())
    }

    // Clears the presence dims after a present sample or verdict. A manual change is kept only while
    // the screensaver holds the display.
    fn clear_presence_dims_for_present(&mut self) {
        for m in self.monitors.values_mut() {
            clear_presence_dim(&mut self.diagnostics, m);
            if !m.saver_dimmed {
                m.manual_override = false;
            }
        }
        self.builtin.clear_presence();
    }

    // The sensor decides presence while a sensor is chosen and the source uses it. The camera source
    // never does.
    fn sensor_decides(&self) -> bool {
        presence::Binding::of(&self.settings.sensors).is_some()
    }

    // The sensor's effects need protection on and some display awake. Battery power, the brightness
    // threshold and the camera do not stop them.
    fn sensor_protection_active(&self) -> bool {
        self.settings.presence_protection_enabled && !self.all_eligible_displays_asleep()
    }

    // In the combined source, the sensor holds the camera off while it says someone is here.
    fn sensor_holds_camera(&self) -> bool {
        self.settings.sensors.presence_source == PresenceSource::CameraAndSensor
            && self.sensor_presence.state() == presence::State::Present
    }

    // What the camera says for the combined verdict. Any mode but face is unknown. A face with no
    // result yet, or with an absence still being confirmed, is checking.
    fn camera_part(&self) -> CameraPart {
        if self.camera_mode() != "face" {
            return CameraPart::Unknown;
        }
        if self.confirming_absence() {
            return CameraPart::Checking;
        }
        match self.last_presence {
            Some("present") => CameraPart::Present,
            Some("absent") => CameraPart::Absent,
            _ => CameraPart::Checking,
        }
    }

    // The lock's detector: the sensor's confirmed absence with a sensor source, else the camera's face.
    fn detector_ready(&self) -> bool {
        if self.sensor_decides() {
            self.sensor_presence.confirmed_absent()
        } else {
            self.camera_mode() == "face"
        }
    }

    // Reads the sensor into the presence state on the sensor clock. When the sensor moves the camera
    // mode, the camera restarts: its old samples are tagged with a generation that no longer counts.
    fn sync_sensor_presence(&mut self) {
        let binding = presence::Binding::of(&self.settings.sensors);
        let reading = match (
            &binding,
            self.settings.sensors.presence_sensor_id.as_deref(),
        ) {
            (Some(_), Some(id)) => self.sensors.presence_reading(id),
            _ => None,
        };
        let wait_ms = u64::from(self.settings.sensors.absence_wait_s) * 1000;
        let mode_before = self.camera_mode();
        let now = self.sensors.clock_ms();
        self.sensor_presence
            .update(binding.as_ref(), reading, now, wait_ms);
        if binding.is_none() {
            return;
        }
        let mode_after = self.camera_mode();
        if mode_after != mode_before {
            self.bump_camera_generation();
            if mode_after == "face" {
                self.begin_camera_resume();
            }
            self.reconcile_camera();
        }
    }

    // Applies the sensor verdict to the dims, the keep-awake evidence and the lock progress, then logs
    // a change of the reported state or problem.
    fn apply_sensor_presence(&mut self, sensor_command: bool) -> Result<(), String> {
        if !self.sensor_decides() {
            // The sensor source with no sensor chosen has no verdict, so its dims and keep-awake
            // evidence go. The camera source keeps its own handling.
            if self.settings.sensors.presence_source == PresenceSource::Sensor {
                self.keep_awake_presence.invalidate();
                if self.any_presence_dimmed() {
                    self.release_presence_dims();
                    self.reconcile_all()?;
                }
            }
            return Ok(());
        }
        let verdict = presence::verdict(
            self.settings.sensors.presence_source,
            self.sensor_presence.state(),
            self.camera_part(),
        );
        let previous = self.sensor_presence.shown();
        let shown = self.sensor_presence.settle(verdict);
        let at_ms = self.sensors.clock_ms();
        match verdict {
            Verdict::Present => {
                if previous != "present" || self.any_presence_dimmed() {
                    self.clear_presence_dims_for_present();
                    self.reconcile_all()?;
                }
            }
            Verdict::Absent => self.apply_sensor_absence(at_ms, sensor_command)?,
            Verdict::Unknown => {
                if self.any_presence_dimmed() {
                    self.release_presence_dims();
                    self.reconcile_all()?;
                }
            }
            // A kept absence keeps its dims and lock progress, for example while the camera restarts.
            Verdict::Keep if shown == "absent" => {
                self.apply_sensor_absence(at_ms, sensor_command)?
            }
            Verdict::Keep | Verdict::Waiting => {}
        }
        self.sensor_keep_awake(at_ms);
        let state = self.presence_state_word();
        let problem = self.sensor_problem().unwrap_or("none");
        if self.sensor_presence.log_change(state, problem) {
            let fields = format!("state={state} problem={problem}");
            self.diagnostics.push("sensor_presence", None, &fields);
        }
        Ok(())
    }

    // Keep-awake evidence while the sensor holds presence. It is renewed when the lease has lapsed or
    // is due on the sensor clock, and dropped otherwise.
    fn sensor_keep_awake(&mut self, at_ms: u64) {
        if !self.keep_awake_held_by_sensor() {
            self.keep_awake_presence.invalidate();
            return;
        }
        let now = Instant::now();
        let lease_gone = self
            .keep_awake_presence
            .valid_for_ms(self.camera_generation, now)
            == 0;
        if lease_gone || self.sensor_presence.renewal_due(at_ms) {
            self.keep_awake_presence.observe_present(
                wall_clock_ms(),
                self.camera_generation,
                presence::KEEP_AWAKE_INTERVAL_S,
                now,
            );
            self.sensor_presence.note_renewal(at_ms);
        }
    }

    // True while keep awake is on and the sensor reports presence, or waits for an absence after one.
    fn keep_awake_held_by_sensor(&self) -> bool {
        let shown = self.sensor_presence.shown();
        self.keep_awake_monitoring_active()
            && (shown == "present" || (shown == "waiting" && self.sensor_presence.held_present()))
    }

    fn presence_off(&self) -> bool {
        !self.settings.presence_protection_enabled && !self.settings.keep_awake_with_presence
    }

    // The state the presence block reports: off when neither protection nor keep awake is on.
    fn presence_state_word(&self) -> &'static str {
        if self.presence_off() {
            return "off";
        }
        match self.settings.sensors.presence_source {
            PresenceSource::Camera => match self.camera_part() {
                CameraPart::Present => "present",
                CameraPart::Absent => "absent",
                CameraPart::Checking if self.confirming_absence() => "waiting",
                _ => "unknown",
            },
            _ => self.sensor_presence.shown(),
        }
    }

    // The problem the presence block names for a sensor source that is on.
    fn sensor_problem(&self) -> Option<&'static str> {
        if self.presence_off() || self.settings.sensors.presence_source == PresenceSource::Camera {
            return None;
        }
        let sensor_set = presence::Binding::of(&self.settings.sensors).is_some();
        let status = self
            .settings
            .sensors
            .presence_sensor_id
            .as_deref()
            .map_or("waiting", |id| self.sensors.sensor_status(id));
        presence::problem(sensor_set, self.sensors.connection(), status)
    }

    // The top-level presence block of the snapshot.
    fn presence_snapshot(&self) -> Value {
        let source = self.settings.sensors.presence_source;
        let state = self.presence_state_word();
        let by = if self.presence_off() {
            None
        } else {
            presence::by(
                source,
                state,
                self.sensor_presence.state(),
                self.camera_part(),
            )
        };
        json!({
            "source": presence::source_name(source),
            "state": state,
            "by": by,
            "problem": self.sensor_problem(),
        })
    }

    // Milliseconds until the sensor needs a tick: the absence wait, the armed lock stage, the lock arm
    // that waits for the sensor clock and the keep-awake renewal. None for the camera source.
    fn presence_tick_ms(&self) -> Option<u64> {
        if !self.sensor_decides() {
            return None;
        }
        let now = self.sensors.clock_ms();
        let wait_ms = u64::from(self.settings.sensors.absence_wait_s) * 1000;
        let wait = self.sensor_presence.wait_remaining_ms(now, wait_ms);
        let armed = matches!(self.lock.stage(), LockStage::Armed { .. }).then_some(ARMED_TICK_MS);
        let renewal = self
            .keep_awake_held_by_sensor()
            .then(|| self.sensor_presence.renewal_remaining_ms(now));
        // An absence waiting to arm the lock needs a sensor tick at once; see observe_lock_absence.
        let arm = (self.lock_arm_needs_tick && self.settings.lock_on_absence).then_some(1);
        [wait, armed, renewal, arm].into_iter().flatten().min()
    }

    // Applies the shell's report of the infrared sensor for the selected camera. It never changes
    // presence, the absence confirmation, dims, keep awake, lock, camera_status or camera_failures.
    fn infrared_status(&mut self, v: &Value) -> Result<(), String> {
        let report =
            infrared::Report::parse(string(v, "status")?).ok_or("invalid infrared status")?;
        let ts = number_u64(v, "captured_at_ms")?;
        let gen = number_u64(v, "camera_generation")?;
        let now = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map_err(|e| e.to_string())?
            .as_millis() as u64;
        // Same stale rules as presence_observation, plus ordering among infrared reports.
        if gen != self.camera_generation
            || matches!(self.camera_mode(), "disabled" | "suspended")
            || ts < self.last_infrared_ms
            || ts > now
            || now.saturating_sub(ts) > 60_000
        {
            return Ok(());
        }
        self.last_infrared_ms = self.last_infrared_ms.max(ts);
        self.last_accepted_ms = self.last_accepted_ms.max(ts);
        self.infrared.apply_report(report, ts);
        Ok(())
    }

    // Applies the shell's lock outcome. A result that matches no request is accepted and ignored.
    fn lock_result(&mut self, v: &Value) -> Result<(), String> {
        let token = v
            .get("token")
            .and_then(Value::as_u64)
            .ok_or("token must be integer")?;
        let ok = v
            .get("ok")
            .and_then(Value::as_bool)
            .ok_or("ok must be boolean")?;
        // The validated error code goes to the diagnostic as a short token without identifiers.
        let mut code = String::new();
        if let Some(error) = v.get("error") {
            let error = error.as_str().ok_or("error must be string")?;
            if error.chars().count() > 64 {
                return Err("error must be at most 64 characters".into());
            }
            code = error
                .chars()
                .filter(|c| c.is_ascii_alphanumeric() || matches!(c, '_' | '-' | '.'))
                .collect();
        }
        if self.lock.result(token, ok) {
            // The request's stored action, which a settings change does not alter.
            let action = self
                .lock
                .action(AbsenceAction::from_setting(&self.settings.absence_action));
            let fields = format!("action={}", action.as_str());
            if ok {
                self.diagnostics.push("lock_ok", None, &fields);
            } else if code.is_empty() {
                self.diagnostics.push("lock_failed", None, &fields);
            } else {
                self.diagnostics
                    .push("lock_failed", None, &format!("{fields} error={code}"));
            }
            self.reconcile_camera();
        }
        Ok(())
    }

    // Facts for the absence stage (absence action: lock or screensaver). The stage arms only while
    // the presence dim is on and the camera sees a face in an active session. Once Locked, the
    // session part is ignored until it returns.
    fn lock_facts(&self) -> LockFacts {
        LockFacts {
            enabled: self.settings.lock_on_absence,
            dimmed: self.any_presence_dimmed(),
            session_active: !self.session_inactive_reported,
            detector_ready: self.detector_ready(),
            action: AbsenceAction::from_setting(&self.settings.absence_action),
            saver_active: self.saver_state == "active",
            dim_settled: self.presence_dims_settled(),
        }
    }

    // True when no presence-dimmed display still has a brightness write queued, pending, or
    // verifying ownership (a read is queued before its dim write). A screensaver request waits
    // for this, so the dim comes first. A failed write counts as settled.
    // The built-in display applies its level synchronously, so it is always settled.
    fn presence_dims_settled(&self) -> bool {
        for m in self.monitors.values().filter(|m| m.presence_dimmed) {
            let queued = self
                .actions
                .iter()
                .any(|a| a.monitor_id == m.id && a.kind == "set_brightness");
            if queued
                || matches!(
                    m.brightness.status.as_str(),
                    "pending" | "verifying_ownership"
                )
            {
                return false;
            }
        }
        true
    }

    // Re-evaluates the absence stage (lock or screensaver) after each accepted command. When a hold
    // ends while the session is active again (the user unlocked, or the screensaver stopped), the
    // camera restarts.
    fn sync_lock(&mut self) {
        let before = self.lock.stage();
        self.lock.sync(self.lock_facts());
        if let (LockStage::Locked { action, .. }, LockStage::Idle) = (before, self.lock.stage()) {
            let fields = format!("action={}", action.as_str());
            self.diagnostics.push("lock_released", None, &fields);
        }
        if matches!(before, LockStage::Locked { .. })
            && self.lock.stage() == LockStage::Idle
            && !self.session_inactive_reported
        {
            self.bump_camera_generation();
            self.begin_camera_resume();
            self.reconcile_camera();
        }
    }

    fn reconcile_camera(&mut self) {
        let keep_awake_monitoring = self.keep_awake_monitoring_active();
        // Battery power and the camera's own state stop the camera, not a sensor's verdict.
        let decides = self.sensor_decides();
        let battery_suspends =
            self.settings.suspend_presence_on_battery && self.on_battery != Some(false);
        let brightness_suspended = !self.settings.presence_protection_enabled
            || (battery_suspends && !decides)
            || self.all_eligible_displays_asleep();
        if brightness_suspended {
            for monitor in self.monitors.values_mut() {
                monitor.presence_dimmed = false;
            }
            self.builtin.clear_presence();
        }
        let keep_awake_session_inactive =
            self.settings.keep_awake_with_presence && !self.session_active;
        // A screensaver hold keeps the presence dims while only the keep-awake session is inactive
        // (decision D3). The protection-off and battery clauses clear them in brightness_suspended
        // above, so this guard does not change them.
        let keep_dims = keep_awake_session_inactive && self.lock.screensaver_held();
        if (!self.settings.presence_protection_enabled && !self.settings.keep_awake_with_presence)
            || (!keep_awake_monitoring && battery_suspends && !decides)
            || keep_awake_session_inactive
        {
            self.camera_status = "unknown".into();
            self.last_presence = None;
            self.last_presence_sensor = None;
            self.last_face_confidence = None;
            if !keep_dims && !decides {
                for monitor in self.monitors.values_mut() {
                    monitor.presence_dimmed = false;
                }
                self.builtin.clear_presence();
            }
        } else if !keep_awake_monitoring && self.all_eligible_displays_asleep() {
            if !["unavailable", "busy", "permission", "error"]
                .contains(&self.camera_status.as_str())
            {
                self.camera_status = "unknown".into();
            }
            self.last_presence = None;
            self.last_presence_sensor = None;
            self.last_face_confidence = None;
            for monitor in self.monitors.values_mut() {
                monitor.presence_dimmed = false;
            }
            self.builtin.clear_presence();
        }
        // A busy or permission status suspends the camera without a generation change.
        if matches!(self.camera_mode(), "disabled" | "suspended") {
            self.misses_since_face = None;
            self.last_presence = None;
            self.last_presence_sensor = None;
            self.last_face_confidence = None;
        }
    }
    // Clears state that a suspended period leaves behind so the first sample after a resume
    // starts clean. Permission and error need user action and are kept.
    fn begin_camera_resume(&mut self) {
        if !self.settings.presence_protection_enabled && !self.settings.keep_awake_with_presence {
            return;
        }
        // A camera resume ends an infrared retry wait, like a settings save does.
        self.infrared.on_generation_change();
        self.camera_failures = 0;
        self.low_light = false;
        if ["busy", "unavailable"].contains(&self.camera_status.as_str()) {
            self.camera_status = "unknown".into();
            self.last_presence = None;
            self.last_presence_sensor = None;
            self.last_face_confidence = None;
        }
        self.resume_pending = true;
    }

    // Counts a busy or unavailable report and logs the wait before the next retry.
    fn note_camera_failure(&mut self) {
        self.camera_failures = self.camera_failures.saturating_add(1);
        let retry_ms = CAMERA_RETRY_MS[(self.camera_failures.max(1) as usize - 1).min(2)];
        self.diagnostics.push(
            "camera_failure",
            None,
            &format!(
                "status={} failures={} retry_in_ms={}",
                self.camera_status, self.camera_failures, retry_ms as u64
            ),
        );
    }

    fn keep_awake_monitoring_active(&self) -> bool {
        self.settings.keep_awake_with_presence && self.session_active && !self.closed
    }

    fn brightness_presence_active(&self) -> bool {
        self.settings.presence_protection_enabled
            && !(self.settings.suspend_presence_on_battery && self.on_battery != Some(false))
            && !self.all_eligible_displays_asleep()
            && self.camera_gate_active()
    }

    fn keep_awake_effective_state(&self, now: Instant) -> (bool, u64) {
        if !self.keep_awake_monitoring_active() {
            return (false, 0);
        }
        let remaining = self
            .keep_awake_presence
            .valid_for_ms(self.camera_generation, now);
        (remaining > 0, remaining)
    }

    fn camera_mode(&self) -> &'static str {
        let keep_awake_monitoring = self.keep_awake_monitoring_active();
        let suspended = (self.settings.keep_awake_with_presence && !self.session_active)
            || (self.camera_status != "unknown"
                && ["unavailable", "busy", "permission", "error"]
                    .contains(&self.camera_status.as_str()))
            || (!keep_awake_monitoring
                && ((self.settings.suspend_presence_on_battery && self.on_battery != Some(false))
                    || !self.camera_gate_active()))
            // A lock-held camera is suspended until the session is active again. A screensaver
            // hold also lasts while the screensaver runs.
            || self.lock.holds_camera(
                !self.session_inactive_reported,
                self.saver_state == "active",
            )
            // The combined source suspends the camera while the sensor says someone is here.
            || self.sensor_holds_camera();
        // The sensor source never opens the camera.
        if self.closed
            || self.settings.sensors.presence_source == PresenceSource::Sensor
            || (!self.settings.presence_protection_enabled
                && !self.settings.keep_awake_with_presence)
        {
            "disabled"
        } else if suspended {
            "suspended"
        } else if self.low_light
            && !self
                .infrared
                .use_infrared(self.settings.infrared_presence, self.last_accepted_ms)
        {
            // Darkness gates only the color sensor: infrared in use ignores the low-light flag.
            "light_only"
        } else {
            "face"
        }
    }

    // Absence from protection_disabled means protection is on for that monitor.
    fn is_protected(&self, id: &str) -> bool {
        !self.settings.protection_disabled.contains(id)
    }

    fn builtin_protected(&self) -> bool {
        self.builtin.protectable && self.is_protected(builtin::BUILTIN_ID)
    }

    fn builtin_reasons(&self) -> Vec<&'static str> {
        builtin::reasons(
            self.builtin_protected(),
            self.builtin_available,
            self.calibrating,
            self.closed,
            self.builtin.presence_dimmed,
            self.settings.screensaver_protection_enabled && self.saver_state == "active",
        )
    }

    fn builtin_target_percent(&self) -> Option<f64> {
        builtin::target_percent(
            &self.builtin_reasons(),
            self.settings.protection_percent(builtin::BUILTIN_ID),
        )
    }

    // While frozen, builtin_percent keeps the last undimmed level and follow pauses.
    fn builtin_frozen(&self) -> bool {
        self.builtin.holding || !self.builtin_reasons().is_empty()
    }

    // Level of the monitored display on the threshold's scale. A built-in screen uses its reported
    // level, which the freeze keeps at the last undimmed value while protection holds.
    fn monitored_level_percent(&self, m: &Monitored) -> Option<f64> {
        match m {
            Monitored::BuiltIn => self.builtin_percent,
            Monitored::Monitor(id) => self.monitors.get(id).and_then(Self::monitor_level_percent),
        }
    }

    // A built-in screen is awake while it is available; a monitor while it is not asleep.
    fn monitored_awake(&self, m: &Monitored) -> bool {
        match m {
            Monitored::BuiltIn => self.builtin_available,
            Monitored::Monitor(id) => self
                .monitors
                .get(id)
                .is_some_and(|monitor| monitor.display_state != "asleep"),
        }
    }

    // Only the gate display decides whether the camera is below the threshold. A dimmed gate
    // display counts as above, so its return check keeps running. Other dimmed displays keep the
    // camera running through camera_gate_active. An unknown level is not below, so protection
    // stays on.
    fn monitored_below_threshold(&self) -> bool {
        // The sensor source never runs the camera. In the combined source, an absence the sensor reports
        // or is still confirming is not stopped by the threshold, so the camera can confirm it.
        let threshold_ignored = match self.settings.sensors.presence_source {
            PresenceSource::Camera => false,
            PresenceSource::Sensor => true,
            PresenceSource::CameraAndSensor => matches!(
                self.sensor_presence.state(),
                presence::State::Absent | presence::State::Waiting { .. }
            ),
        };
        if threshold_ignored {
            return false;
        }
        let Some(gate) = self.gate_display() else {
            return false;
        };
        let dimmed = match &gate {
            Monitored::BuiltIn => self.builtin.presence_dimmed,
            Monitored::Monitor(id) => self.monitors.get(id).is_some_and(|m| m.presence_dimmed),
        };
        // The gate display's own entry applies, so a display with no entry keeps the global value.
        let threshold = self.settings.presence_threshold(Self::gate_id(&gate));
        !dimmed
            && self
                .monitored_level_percent(&gate)
                .is_some_and(|level| level <= threshold)
    }

    // The id that keys the per-display threshold: the monitor id, or the reserved built-in id.
    fn gate_id(gate: &Monitored) -> &str {
        match gate {
            Monitored::BuiltIn => builtin::BUILTIN_ID,
            Monitored::Monitor(id) => id.as_str(),
        }
    }

    // The camera runs while at least one protected camera-eligible display exists, and either the
    // gate display is awake and above the threshold or some display is presence-dimmed. A dimmed
    // display needs samples to return: only a present sample clears its dim, and samples come only
    // while the camera runs. So a dimmed display keeps the camera running even when the gate is
    // below the threshold. Nothing to protect keeps it off.
    fn camera_gate_active(&self) -> bool {
        let protected_exists = self.builtin_protected()
            || self
                .monitors
                .values()
                .any(|m| Self::monitor_is_camera_eligible(m, self.is_protected(&m.id)));
        let gate_above = self.gate_display().is_some() && !self.monitored_below_threshold();
        (gate_above || self.any_presence_dimmed()) && protected_exists
    }

    fn any_presence_dimmed(&self) -> bool {
        self.builtin.presence_dimmed || self.monitors.values().any(|m| m.presence_dimmed)
    }

    fn monitor_is_camera_eligible(m: &Monitor, protected: bool) -> bool {
        protected && m.identity == "stable" && m.brightness.supported && m.baseline.is_some()
    }

    // Brightness used for the threshold. The baseline is the user's intended level while the app
    // owns the value or has protection reasons, so its own dims do not stop the camera.
    fn monitor_level_percent(m: &Monitor) -> Option<f64> {
        let raw = if m.brightness.owned || !m.brightness.reasons.is_empty() {
            m.baseline
        } else {
            m.brightness.observed
        }?;
        Some(normalized(raw, m.brightness.min, m.brightness.max))
    }

    // No-face checks after a face are still being confirmed.
    fn confirming_absence(&self) -> bool {
        matches!(self.misses_since_face, Some(n) if n > 0)
    }

    // Runs after each accepted command. A change of the below-threshold set starts a new camera
    // generation; a still-connected monitor leaving it starts a clean camera resume.
    fn sync_brightness_gate(&mut self) {
        // The set holds only the gate display, so a change of the gate display (a display sleeping
        // or waking, or a new selection) or of its level moves the set and goes through the same
        // entered/left handling below.
        let below: BTreeSet<String> = match self.gate_display() {
            Some(monitored) if self.monitored_below_threshold() => {
                let id = match monitored {
                    Monitored::BuiltIn => builtin::BUILTIN_ID.to_owned(),
                    Monitored::Monitor(id) => id,
                };
                BTreeSet::from([id])
            }
            _ => BTreeSet::new(),
        };
        let entered: Vec<String> = below.difference(&self.below_threshold).cloned().collect();
        let left: Vec<String> = self
            .below_threshold
            .difference(&below)
            .filter(|id| {
                self.monitors.contains_key(id.as_str())
                    || (id.as_str() == builtin::BUILTIN_ID
                        && self.builtin_protected()
                        && self.builtin_available)
            })
            .cloned()
            .collect();
        self.below_threshold = below;
        if entered.is_empty() && left.is_empty() {
            return;
        }
        self.bump_camera_generation();
        if !left.is_empty() {
            self.begin_camera_resume();
        }
        self.reconcile_camera();
    }

    // Logs the built-in reasons when their set changes. Runs after each accepted command.
    fn sync_builtin_diagnostics(&mut self) {
        let reasons = self.builtin_reasons().join(",");
        if reasons == self.builtin.last_reasons {
            return;
        }
        let reasons_field = if reasons.is_empty() {
            "none"
        } else {
            reasons.as_str()
        };
        self.diagnostics.push(
            "builtin_protection",
            None,
            &format!(
                "reasons={reasons_field} target={}",
                diagnostics::number_or_none(self.builtin_target_percent())
            ),
        );
        self.builtin.last_reasons = reasons;
    }

    fn all_eligible_displays_asleep(&self) -> bool {
        let mut eligible = self
            .monitors
            .values()
            .filter(|monitor| {
                Self::monitor_is_camera_eligible(monitor, self.is_protected(&monitor.id))
            })
            .peekable();
        let monitors_exist = eligible.peek().is_some();
        let monitors_asleep = eligible.all(|monitor| monitor.display_state == "asleep");
        // A protected built-in is an eligible display that is asleep only when unavailable.
        let builtin_exists = self.builtin_protected();
        let builtin_asleep = !self.builtin_available;
        (monitors_exist || builtin_exists) && monitors_asleep && (!builtin_exists || builtin_asleep)
    }

    fn camera_display_status(&self, mode: &str) -> &'static str {
        match mode {
            "disabled" => "disabled",
            "suspended" if self.sensor_holds_camera() => "suspended_sensor_present",
            "suspended" => match self.camera_status.as_str() {
                "unavailable" => "unavailable",
                "busy" => "busy",
                "permission" => "permission",
                "error" => "error",
                _ if self.lock.holds_camera(
                    !self.session_inactive_reported,
                    self.saver_state == "active",
                ) =>
                {
                    "suspended"
                }
                _ if self.settings.keep_awake_with_presence && !self.session_active => "suspended",
                _ if self.settings.suspend_presence_on_battery && self.on_battery == Some(true) => {
                    "suspended_battery"
                }
                _ if self.settings.suspend_presence_on_battery && self.on_battery.is_none() => {
                    "suspended_power_unknown"
                }
                _ if self.all_eligible_displays_asleep() => "suspended_display_sleep",
                _ if self.builtin_protected()
                    || self
                        .monitors
                        .values()
                        .any(|m| Self::monitor_is_camera_eligible(m, self.is_protected(&m.id))) =>
                {
                    "suspended_low_brightness"
                }
                _ => "suspended_no_monitor",
            },
            "light_only" => "insufficient_light",
            "face" if self.camera_status == "unknown" => "checking",
            "face" => "ready",
            _ => "unknown",
        }
    }

    fn reconcile_all(&mut self) -> Result<(), String> {
        let saver_active =
            self.settings.screensaver_protection_enabled && self.saver_state == "active";
        let protection_disabled = &self.settings.protection_disabled;
        let action_generation = self.revision.saturating_add(1);
        for m in self.monitors.values_mut() {
            if m.identity != "stable" || !m.brightness.supported {
                continue;
            }
            // Unprotected monitors get no reasons, so the no-reason branch below restores them.
            let protected = !protection_disabled.contains(&m.id);
            let presence_dimmed = m.presence_dimmed && protected;
            m.saver_dimmed = saver_active && protected;
            let mut reasons = Vec::new();
            if presence_dimmed {
                reasons.push("presence".to_owned());
            }
            if m.saver_dimmed {
                reasons.push("screensaver".to_owned());
            }
            m.brightness.reasons = reasons;
            if m.display_state == "asleep" {
                continue;
            }
            if presence_dimmed && m.baseline.is_none() {
                m.brightness.status = "read_required".into();
                continue;
            }
            if m.brightness.reasons.is_empty() {
                m.manual_override = false;
            }
            if m.manual_override {
                continue;
            }
            // Follow applies only when no protection reason holds. A full queue defers it to the
            // next reconcile instead of failing the command.
            let following = m.follow_raw.filter(|_| m.brightness.reasons.is_empty());
            if following.is_some() && self.actions.len() >= MAX_ACTIONS {
                continue;
            }
            let target = if !m.brightness.reasons.is_empty() {
                let base = m.baseline.unwrap_or(m.brightness.observed.unwrap_or(0.0));
                let mut desired = base;
                // Presence and the screensaver share one level, so the strongest reason is the
                // level itself. Rounded to a whole raw unit so the readback can match it exactly.
                let level = map_normalized(
                    self.settings.protection_percent(&m.id),
                    m.brightness.min,
                    m.brightness.max,
                )
                .round()
                .clamp(m.brightness.min, m.brightness.max);
                if m.presence_dimmed || m.saver_dimmed {
                    desired = desired.min(level);
                }
                Some(desired)
            } else if following.is_some() {
                following
            } else if m.brightness.owned {
                m.baseline
            } else {
                None
            };
            if let Some(target) = target {
                if m.wake_ownership_check
                    && m.brightness
                        .observed
                        .map(|observed| (observed - target).abs() > 0.0001)
                        .unwrap_or(true)
                {
                    enqueue_brightness_read(
                        &mut self.actions,
                        &mut self.next_id,
                        &m.id,
                        action_generation,
                        target,
                        &mut m.brightness.status,
                    )?;
                    continue;
                }
                // Follow stops once the last desired value matches, so a monitor that reports a
                // slightly different level is not rewritten in a loop.
                if following.is_some()
                    && m.brightness
                        .desired
                        .is_some_and(|desired| (desired - target).abs() < 0.0001)
                {
                    continue;
                }
                if m.brightness.owned
                    && m.brightness
                        .raw
                        .map(|raw| (raw - target).abs() > 0.0001)
                        .unwrap_or(true)
                {
                    if m.brightness.ownership_checked_target == Some(target) {
                        m.brightness.ownership_checked_target = None;
                        m.brightness.desired = Some(target);
                        m.brightness.status = "pending".into();
                        enqueue(
                            &mut self.actions,
                            &mut self.next_id,
                            &m.id,
                            action_generation,
                            "set_brightness",
                            Some(target),
                            None,
                        )?;
                        record_brightness_write(&mut self.diagnostics, m, target, following);
                    } else {
                        enqueue_brightness_read(
                            &mut self.actions,
                            &mut self.next_id,
                            &m.id,
                            action_generation,
                            target,
                            &mut m.brightness.status,
                        )?;
                    }
                    continue;
                }
                let target_queued = self.actions.iter().any(|a| {
                    a.monitor_id == m.id
                        && a.kind == "set_brightness"
                        && a.value
                            .map(|v| (v - target).abs() < 0.0001)
                            .unwrap_or(false)
                });
                if m.brightness
                    .observed
                    .map(|o| (o - target).abs() > 0.0001)
                    .unwrap_or(true)
                    && m.identity == "stable"
                    && !target_queued
                {
                    m.brightness.desired = Some(target);
                    m.brightness.status = "pending".into();
                    enqueue(
                        &mut self.actions,
                        &mut self.next_id,
                        &m.id,
                        action_generation,
                        "set_brightness",
                        Some(target),
                        None,
                    )?;
                    record_brightness_write(&mut self.diagnostics, m, target, following);
                }
            }
        }
        Ok(())
    }

    fn hardware_result(&mut self, v: &Value) -> Result<(), String> {
        let id = number_u64(v, "action_id")?;
        let generation = number_u64(v, "generation")?;
        let ok = v
            .get("ok")
            .and_then(Value::as_bool)
            .ok_or("ok must be a boolean")?;
        let pos = self
            .actions
            .iter()
            .position(|a| a.id == id && a.generation == generation);
        let Some(pos) = pos else { return Ok(()) };
        let action = self
            .actions
            .get(pos)
            .cloned()
            .ok_or("hardware action disappeared")?;
        if action.kind == "read_brightness" && ok && !v.get("value").is_some_and(Value::is_number) {
            return Err("successful brightness readback requires value".into());
        }
        if let Some(raw) = v.get("value") {
            let raw = raw
                .as_f64()
                .filter(|n| n.is_finite())
                .ok_or("hardware result value must be finite")?;
            if let Some(m) = self.monitors.get(&action.monitor_id) {
                let f = if action.kind == "set_volume" {
                    &m.volume
                } else {
                    &m.brightness
                };
                if raw < f.min || raw > f.max {
                    return Err("hardware result is outside feature range".into());
                }
            }
        }
        let action = self.actions.remove(pos).unwrap();
        let closed = self.closed;
        let Some(m) = self.monitors.get_mut(&action.monitor_id) else {
            return Ok(());
        };
        if action.kind == "read_brightness" {
            let reported = v.get("value").and_then(Value::as_f64);
            self.diagnostics.push(
                "read_result",
                Some(m.id.as_str()),
                &format!("ok={ok} value={}", diagnostics::number_or_none(reported)),
            );
            let feature = &mut m.brightness;
            m.wake_ownership_check = false;
            if ok {
                let value = v
                    .get("value")
                    .and_then(Value::as_f64)
                    .ok_or("brightness readback requires a raw value")?;
                feature.observed = Some(value);
                feature.status = "ready".into();
                if feature
                    .raw
                    .map(|last| (last - value).abs() <= 0.0001)
                    .unwrap_or(false)
                {
                    feature.ownership_checked_target = action.target;
                    self.diagnostics.push(
                        "ownership_verified",
                        Some(m.id.as_str()),
                        &format!("raw={value}"),
                    );
                } else {
                    if feature.owned {
                        self.diagnostics.push(
                            "ownership_dropped",
                            Some(m.id.as_str()),
                            "reason=read_mismatch",
                        );
                    }
                    feature.raw = Some(value);
                    feature.owned = false;
                    feature.ownership_checked_target = None;
                    // Follow is authoritative: a differing readback is overwritten, not adopted.
                    if m.follow_raw.is_some() {
                        feature.desired = None;
                    } else {
                        m.baseline = Some(value);
                        self.diagnostics.push(
                            "baseline_adopted",
                            Some(m.id.as_str()),
                            &format!("baseline={value}"),
                        );
                        m.manual_override = !feature.reasons.is_empty();
                    }
                }
            } else {
                feature.status = v
                    .get("error")
                    .and_then(Value::as_str)
                    .unwrap_or("read_error")
                    .into();
                // No retries once shutdown has started; quitting must not wait on them.
                if feature.owned
                    && feature.reasons.is_empty()
                    && !closed
                    && m.restore_failures < MAX_RESTORE_FAILURES
                {
                    // Keep ownership: reconcile_all re-reads and the baseline stays reachable.
                    m.restore_failures += 1;
                    self.diagnostics.push(
                        "restore_failure",
                        Some(m.id.as_str()),
                        &format!("failures={}/{}", m.restore_failures, MAX_RESTORE_FAILURES),
                    );
                    feature.ownership_checked_target = None;
                } else {
                    if feature.owned {
                        let reason = if feature.reasons.is_empty()
                            && m.restore_failures >= MAX_RESTORE_FAILURES
                        {
                            "restore_failed"
                        } else {
                            "read_failed"
                        };
                        self.diagnostics.push(
                            "ownership_dropped",
                            Some(m.id.as_str()),
                            &format!("reason={reason}"),
                        );
                    }
                    feature.owned = false;
                    feature.ownership_checked_target = None;
                    m.manual_override = !feature.reasons.is_empty();
                }
            }
            self.reconcile_all()?;
            return Ok(());
        }
        let feature = if action.kind == "set_volume" {
            &mut m.volume
        } else {
            &mut m.brightness
        };
        if ok {
            if action.kind == "set_brightness" {
                m.restore_failures = 0;
            }
            let value = v.get("value").and_then(Value::as_f64).or(action.value);
            feature.observed = value;
            feature.raw = value;
            feature.status = "ready".into();
            feature.owned = action.kind == "set_brightness";
            if feature.owned
                && m.manual_override
                && feature
                    .desired
                    .zip(value)
                    .map(|(wanted, actual)| (wanted - actual).abs() < 0.0001)
                    .unwrap_or(false)
            {
                if let Some(value) = value {
                    m.baseline = Some(value);
                    self.diagnostics.push(
                        "baseline_adopted",
                        Some(m.id.as_str()),
                        &format!("baseline={value}"),
                    );
                }
            }
        } else {
            feature.status = v
                .get("error")
                .and_then(Value::as_str)
                .unwrap_or("error")
                .into();
            // Only a failed restore write keeps ownership; reconcile_all re-reads first.
            let restore_write = action.kind == "set_brightness"
                && feature.owned
                && feature.reasons.is_empty()
                && !m.manual_override
                && action
                    .value
                    .zip(m.baseline)
                    .is_some_and(|(wanted, base)| (wanted - base).abs() < 0.0001);
            if restore_write && !closed && m.restore_failures < MAX_RESTORE_FAILURES {
                m.restore_failures += 1;
                self.diagnostics.push(
                    "restore_failure",
                    Some(m.id.as_str()),
                    &format!("failures={}/{}", m.restore_failures, MAX_RESTORE_FAILURES),
                );
            } else {
                if feature.owned {
                    let reason = if restore_write {
                        "restore_failed"
                    } else {
                        "write_failed"
                    };
                    self.diagnostics.push(
                        "ownership_dropped",
                        Some(m.id.as_str()),
                        &format!("reason={reason}"),
                    );
                }
                feature.owned = false;
            }
        }
        self.reconcile_all()?;
        Ok(())
    }

    fn shutdown_policy(&mut self) -> Result<(), String> {
        let action_generation = self.revision.saturating_add(1);
        self.builtin.clear_presence();
        // Nothing can resume a parked dim once the core is closed.
        self.parked_dims.clear();
        for m in self.monitors.values_mut() {
            m.presence_dimmed = false;
            m.saver_dimmed = false;
            if m.brightness.owned && m.display_state != "asleep" {
                if let Some(v) = m.baseline {
                    enqueue(
                        &mut self.actions,
                        &mut self.next_id,
                        &m.id,
                        action_generation,
                        "read_brightness",
                        None,
                        Some(v),
                    )?;
                }
            }
        }
        self.closed = true;
        Ok(())
    }

    // Shell report of the built-in display. Every field is validated before any state changes.
    fn builtin_display(&mut self, v: &Value) -> Result<(), String> {
        let available = v
            .get("available")
            .and_then(Value::as_bool)
            .ok_or("available must be boolean")?;
        let calibrating = v
            .get("calibrating")
            .and_then(Value::as_bool)
            .ok_or("calibrating must be boolean")?;
        let percent = match v.get("brightness") {
            None => return Err("brightness is required".into()),
            Some(Value::Null) => None,
            Some(level) => match level.as_f64() {
                Some(n) if n.is_finite() && (0.0..=100.0).contains(&n) => Some(n),
                _ => return Err("brightness must be a number in 0..=100 or null".into()),
            },
        };
        let protectable = match v.get("protectable") {
            None => false,
            Some(flag) => flag.as_bool().ok_or("protectable must be boolean")?,
        };
        let holding = match v.get("holding") {
            None => false,
            Some(flag) => flag.as_bool().ok_or("holding must be boolean")?,
        };
        let availability_changed = self.builtin_available != available;
        self.builtin_available = available;
        self.calibrating = calibrating;
        self.builtin.protectable = protectable;
        // A shell that did not opt in cannot hold the screen, so a stray flag never freezes follow.
        self.builtin.holding = protectable && holding;
        if !available {
            self.builtin.clear_presence();
        }
        // A dimmed or restoring screen reports the dimmed level; keep the last undimmed one.
        if !self.builtin_frozen() {
            self.builtin_percent = percent;
        }
        // A screen that goes away may suspend the camera, which forgets the earlier face.
        if availability_changed {
            self.reconcile_camera();
        }
        self.recompute_follow(None);
        self.reconcile_all()
    }

    // Recomputes follow targets for one monitor or all of them. A target also becomes the
    // baseline so protection restores the mapped value. manual_override and restore_failures
    // stay untouched because follow is not a manual change.
    fn recompute_follow(&mut self, monitor_id: Option<&str>) {
        let targets: Vec<(String, Option<f64>)> = self
            .monitors
            .values()
            .filter(|m| monitor_id.is_none() || monitor_id == Some(m.id.as_str()))
            .map(|m| (m.id.clone(), self.follow_target(m)))
            .collect();
        for (id, raw) in targets {
            if let Some(m) = self.monitors.get_mut(&id) {
                if m.follow_raw != raw {
                    self.diagnostics.push(
                        "follow_target",
                        Some(id.as_str()),
                        &format!("raw={}", diagnostics::number_or_none(raw)),
                    );
                }
                m.follow_raw = raw;
                if let Some(raw) = raw {
                    m.baseline = Some(raw);
                }
            }
        }
    }

    // Raw target for one monitor, or None while follow is not applying to it. The source table of
    // architecture Decision 4: the sensor source gives its own target, and the laptop screen gives
    // it when the sensor source is off, when the monitor is in fallback, or when it has no sensor
    // (removed, or never configured) while the sensor source is on. A calibrating monitor gets no
    // target from either source.
    fn follow_target(&self, m: &Monitor) -> Option<f64> {
        if self.sensors.is_calibrating(&m.id) {
            return None;
        }
        match self.sensor_source(m) {
            (FollowState::Off | FollowState::NotConfigured | FollowState::Fallback, _) => {
                self.laptop_follow_target(m)
            }
            (_, percent) => percent.map(|percent| percent_raw(m, percent)),
        }
    }

    // The sensor source of one monitor: its state, and the brightness percent it gives now.
    fn sensor_source(&self, m: &Monitor) -> (FollowState, Option<f64>) {
        self.sensors
            .source(&self.settings.sensors, &m.id, sensor_eligible(m))
    }

    // What sets the monitor's brightness now, for the snapshot.
    fn follow_active(&self, m: &Monitor) -> &'static str {
        if self.sensors.is_calibrating(&m.id) {
            return "none";
        }
        match self.sensor_source(m) {
            (FollowState::Off | FollowState::NotConfigured | FollowState::Fallback, _)
                if self.laptop_follow_target(m).is_some() =>
            {
                "laptop"
            }
            (FollowState::Following | FollowState::Waiting, Some(_)) => "sensor",
            _ => "none",
        }
    }

    // Advances the sensor followers to the sensor clock, then recomputes the follow targets and
    // reconciles every monitor. The sensor commands call it only while the sensor source is on.
    fn refresh_follow(&mut self) -> Result<(), String> {
        let subjects = self.follow_subjects();
        self.sensors
            .advance_followers(&self.settings.sensors, &subjects);
        self.recompute_follow(None);
        self.log_sensor_follow();
        self.reconcile_all()
    }

    // The sensor commands change nothing while the sensor source is off.
    fn sensor_follow_refresh(&mut self) -> Result<(), String> {
        if !self.settings.sensors.brightness_enabled {
            return Ok(());
        }
        self.refresh_follow()
    }

    fn follow_subjects(&self) -> Vec<FollowSubject> {
        self.monitors
            .values()
            .map(|m| FollowSubject {
                id: m.id.clone(),
                eligible: sensor_eligible(m),
                protected: self.protection_holds(m),
            })
            .collect()
    }

    // Protection holds a monitor when a dim reason applies to it, as reconcile_all decides it.
    fn protection_holds(&self, m: &Monitor) -> bool {
        let protected = !self.settings.protection_disabled.contains(&m.id);
        let saver = self.settings.screensaver_protection_enabled && self.saver_state == "active";
        protected && (m.presence_dimmed || saver)
    }

    // One diagnostic line for each monitor whose sensor_follow state changed.
    fn log_sensor_follow(&mut self) {
        if !self.settings.sensors.brightness_enabled {
            return;
        }
        let states: Vec<(String, FollowState)> = self
            .monitors
            .values()
            .map(|m| (m.id.clone(), self.sensor_source(m).0))
            .collect();
        for (id, state) in states {
            if self.sensors.note_state(&id, state.name()) {
                self.diagnostics.push(
                    "sensor_follow",
                    Some(id.as_str()),
                    &format!("state={}", state.name()),
                );
            }
        }
    }

    // The laptop screen's target for one monitor, as before the sensor source existed.
    fn laptop_follow_target(&self, m: &Monitor) -> Option<f64> {
        if !self.settings.ambient_follow_enabled
            || !self.builtin_available
            || self.calibrating
            || self.builtin_frozen()
            || self.follow_eligibility(m) != "eligible"
        {
            return None;
        }
        let curve = self.settings.ambient_curves.get(&m.id)?;
        let percent = curve_percent(curve, self.builtin_percent?)?;
        let raw = map_normalized(percent, m.brightness.min, m.brightness.max).round();
        Some(raw.clamp(m.brightness.min, m.brightness.max))
    }

    // Ambient follow eligibility, regardless of whether follow is switched on. Later follow
    // targets match on "eligible".
    fn follow_eligibility(&self, m: &Monitor) -> &'static str {
        if m.identity != "stable" {
            "unstable"
        } else if !m.brightness.supported {
            "unsupported"
        } else if self
            .settings
            .ambient_curves
            .get(&m.id)
            .is_some_and(AmbientCurve::is_complete)
        {
            "eligible"
        } else {
            "uncalibrated"
        }
    }

    // The monitored display is the first entry of monitored_candidates: the first connected entry
    // of the selection history, otherwise Automatic. A closed lid falls through to the next choice.
    fn resolve_monitored(&self) -> Option<Monitored> {
        self.monitored_candidates().into_iter().next()
    }

    // Every display the camera may follow, in the order the selection tries them: connected
    // history entries first, then Automatic (the flagged main external, the other usable externals
    // by id, the built-in screen). A screen counts only when the core can read and dim it: stable
    // identity and supported brightness. The built-in screen counts only when protectable and
    // available, so a closed lid falls through to the next choice. The reported main flag is a
    // hint, not a requirement. The first entry is the one the snapshot shows as monitored. A
    // duplicate keeps its first position.
    fn monitored_candidates(&self) -> Vec<Monitored> {
        fn usable(m: &Monitor) -> bool {
            m.identity == "stable" && m.brightness.supported
        }
        let builtin_usable = self.builtin.protectable && self.builtin_available;
        let mut ordered: Vec<Monitored> = Vec::new();
        for id in &self.settings.monitored_display_history {
            if id.as_str() == builtin::BUILTIN_ID {
                if builtin_usable {
                    ordered.push(Monitored::BuiltIn);
                }
            } else if self.monitors.get(id).is_some_and(usable) {
                ordered.push(Monitored::Monitor(id.clone()));
            }
        }
        ordered.extend(
            self.monitors
                .values()
                .filter(|&m| m.primary && usable(m))
                .map(|m| Monitored::Monitor(m.id.clone())),
        );
        ordered.extend(
            self.monitors
                .values()
                .filter(|&m| usable(m))
                .map(|m| Monitored::Monitor(m.id.clone())),
        );
        if builtin_usable {
            ordered.push(Monitored::BuiltIn);
        }
        let mut candidates: Vec<Monitored> = Vec::with_capacity(ordered.len());
        for candidate in ordered {
            if !candidates.contains(&candidate) {
                candidates.push(candidate);
            }
        }
        candidates
    }

    // The display that drives the camera: the first candidate that is awake. A sleeping display
    // falls through to the next candidate, so the camera keeps running on a screen that is on.
    // None means every candidate sleeps, or none exists, and the camera gate is inactive.
    fn gate_display(&self) -> Option<Monitored> {
        self.monitored_candidates()
            .into_iter()
            .find(|candidate| self.monitored_awake(candidate))
    }

    /// Revision of the next snapshot; one increment per accepted command.
    pub fn revision(&self) -> u64 {
        self.revision
    }

    /// Returns and clears the pending diagnostic lines, oldest first.
    pub fn drain_diagnostics(&mut self) -> Vec<String> {
        self.diagnostics.drain()
    }

    pub fn snapshot_value(&self) -> Result<Value, String> {
        let monitors:Vec<Value>=self.monitors.values().map(|m|json!({"id":m.id,"name":m.name,"identity_status":m.identity,"connection_path":m.path,"generation":m.generation,"display_state":m.display_state,
            "presence_dimmed":m.presence_dimmed,"brightness":feature_json(&m.brightness),"volume":feature_json(&m.volume),
            "follow":self.follow_eligibility(m),"protected":!self.settings.protection_disabled.contains(&m.id),"primary":m.primary,
            "follow_active":self.follow_active(m),"sensor_follow":self.sensor_source(m).0.name()})).collect();
        let mut scheduled_monitors = BTreeSet::new();
        let actions: Vec<Value> = self.actions.iter()
            .filter(|a| scheduled_monitors.insert(a.monitor_id.as_str()))
            .take(8)
            .map(|a| json!({"id":a.id,"monitor_id":a.monitor_id,"generation":a.generation,"kind":a.kind,"value":a.value,"target":a.target}))
            .collect();
        let camera_mode = self.camera_mode();
        let cadence =
            if camera_mode == "face" && (self.resume_pending || self.infrared.fallback_pending()) {
                RESUME_FIRST_SAMPLE_MS
            } else if camera_mode == "face" && self.confirming_absence() {
                ABSENCE_CONFIRM_INTERVAL_MS
            } else if camera_mode == "face" && self.any_presence_dimmed() {
                self.settings.return_sampling_interval_s * 1000.0
            } else if camera_mode == "face" {
                self.settings.presence_sampling_interval_s * 1000.0
            } else if camera_mode == "light_only" {
                10000.0
            } else if self.any_presence_dimmed() {
                self.settings.return_sampling_interval_s * 1000.0
            } else {
                self.settings.presence_sampling_interval_s * 1000.0
            };
        let capture_mode = if camera_mode == "disabled" || camera_mode == "suspended" {
            "stopped"
        } else if camera_mode == "face" && (self.confirming_absence() || self.any_presence_dimmed())
        {
            "continuous_return"
        } else if self.settings.always_on_camera {
            "continuous_monitoring"
        } else {
            "single_frame"
        };
        let display_status = self.camera_display_status(camera_mode);
        let presence = match camera_mode {
            "light_only" => json!("insufficient_light"),
            "face" => json!(self.last_presence),
            _ => Value::Null,
        };
        // The sensor the next sample opens, and the sensor behind the presence result.
        let sensor = if self
            .infrared
            .use_infrared(self.settings.infrared_presence, self.last_accepted_ms)
        {
            "infrared"
        } else {
            "color"
        };
        let presence_sensor = match (presence.as_str(), self.last_presence_sensor) {
            (Some("present" | "absent"), Some(name)) => json!(name),
            _ => Value::Null,
        };
        let face_confidence = match (presence.as_str(), self.last_face_confidence) {
            (Some("present" | "absent"), Some(confidence)) => json!(confidence),
            _ => Value::Null,
        };
        let infrared_available = self.infrared.is_available();
        let infrared_status_name = self
            .infrared
            .status(self.settings.infrared_presence, self.last_accepted_ms);
        let builtin_reasons = self.builtin_reasons();
        let monitored_id = match self.resolve_monitored() {
            Some(Monitored::BuiltIn) => json!(builtin::BUILTIN_ID),
            Some(Monitored::Monitor(id)) => json!(id),
            None => Value::Null,
        };
        let retry_in_ms = if ["busy", "unavailable"].contains(&self.camera_status.as_str())
            && (self.settings.presence_protection_enabled || self.settings.keep_awake_with_presence)
            && !self.closed
            && (!self.settings.keep_awake_with_presence || self.session_active)
        {
            json!(CAMERA_RETRY_MS[(self.camera_failures.max(1) as usize - 1).min(2)])
        } else {
            Value::Null
        };
        let (keep_awake_requested, keep_awake_valid_for_ms) =
            self.keep_awake_effective_state(Instant::now());
        let keep_awake_reason = if !self.settings.keep_awake_with_presence {
            "disabled"
        } else if !self.session_active {
            "session_inactive"
        } else if keep_awake_requested {
            "present"
        } else if self
            .keep_awake_presence
            .expired_for(self.camera_generation, Instant::now())
        {
            "evidence_expired"
        } else if self.low_light
            && !self
                .infrared
                .use_infrared(self.settings.infrared_presence, self.last_accepted_ms)
        {
            "insufficient_light"
        } else if ["permission", "unavailable", "busy", "error"]
            .contains(&self.camera_status.as_str())
        {
            self.camera_status.as_str()
        } else {
            match self.last_presence {
                Some("absent") => "absent",
                _ => "presence_unknown",
            }
        };
        let observation_id = self.keep_awake_presence.observation_id();
        // The sensors object is always in the snapshot, even when it is default and not stored.
        let mut settings_value = serde_json::to_value(&self.settings).map_err(|e| e.to_string())?;
        settings_value["sensors"] =
            serde_json::to_value(&self.settings.sensors).map_err(|e| e.to_string())?;
        let sensors = self.sensors.snapshot(
            self.settings.sensors.brightness_enabled,
            self.presence_tick_ms(),
        );
        let value = json!({"revision":self.revision,"settings":settings_value,"sensors":sensors,"presence":self.presence_snapshot(),"monitors":monitors,"pending_actions":actions,
            "ambient":{"enabled":self.settings.ambient_follow_enabled,"available":self.builtin_available,"active":self.settings.ambient_follow_enabled&&self.builtin_available,"calibrating":self.calibrating,"builtin_percent":self.builtin_percent},
            "builtin_protection":{"protectable":self.builtin.protectable,"protected":self.builtin.protectable&&!self.settings.protection_disabled.contains(builtin::BUILTIN_ID),"available":self.builtin_available,"reasons":builtin_reasons,"target_percent":self.builtin_target_percent(),"hold_auto_brightness":self.settings.builtin_auto_brightness_off_on_protection&&!builtin_reasons.is_empty(),"holding":self.builtin.holding},
            "monitored_display":{"id":monitored_id,"automatic":self.settings.monitored_display_history.is_empty()},
            "camera":{"mode":camera_mode,"capture_mode":capture_mode,"status":self.camera_status,"display_status":display_status,"next_sample_in_ms":if camera_mode=="disabled"||camera_mode=="suspended"{Value::Null}else{json!(cadence)},"generation":self.camera_generation,"presence":presence,"retry_in_ms":retry_in_ms,"sensor":sensor,"presence_sensor":presence_sensor,"face_confidence":face_confidence,"infrared_available":infrared_available,"infrared_status":infrared_status_name},
            "keep_awake":{"enabled":self.settings.keep_awake_with_presence,"requested":keep_awake_requested,"observation_id":observation_id,"generation":self.camera_generation,"valid_for_ms":keep_awake_valid_for_ms,"reason":keep_awake_reason},
            "lock":{"enabled":self.settings.lock_on_absence,"stage":self.lock.name(),"requested":self.lock.requested(),"token":self.lock.token(),"action":self.lock.action(AbsenceAction::from_setting(&self.settings.absence_action)).as_str()},
            "power":{"on_battery":self.on_battery},"screensaver":{"state":self.saver_state},"status":"ready"});
        let bytes = serde_json::to_vec(&value).map_err(|e| e.to_string())?;
        if bytes.len() > 8 * 1024 * 1024 {
            return Err("snapshot exceeds 8 MiB".into());
        }
        Ok(value)
    }
}

fn reject_unknown_fields(value: &Value, allowed: &[&str]) -> Result<(), String> {
    let object = value.as_object().ok_or("JSON envelope must be an object")?;
    if let Some(key) = object.keys().find(|key| !allowed.contains(&key.as_str())) {
        return Err(format!("unknown field: {key}"));
    }
    Ok(())
}

fn string<'a>(v: &'a Value, k: &str) -> Result<&'a str, String> {
    v.get(k)
        .and_then(Value::as_str)
        .ok_or_else(|| format!("{k} must be a string"))
}
fn number(v: &Value, k: &str) -> Result<f64, String> {
    let n = v
        .get(k)
        .and_then(Value::as_f64)
        .ok_or_else(|| format!("{k} must be a number"))?;
    if !n.is_finite() {
        return Err(format!("{k} must be finite"));
    }
    Ok(n)
}
fn number_u64(v: &Value, k: &str) -> Result<u64, String> {
    v.get(k)
        .and_then(Value::as_u64)
        .ok_or_else(|| format!("{k} must be an unsigned integer"))
}
fn feature(v: Option<&Value>, identity: &str) -> Result<Feature, String> {
    let v = v.ok_or("feature required")?;
    reject_unknown_fields(v, &["supported", "value", "raw", "min", "max"])?;
    let supported = v
        .get("supported")
        .and_then(Value::as_bool)
        .ok_or("supported must be boolean")?;
    let min = v.get("min").and_then(Value::as_f64).unwrap_or(0.0);
    let max = v.get("max").and_then(Value::as_f64).unwrap_or(100.0);
    if !min.is_finite() || !max.is_finite() || max <= min {
        return Err("invalid feature range".into());
    }
    let raw = v.get("raw").and_then(Value::as_f64);
    let value = raw.or_else(|| {
        v.get("value")
            .and_then(Value::as_f64)
            .map(|n| map_normalized(n, min, max))
    });
    if value
        .map(|n| !n.is_finite() || n < min || n > max)
        .unwrap_or(false)
    {
        return Err("feature value is outside the reported range".into());
    }
    Ok(Feature {
        supported,
        observed: value,
        raw,
        min,
        max,
        desired: None,
        status: if identity == "ambiguous" {
            "ambiguous".into()
        } else if supported {
            "ready".into()
        } else {
            "unsupported".into()
        },
        owned: false,
        ownership_checked_target: None,
        reasons: vec![],
    })
}

fn parse_json_unique(bytes: &[u8]) -> Result<Value, String> {
    struct Unique(Value);
    impl<'de> Deserialize<'de> for Unique {
        fn deserialize<D: Deserializer<'de>>(deserializer: D) -> Result<Self, D::Error> {
            struct UniqueVisitor;
            impl<'de> Visitor<'de> for UniqueVisitor {
                type Value = Unique;
                fn expecting(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
                    f.write_str("JSON without duplicate object keys")
                }
                fn visit_bool<E: serde::de::Error>(self, v: bool) -> Result<Unique, E> {
                    Ok(Unique(Value::Bool(v)))
                }
                fn visit_i64<E: serde::de::Error>(self, v: i64) -> Result<Unique, E> {
                    Ok(Unique(Value::Number(v.into())))
                }
                fn visit_u64<E: serde::de::Error>(self, v: u64) -> Result<Unique, E> {
                    Ok(Unique(Value::Number(v.into())))
                }
                fn visit_f64<E: serde::de::Error>(self, v: f64) -> Result<Unique, E> {
                    Number::from_f64(v)
                        .map(|n| Unique(Value::Number(n)))
                        .ok_or_else(|| E::custom("non-finite number"))
                }
                fn visit_str<E: serde::de::Error>(self, v: &str) -> Result<Unique, E> {
                    Ok(Unique(Value::String(v.to_owned())))
                }
                fn visit_string<E: serde::de::Error>(self, v: String) -> Result<Unique, E> {
                    Ok(Unique(Value::String(v)))
                }
                fn visit_none<E: serde::de::Error>(self) -> Result<Unique, E> {
                    Ok(Unique(Value::Null))
                }
                fn visit_unit<E: serde::de::Error>(self) -> Result<Unique, E> {
                    Ok(Unique(Value::Null))
                }
                fn visit_seq<A: SeqAccess<'de>>(self, mut seq: A) -> Result<Unique, A::Error> {
                    let mut values = Vec::new();
                    while let Some(value) = seq.next_element::<Unique>()? {
                        values.push(value.0);
                    }
                    Ok(Unique(Value::Array(values)))
                }
                fn visit_map<A: MapAccess<'de>>(self, mut map: A) -> Result<Unique, A::Error> {
                    let mut values = Map::new();
                    while let Some(key) = map.next_key::<String>()? {
                        if values.contains_key(&key) {
                            return Err(serde::de::Error::custom(format!("duplicate field {key}")));
                        }
                        let value = map.next_value::<Unique>()?;
                        values.insert(key, value.0);
                    }
                    Ok(Unique(Value::Object(values)))
                }
            }
            deserializer.deserialize_any(UniqueVisitor)
        }
    }
    serde_json::from_slice::<Unique>(bytes)
        .map(|v| v.0)
        .map_err(|e| format!("invalid JSON: {e}"))
}

fn enqueue(
    q: &mut VecDeque<Action>,
    next: &mut u64,
    monitor_id: &str,
    generation: u64,
    kind: &str,
    value: Option<f64>,
    target: Option<f64>,
) -> Result<(), String> {
    if let Some(active) = q.iter().position(|a| a.monitor_id == monitor_id) {
        if let Some(queued) = q
            .iter_mut()
            .skip(active + 1)
            .find(|a| a.monitor_id == monitor_id && a.kind == kind)
        {
            let id = *next;
            *next = next.saturating_add(1);
            queued.id = id;
            queued.generation = generation;
            queued.value = value;
            queued.target = target;
            return Ok(());
        }
    }
    if q.len() >= MAX_ACTIONS {
        return Err("hardware action queue is full".into());
    }
    let id = *next;
    *next = next.saturating_add(1);
    q.push_back(Action {
        id,
        monitor_id: monitor_id.into(),
        generation,
        kind: kind.into(),
        value,
        target,
    });
    Ok(())
}
fn enqueue_brightness_read(
    q: &mut VecDeque<Action>,
    next: &mut u64,
    monitor_id: &str,
    generation: u64,
    target: f64,
    status: &mut String,
) -> Result<(), String> {
    if q.iter()
        .any(|action| action.monitor_id == monitor_id && action.kind == "read_brightness")
    {
        return Ok(());
    }
    *status = "verifying_ownership".into();
    enqueue(
        q,
        next,
        monitor_id,
        generation,
        "read_brightness",
        None,
        Some(target),
    )
}
// Logs a brightness write that reconcile_all just queued. A write under a protection reason is a
// dim. A write with no reason and no follow target goes back to the baseline, so it is a restore.
fn record_brightness_write(
    ring: &mut Diagnostics,
    m: &Monitor,
    target: f64,
    following: Option<f64>,
) {
    let fields = format!(
        "target={target} baseline={}",
        diagnostics::number_or_none(m.baseline)
    );
    if !m.brightness.reasons.is_empty() {
        ring.push("dim_enqueued", Some(m.id.as_str()), &fields);
    } else if following.is_none() {
        ring.push("restore_enqueued", Some(m.id.as_str()), &fields);
    }
}
// The wall clock in milliseconds, which tags keep-awake evidence the way a camera sample does.
fn wall_clock_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map_or(0, |d| d.as_millis() as u64)
}

// Ends a presence dim for one monitor and logs the clear when a dim was active.
fn clear_presence_dim(ring: &mut Diagnostics, m: &mut Monitor) {
    if m.presence_dimmed {
        ring.push("presence_clear", Some(m.id.as_str()), "");
    }
    m.presence_dimmed = false;
}
// Monitor percent for a built-in level: piecewise linear through (0, 0) and each point
// (MacBook level, monitor percent) in order. Above the last point it holds that point's monitor
// percent. None while the curve has fewer than MIN_CURVE_POINTS points.
fn curve_percent(curve: &AmbientCurve, level: f64) -> Option<f64> {
    if !curve.is_complete() {
        return None;
    }
    let mut knots = vec![(0.0, 0.0)];
    knots.extend(
        curve
            .points
            .iter()
            .map(|point| (point.builtin, point.monitor)),
    );
    let x = level.clamp(0.0, 100.0);
    let Some(segment) = knots.windows(2).find(|pair| x <= pair[1].0) else {
        return knots.last().map(|knot| knot.1);
    };
    let ((x0, y0), (x1, y1)) = (segment[0], segment[1]);
    if x1 <= x0 {
        return Some(y1);
    }
    Some(y0 + (x - x0) * (y1 - y0) / (x1 - x0))
}
pub(crate) fn map_normalized(v: f64, min: f64, max: f64) -> f64 {
    min + (v / 100.0) * (max - min)
}
// The sensor source drives stable monitors whose brightness the core can write.
fn sensor_eligible(m: &Monitor) -> bool {
    m.identity == "stable" && m.brightness.supported
}
// A percent target as the raw value the monitor takes, rounded and clamped like the laptop follow.
fn percent_raw(m: &Monitor, percent: f64) -> f64 {
    map_normalized(percent, m.brightness.min, m.brightness.max)
        .round()
        .clamp(m.brightness.min, m.brightness.max)
}
// Inverse of map_normalized: a raw device value as a percentage of its range.
fn normalized(raw: f64, min: f64, max: f64) -> f64 {
    if max > min {
        (raw - min) * 100.0 / (max - min)
    } else {
        0.0
    }
}
fn feature_json(f: &Feature) -> Value {
    json!({"supported":f.supported,"normalized":f.observed.map(|v|normalized(v,f.min,f.max)),"raw":f.raw,"min":f.min,"max":f.max,"observed":f.observed,"desired":f.desired,"status":f.status,"owned":f.owned,"reasons":f.reasons})
}

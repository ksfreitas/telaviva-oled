//! Camera session timing, ported from `native/macos/TelaViva/CameraLifecycle.swift`.
//!
//! The lifecycle decides session retention, the acquisition deadline, the warm-up and settle
//! window, the dark settle of a cold camera, the stale-callback check and the assessment token.
//! It never reads a clock: every time-dependent call receives `now` in seconds from the
//! caller's monotonic clock. Whether the camera runs at all is decided by the core's mode and
//! capture mode, which the caller passes in through `reconcile`.

use crate::strict_json::parse_object;
pub use crate::strict_json::StepError;
use serde_json::{json, Value};

/// Seconds allowed for the first usable frame after acquisition starts.
const ACQUISITION_TIMEOUT: f64 = 5.0;
/// Seconds a held one-frame session waits for the next snapshot before it expires.
const HOLD_TIMEOUT: f64 = 5.0;
/// Seconds of exposure settling before a post-settle frame is accepted.
const SETTLE_DURATION: f64 = 5.0;
/// Seconds allowed for the first post-settle frame after settling ends.
const FRAME_TIMEOUT: f64 = 5.0;

/// Largest accepted JSON event, in bytes. This matches the C ABI input cap.
pub const MAX_EVENT_BYTES: usize = 64 * 1024;

/// What the shell does with one camera frame.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FrameDecision {
    /// The frame arrived while exposure was still settling; it must not be assessed.
    DiscardWarmup,
    /// Assess the frame for light only (`light_only` mode).
    AssessLight,
    /// Assess the frame for a face (`face` mode).
    AssessPresence,
    /// The post-settle deadline passed before this frame arrived.
    AssessmentExpired,
}

impl FrameDecision {
    /// Returns the snake_case name used as the `value` of a `frame` event.
    pub fn as_str(&self) -> &'static str {
        match self {
            Self::DiscardWarmup => "discard_warmup",
            Self::AssessLight => "assess_light",
            Self::AssessPresence => "assess_presence",
            Self::AssessmentExpired => "assessment_expired",
        }
    }
}

/// Camera sensor a session reads from. `Color` is the default. A change of sensor with the same
/// camera id starts a new camera session, as a change of camera id does.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Sensor {
    /// The color image of the camera.
    Color,
    /// The illuminated infrared image of the camera.
    Infrared,
}

/// Session timing for the camera. Mode and capture mode decide whether the camera runs; this
/// type only owns the timers and bookkeeping for the current session.
#[derive(Debug, Clone, PartialEq)]
pub struct CameraLifecycle {
    generation: u64,
    camera_id: Option<String>,
    sensor: Sensor,
    mode: String,
    capture_mode: String,
    always_on: bool,
    settling_until: Option<f64>,
    assessment_deadline: Option<f64>,
    acquisition_deadline: Option<f64>,
    assessment_token: u64,
    dark_settle_used: bool,
    /// A one-frame session held open while the core decides after a no-face result (ADR 0057).
    hold_deadline: Option<f64>,
    /// Frames assessed since the camera opened, not counting one whose result a dark settle
    /// replaced.
    assessed_frames: u32,
}

impl Default for CameraLifecycle {
    fn default() -> Self {
        Self::new()
    }
}

impl CameraLifecycle {
    /// Creates an inactive lifecycle: mode `disabled`, capture mode `single_frame`, no timers.
    pub fn new() -> Self {
        Self {
            generation: 0,
            camera_id: None,
            sensor: Sensor::Color,
            mode: "disabled".to_owned(),
            capture_mode: "single_frame".to_owned(),
            always_on: false,
            settling_until: None,
            assessment_deadline: None,
            acquisition_deadline: None,
            assessment_token: 0,
            dark_settle_used: false,
            hold_deadline: None,
            assessed_frames: 0,
        }
    }

    /// Generation of the last reconciled snapshot.
    pub fn generation(&self) -> u64 {
        self.generation
    }

    /// Camera identifier of the last reconciled snapshot, if any.
    pub fn camera_id(&self) -> Option<&str> {
        self.camera_id.as_deref()
    }

    /// Camera sensor of the last reconciled snapshot.
    pub fn sensor(&self) -> Sensor {
        self.sensor
    }

    /// Mode of the last reconciled snapshot.
    pub fn mode(&self) -> &str {
        &self.mode
    }

    /// Capture mode of the last reconciled snapshot.
    pub fn capture_mode(&self) -> &str {
        &self.capture_mode
    }

    /// Always-on flag of the last reconciled snapshot.
    pub fn always_on(&self) -> bool {
        self.always_on
    }

    /// End of the exposure settle window, when one is running.
    pub fn settling_until(&self) -> Option<f64> {
        self.settling_until
    }

    /// Deadline for the post-settle frame, when an assessment is pending.
    pub fn assessment_deadline(&self) -> Option<f64> {
        self.assessment_deadline
    }

    /// Deadline for the first usable frame, when acquisition is pending.
    pub fn acquisition_deadline(&self) -> Option<f64> {
        self.acquisition_deadline
    }

    /// Token of the latest assessment. A timer callback is current only if it carries this.
    pub fn assessment_token(&self) -> u64 {
        self.assessment_token
    }

    /// True once the dark settle has been spent. A new acquisition or a cancel restores it.
    pub fn dark_settle_used(&self) -> bool {
        self.dark_settle_used
    }

    /// True when the mode can produce observations (`face` or `light_only`).
    pub fn eligible(&self) -> bool {
        is_eligible_mode(&self.mode)
    }

    /// True while the first usable frame is still awaited.
    pub fn acquisition_pending(&self) -> bool {
        self.acquisition_deadline.is_some()
    }

    /// True when the session should stay open between samples.
    pub fn should_keep_session(&self) -> bool {
        self.eligible() && retains_session(&self.capture_mode, self.always_on)
    }

    /// True when a callback tagged with `generation` belongs to the current eligible session.
    pub fn accepts_callback(&self, generation: u64) -> bool {
        self.eligible() && generation == self.generation
    }

    /// Applies a new snapshot from the core. Returns true when the existing session must be
    /// stopped before the new state is used; the deadlines are then cancelled.
    pub fn reconcile(
        &mut self,
        mode: &str,
        capture_mode: &str,
        generation: u64,
        camera_id: Option<&str>,
        always_on: bool,
    ) -> bool {
        self.reconcile_with_sensor(
            mode,
            capture_mode,
            generation,
            camera_id,
            Sensor::Color,
            always_on,
        )
    }

    /// Applies a snapshot that names its sensor. A camera is the same only when both its id and
    /// its sensor match, so a sensor change stops an eligible session like a camera change does.
    fn reconcile_with_sensor(
        &mut self,
        mode: &str,
        capture_mode: &str,
        generation: u64,
        camera_id: Option<&str>,
        sensor: Sensor,
        always_on: bool,
    ) -> bool {
        // The hold ends with this reconcile. A held session counts as changed, so it stops
        // unless a retain rule applies. A continuous return is retained from any capture mode.
        let held = self.hold_deadline.take().is_some();
        let next_eligible = is_eligible_mode(mode);
        let same_camera = self.camera_id.as_deref() == camera_id && self.sensor == sensor;
        let unchanged = !held
            && self.mode == mode
            && self.capture_mode == capture_mode
            && self.generation == generation
            && same_camera
            && self.always_on == always_on;
        let retain_open = (self.always_on || self.capture_mode == "continuous_monitoring")
            && retains_session(capture_mode, always_on)
            && next_eligible
            && same_camera;
        let retain_return = capture_mode == "continuous_return" && next_eligible && same_camera;
        let must_restart = !unchanged && !retain_open && !retain_return;
        let stop = self.eligible() && (!next_eligible || !same_camera || must_restart);

        self.mode = mode.to_owned();
        self.capture_mode = capture_mode.to_owned();
        self.generation = generation;
        self.camera_id = camera_id.map(str::to_owned);
        self.sensor = sensor;
        self.always_on = always_on;
        if stop {
            self.cancel_deadlines();
        }
        stop
    }

    /// Starts the wait for the first usable frame. The camera has just opened, so it counts as
    /// cold and may use a dark settle.
    pub fn begin_acquisition(&mut self, now: f64) {
        self.dark_settle_used = false;
        self.hold_deadline = None;
        self.assessed_frames = 0;
        self.acquisition_deadline = Some(now + ACQUISITION_TIMEOUT);
    }

    /// Clears the acquisition deadline once a frame has arrived.
    pub fn acquired_frame(&mut self) {
        self.acquisition_deadline = None;
    }

    /// Starts a light assessment: five seconds of exposure settling, then a fresh five-second
    /// deadline for the post-settle frame. Each call supersedes earlier tokens.
    pub fn begin_light_assessment(&mut self, now: f64) {
        self.assessment_token = next_token(self.assessment_token);
        self.settling_until = Some(now + SETTLE_DURATION);
        self.assessment_deadline = Some(now + SETTLE_DURATION + FRAME_TIMEOUT);
    }

    /// Starts the dark settle of a camera that has just opened, in face mode only. Returns true
    /// when the settle started, so the caller keeps the session open. Returns false when the dark
    /// result is final: the settle was already spent, or a later frame of this session has been
    /// assessed, so exposure had time to adjust and the scene is dark.
    pub fn begin_dark_settle(&mut self, now: f64) -> bool {
        if self.mode != "face" || self.dark_settle_used || self.assessed_frames > 1 {
            return false;
        }
        self.dark_settle_used = true;
        // The settled frame replaces this one, so a settle that is cut short can start again.
        self.assessed_frames = 0;
        self.assessment_token = next_token(self.assessment_token);
        self.settling_until = Some(now + SETTLE_DURATION);
        self.assessment_deadline = Some(now + SETTLE_DURATION + FRAME_TIMEOUT);
        true
    }

    /// Holds the session open after a no-face result. The next `reconcile` ends the hold; frames
    /// are discarded meanwhile. The hold expires after `HOLD_TIMEOUT`, when `frame` returns
    /// `assessment_expired`.
    pub fn hold_session(&mut self, now: f64) {
        if self.eligible() {
            self.hold_deadline = Some(now + HOLD_TIMEOUT);
        }
    }

    /// True when `token` is the latest assessment token and its deadline is still armed.
    pub fn is_current_assessment(&self, token: u64) -> bool {
        token == self.assessment_token && self.assessment_deadline.is_some()
    }

    /// Classifies a frame that arrived at `at`. An expired post-settle deadline cancels all
    /// deadlines; a frame inside the settle window is discarded; any other frame clears the
    /// deadlines and is assessed for light or for a face, depending on the mode.
    /// While a hold is active, frames are discarded, and the assessment expires at its deadline.
    pub fn frame(&mut self, at: f64) -> FrameDecision {
        if let Some(deadline) = self.hold_deadline {
            if at >= deadline {
                self.cancel_deadlines();
                return FrameDecision::AssessmentExpired;
            }
            return FrameDecision::DiscardWarmup;
        }
        if deadline_reached(at, self.assessment_deadline) {
            self.cancel_deadlines();
            return FrameDecision::AssessmentExpired;
        }
        if still_settling(at, self.settling_until) {
            return FrameDecision::DiscardWarmup;
        }
        self.settling_until = None;
        self.assessment_deadline = None;
        self.acquisition_deadline = None;
        self.assessed_frames = self.assessed_frames.saturating_add(1);
        if self.mode == "light_only" {
            FrameDecision::AssessLight
        } else {
            FrameDecision::AssessPresence
        }
    }

    /// Reports whether a deadline has passed at `at`. A passed deadline cancels all deadlines.
    pub fn timed_out(&mut self, at: f64) -> bool {
        if deadline_reached(at, self.acquisition_deadline) {
            self.cancel_deadlines();
            return true;
        }
        if deadline_reached(at, self.assessment_deadline) {
            self.cancel_deadlines();
            return true;
        }
        false
    }

    /// Cancels every pending deadline and supersedes the current assessment token. This also
    /// restores the dark-settle allowance, which only a camera that is still cold can use.
    pub fn cancel_deadlines(&mut self) {
        self.assessment_token = next_token(self.assessment_token);
        self.settling_until = None;
        self.assessment_deadline = None;
        self.acquisition_deadline = None;
        self.hold_deadline = None;
        self.dark_settle_used = false;
    }

    /// Parses one JSON event, applies it and returns `{"value": ..., "state": {...}}`.
    ///
    /// The event is validated completely before any field changes, so a rejected event leaves
    /// the lifecycle exactly as it was.
    pub fn step(&mut self, event_json: &[u8]) -> Result<String, StepError> {
        let event = Event::parse(event_json)?;
        let value = self.apply(event);
        Ok(json!({ "value": value, "state": self.state_value() }).to_string())
    }

    /// Applies a validated event and returns its `value`.
    fn apply(&mut self, event: Event) -> Value {
        match event {
            Event::Reconcile {
                mode,
                capture_mode,
                generation,
                camera_id,
                sensor,
                always_on,
            } => {
                let stop = self.reconcile_with_sensor(
                    &mode,
                    &capture_mode,
                    generation,
                    camera_id.as_deref(),
                    sensor,
                    always_on,
                );
                Value::Bool(stop)
            }
            Event::BeginAcquisition { now } => {
                self.begin_acquisition(now);
                Value::Null
            }
            Event::AcquiredFrame => {
                self.acquired_frame();
                Value::Null
            }
            Event::BeginLightAssessment { now } => {
                self.begin_light_assessment(now);
                Value::Null
            }
            Event::BeginDarkSettle { now } => Value::Bool(self.begin_dark_settle(now)),
            Event::HoldSession { now } => {
                self.hold_session(now);
                Value::Null
            }
            Event::IsCurrentAssessment { token } => Value::Bool(self.is_current_assessment(token)),
            Event::Frame { now } => Value::from(self.frame(now).as_str()),
            Event::TimedOut { now } => Value::Bool(self.timed_out(now)),
            Event::CancelDeadlines => {
                self.cancel_deadlines();
                Value::Null
            }
            Event::AcceptsCallback { generation } => Value::Bool(self.accepts_callback(generation)),
        }
    }

    /// Builds the flat `state` object that the shells read.
    fn state_value(&self) -> Value {
        json!({
            "generation": self.generation,
            "camera_id": self.camera_id,
            "mode": self.mode,
            "capture_mode": self.capture_mode,
            "always_on": self.always_on,
            "eligible": self.eligible(),
            "acquisition_pending": self.acquisition_pending(),
            "should_keep_session": self.should_keep_session(),
            "settling_until": self.settling_until,
            "assessment_deadline": self.assessment_deadline,
            "acquisition_deadline": self.acquisition_deadline,
            "assessment_token": self.assessment_token,
        })
    }
}

/// One validated lifecycle event. Parsing finishes before the lifecycle is touched.
enum Event {
    Reconcile {
        mode: String,
        capture_mode: String,
        generation: u64,
        camera_id: Option<String>,
        sensor: Sensor,
        always_on: bool,
    },
    BeginAcquisition {
        now: f64,
    },
    AcquiredFrame,
    BeginLightAssessment {
        now: f64,
    },
    BeginDarkSettle {
        now: f64,
    },
    HoldSession {
        now: f64,
    },
    IsCurrentAssessment {
        token: u64,
    },
    Frame {
        now: f64,
    },
    TimedOut {
        now: f64,
    },
    CancelDeadlines,
    AcceptsCallback {
        generation: u64,
    },
}

impl Event {
    /// Parses and validates one event object. Unknown types and unknown fields are errors.
    fn parse(input: &[u8]) -> Result<Self, StepError> {
        let mut fields = parse_object(input, MAX_EVENT_BYTES)?;
        let kind = fields.string("type")?;
        let event = match kind.as_str() {
            "reconcile" => Self::Reconcile {
                mode: fields.string("mode")?,
                capture_mode: fields.string("capture_mode")?,
                generation: fields.unsigned("generation")?,
                camera_id: fields.optional_string("camera_id")?,
                sensor: parse_sensor(fields.optional_member_string("sensor")?)?,
                always_on: fields.boolean("always_on")?,
            },
            "begin_acquisition" => Self::BeginAcquisition {
                now: fields.seconds("now")?,
            },
            "acquired_frame" => Self::AcquiredFrame,
            "begin_light_assessment" => Self::BeginLightAssessment {
                now: fields.seconds("now")?,
            },
            "begin_dark_settle" => Self::BeginDarkSettle {
                now: fields.seconds("now")?,
            },
            "hold_session" => Self::HoldSession {
                now: fields.seconds("now")?,
            },
            "is_current_assessment" => Self::IsCurrentAssessment {
                token: fields.unsigned("token")?,
            },
            "frame" => Self::Frame {
                now: fields.seconds("now")?,
            },
            "timed_out" => Self::TimedOut {
                now: fields.seconds("now")?,
            },
            "cancel_deadlines" => Self::CancelDeadlines,
            "accepts_callback" => Self::AcceptsCallback {
                generation: fields.unsigned("generation")?,
            },
            other => return Err(StepError::UnknownEventType(other.to_owned())),
        };
        fields.finish()?;
        Ok(event)
    }
}

/// Advances the assessment token. Swift uses `&+=` here; wrapping keeps the token from
/// trapping after `u64::MAX` updates.
fn next_token(token: u64) -> u64 {
    token.wrapping_add(1)
}

/// True when the deadline is set and `now` has reached it (`now >= deadline`).
fn deadline_reached(now: f64, deadline: Option<f64>) -> bool {
    matches!(deadline, Some(deadline) if now >= deadline)
}

/// True when the settle window is set and `now` is still before its end (`now < until`).
fn still_settling(now: f64, until: Option<f64>) -> bool {
    matches!(until, Some(until) if now < until)
}

/// Reads the optional `sensor` member. Absent or null is the color sensor; `"color"` and
/// `"infrared"` are the only other accepted values, and anything else is rejected.
fn parse_sensor(value: Option<String>) -> Result<Sensor, StepError> {
    match value.as_deref() {
        None | Some("color") => Ok(Sensor::Color),
        Some("infrared") => Ok(Sensor::Infrared),
        Some(_) => Err(StepError::InvalidField {
            field: "sensor",
            expected: "color or infrared",
        }),
    }
}

fn is_eligible_mode(mode: &str) -> bool {
    mode == "face" || mode == "light_only"
}

fn is_continuous(capture_mode: &str) -> bool {
    capture_mode == "continuous_monitoring" || capture_mode == "continuous_return"
}

/// True when the policy holds the session between samples. The core reports `continuous_monitoring`
/// only when the session must stay open, for always-on, so that mode is enough.
fn retains_session(capture_mode: &str, always_on: bool) -> bool {
    capture_mode == "continuous_monitoring" || (always_on && is_continuous(capture_mode))
}

#[cfg(test)]
mod tests {
    use super::*;

    // The token field is private, so the u64::MAX wrap is checked here. Integration tests can
    // only reach the token through public calls, which never reach u64::MAX.
    #[test]
    fn assessment_token_wraps_from_u64_max_without_panicking() {
        assert_eq!(next_token(u64::MAX), 0);

        let mut lifecycle = CameraLifecycle::new();
        lifecycle.assessment_token = u64::MAX;
        lifecycle.begin_light_assessment(0.0);
        assert_eq!(lifecycle.assessment_token, 0);
        assert!(lifecycle.is_current_assessment(0));

        lifecycle.assessment_token = u64::MAX;
        lifecycle.cancel_deadlines();
        assert_eq!(lifecycle.assessment_token, 0);

        lifecycle.mode = "face".to_owned();
        lifecycle.assessment_token = u64::MAX;
        assert!(lifecycle.begin_dark_settle(0.0));
        assert_eq!(lifecycle.assessment_token, 0);
    }
}

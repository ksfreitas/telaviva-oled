//! Infrared presence sensor policy for the selected camera.
//!
//! The shell reports what the infrared sensor can do through `infrared_status`, and the outcome
//! of each infrared sample. This module decides whether the next sample uses infrared, when a
//! failed infrared sensor may be tried again, and whether a color observation is still owed.
//! It never reads a clock: every time-dependent call receives a timestamp in milliseconds taken
//! from the observation (`captured_at_ms`), so the policy is deterministic.

/// Retry delays after consecutive unusable infrared frames, in milliseconds: 60 s, 5 min, then
/// 10 min for every later failure.
pub const UNUSABLE_RETRY_MS: [u64; 3] = [60_000, 300_000, 600_000];
/// Retry delay after an infrared sensor fails to open, in milliseconds (10 min).
pub const OPEN_FAILURE_RETRY_MS: u64 = 600_000;

/// Last infrared outcome for the selected camera.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Outcome {
    /// The sensor is available and has not failed since the last reset.
    Ready,
    /// The last accepted infrared observation reported presence or absence.
    Active,
    /// The last infrared frame was not usable.
    Unusable,
    /// Access to the infrared sensor was denied.
    Permission,
    /// Another application holds the infrared sensor.
    Busy,
    /// The infrared sensor cannot be used on this device.
    Unsupported,
    /// The infrared sensor failed to open for another reason.
    Error,
}

impl Outcome {
    /// Returns the lowercase name used in the snapshot `infrared_status` field.
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Ready => "ready",
            Self::Active => "active",
            Self::Unusable => "unusable",
            Self::Permission => "permission",
            Self::Busy => "busy",
            Self::Unsupported => "unsupported",
            Self::Error => "error",
        }
    }
}

/// Infrared report sent by the shell through the `infrared_status` command.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Report {
    /// An infrared sensor is present for the selected camera.
    Available,
    /// No infrared sensor is present for the selected camera.
    None,
    /// The infrared sensor produced a frame that is too dark or otherwise unusable.
    Unusable,
    /// Access to the infrared sensor was denied.
    Permission,
    /// Another application holds the infrared sensor.
    Busy,
    /// The infrared sensor cannot be used on this device.
    Unsupported,
    /// The infrared sensor failed to open for another reason.
    Error,
}

impl Report {
    /// Parses one of the exact lowercase report names. Any other text returns `None`.
    pub fn parse(s: &str) -> Option<Report> {
        match s {
            "available" => Some(Self::Available),
            "none" => Some(Self::None),
            "unusable" => Some(Self::Unusable),
            "permission" => Some(Self::Permission),
            "busy" => Some(Self::Busy),
            "unsupported" => Some(Self::Unsupported),
            "error" => Some(Self::Error),
            _ => None,
        }
    }
}

/// Infrared state for the selected camera. Timestamps are observation times in milliseconds.
#[derive(Clone, Debug)]
pub struct InfraredState {
    available: bool,
    outcome: Outcome,
    retry_at_ms: u64,
    failures: u32,
    fallback_pending: bool,
}

impl Default for InfraredState {
    fn default() -> Self {
        Self::new()
    }
}

impl InfraredState {
    /// Creates the state for a camera whose infrared capability is not reported yet: capability
    /// `none`, outcome `ready`, no retry time, no failures and no pending fallback.
    pub fn new() -> Self {
        Self {
            available: false,
            outcome: Outcome::Ready,
            retry_at_ms: 0,
            failures: 0,
            fallback_pending: false,
        }
    }

    /// Applies a report from the shell, observed at `at_ms`.
    ///
    /// `Available` only sets the capability when it was not already available, so a pending
    /// failure and its retry time survive a repeated report. `None` resets the state. A failure
    /// report is ignored while the capability is not available (see `on_failure`).
    pub fn apply_report(&mut self, report: Report, at_ms: u64) {
        match report {
            Report::Available => {
                if !self.available {
                    self.available = true;
                    self.outcome = Outcome::Ready;
                }
            }
            Report::None => *self = Self::new(),
            Report::Unusable => self.on_failure(Outcome::Unusable, at_ms),
            Report::Permission => self.on_failure(Outcome::Permission, at_ms),
            Report::Busy => self.on_failure(Outcome::Busy, at_ms),
            Report::Unsupported => self.on_failure(Outcome::Unsupported, at_ms),
            Report::Error => self.on_failure(Outcome::Error, at_ms),
        }
    }

    /// Records an infrared failure observed at `at_ms` and schedules its retry. `Ready` and
    /// `Active` are not failures and are ignored. A failure is also ignored while the capability
    /// is not available: it can only be about an infrared sensor the shell reported, so a stale
    /// report after the partner was lost must not start a retry or a pending fallback.
    pub fn on_failure(&mut self, outcome: Outcome, at_ms: u64) {
        if !self.available {
            return;
        }
        let retry_ms = match outcome {
            Outcome::Ready | Outcome::Active => return,
            Outcome::Unusable => {
                self.failures = self.failures.saturating_add(1);
                let step = ((self.failures - 1) as usize).min(UNUSABLE_RETRY_MS.len() - 1);
                UNUSABLE_RETRY_MS[step]
            }
            Outcome::Permission | Outcome::Busy | Outcome::Unsupported | Outcome::Error => {
                OPEN_FAILURE_RETRY_MS
            }
        };
        self.retry_at_ms = at_ms.saturating_add(retry_ms);
        self.outcome = outcome;
        self.fallback_pending = true;
    }

    /// Records an accepted presence observation. `sensor_infrared` is true when the observation
    /// came from the infrared sensor. An infrared result resets the failure counter and the retry
    /// time. Any result clears the pending fallback.
    pub fn on_result(&mut self, sensor_infrared: bool) {
        if sensor_infrared {
            self.outcome = Outcome::Active;
            self.failures = 0;
            self.retry_at_ms = 0;
        }
        self.fallback_pending = false;
    }

    /// Ends a retry wait after a settings save or a camera resume. The retry time, the failure
    /// counter and the pending fallback are cleared. The capability is kept, and the outcome
    /// becomes `ready` when the sensor is available. Other camera generation bumps (power, display
    /// state, brightness gate, lock) do not call this, so they do not end a retry wait.
    pub fn on_generation_change(&mut self) {
        self.retry_at_ms = 0;
        self.failures = 0;
        self.fallback_pending = false;
        if self.available {
            self.outcome = Outcome::Ready;
        }
    }

    /// Selects a different camera: the state returns to the default of capability `none`.
    pub fn on_camera_change(&mut self) {
        *self = Self::new();
    }

    /// Returns whether the shell reported an infrared sensor for the selected camera.
    pub fn is_available(&self) -> bool {
        self.available
    }

    /// Returns whether the next color observation is owed after an infrared failure.
    pub fn fallback_pending(&self) -> bool {
        self.fallback_pending
    }

    /// Returns whether the next sample should use infrared at `now_ms`: the setting is on, the
    /// sensor is available and any retry time has been reached.
    pub fn use_infrared(&self, enabled: bool, now_ms: u64) -> bool {
        enabled && self.available && now_ms >= self.retry_at_ms
    }

    /// Returns the snapshot `infrared_status` at `now_ms`: `off` when the setting is off, `none`
    /// without a capability, `active` after an infrared result, and `ready` once a failure's retry
    /// time has been reached. Otherwise the failure name is returned.
    pub fn status(&self, enabled: bool, now_ms: u64) -> &'static str {
        if !enabled {
            return "off";
        }
        if !self.available {
            return "none";
        }
        if self.outcome == Outcome::Active {
            return "active";
        }
        if self.outcome == Outcome::Ready || self.retry_at_ms <= now_ms {
            return "ready";
        }
        self.outcome.as_str()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn available() -> InfraredState {
        let mut state = InfraredState::new();
        state.apply_report(Report::Available, 0);
        state
    }

    #[test]
    fn default_is_none_and_color() {
        for state in [InfraredState::new(), InfraredState::default()] {
            assert!(!state.is_available());
            assert!(!state.fallback_pending());
            assert_eq!(state.status(true, 0), "none");
            assert!(!state.use_infrared(true, 0));
        }
    }

    #[test]
    fn available_report_gives_ready_and_infrared() {
        let state = available();
        assert!(state.is_available());
        assert_eq!(state.status(true, 0), "ready");
        assert!(state.use_infrared(true, 0));
    }

    #[test]
    fn infrared_result_gives_active_and_resets_failures() {
        let mut state = available();
        state.on_failure(Outcome::Unusable, 0);
        state.on_failure(Outcome::Unusable, 60_000);
        state.on_result(true);
        assert_eq!(state.status(true, 0), "active");
        assert_eq!(state.status(true, u64::MAX), "active");
        assert!(state.use_infrared(true, 0));
        assert!(!state.fallback_pending());
        // The counter restarted, so the next unusable frame waits 60 s again.
        state.on_failure(Outcome::Unusable, 1_000_000);
        assert!(!state.use_infrared(true, 1_059_999));
        assert!(state.use_infrared(true, 1_060_000));
    }

    #[test]
    fn unusable_retry_escalates_and_caps_at_ten_minutes() {
        let mut state = available();
        state.on_failure(Outcome::Unusable, 0);
        assert!(!state.use_infrared(true, 59_999));
        assert!(state.use_infrared(true, 60_000));

        // Second failure: 60 s + 5 min = 360 000 ms.
        state.on_failure(Outcome::Unusable, 60_000);
        assert!(!state.use_infrared(true, 359_999));
        assert!(state.use_infrared(true, 360_000));

        // Third failure: 360 000 + 10 min = 960 000 ms.
        state.on_failure(Outcome::Unusable, 360_000);
        assert!(!state.use_infrared(true, 959_999));
        assert!(state.use_infrared(true, 960_000));

        // Fourth failure stays capped at 10 min: 960 000 + 10 min = 1 560 000 ms.
        state.on_failure(Outcome::Unusable, 960_000);
        assert!(!state.use_infrared(true, 1_559_999));
        assert!(state.use_infrared(true, 1_560_000));

        // Fifth failure: 1 560 000 + 10 min = 2 160 000 ms.
        state.on_failure(Outcome::Unusable, 1_560_000);
        assert!(!state.use_infrared(true, 2_159_999));
        assert!(state.use_infrared(true, 2_160_000));
    }

    #[test]
    fn open_failures_retry_after_ten_minutes() {
        for outcome in [
            Outcome::Permission,
            Outcome::Busy,
            Outcome::Unsupported,
            Outcome::Error,
        ] {
            let mut state = available();
            state.on_failure(outcome, 5_000);
            assert_eq!(state.status(true, 604_999), outcome.as_str());
            assert!(!state.use_infrared(true, 604_999));
            assert!(state.use_infrared(true, 605_000));
        }
    }

    #[test]
    fn open_failure_does_not_change_unusable_counter() {
        let mut state = available();
        state.on_failure(Outcome::Unusable, 0); // failures 1, retry 60 000
        state.on_failure(Outcome::Permission, 100_000); // retry 700 000, failures still 1
        state.on_failure(Outcome::Unusable, 700_000); // failures 2, retry 700 000 + 5 min
        assert!(!state.use_infrared(true, 999_999));
        assert!(state.use_infrared(true, 1_000_000));
    }

    #[test]
    fn retry_is_due_exactly_at_retry_time() {
        let mut state = available();
        state.on_failure(Outcome::Unusable, 1_000); // retry at 61 000
        assert!(!state.use_infrared(true, 60_999));
        assert_eq!(state.status(true, 60_999), "unusable");
        assert!(state.use_infrared(true, 61_000));
        assert_eq!(state.status(true, 61_000), "ready");
    }

    #[test]
    fn fallback_pending_is_set_by_failure_and_cleared_by_color_and_infrared() {
        let mut state = available();
        state.on_failure(Outcome::Unusable, 0);
        assert!(state.fallback_pending());
        state.on_result(false);
        assert!(!state.fallback_pending());
        // A color result clears the fallback but does not end the retry wait.
        assert!(!state.use_infrared(true, 0));
        assert_eq!(state.status(true, 0), "unusable");

        state.on_failure(Outcome::Busy, 0);
        assert!(state.fallback_pending());
        state.on_result(true);
        assert!(!state.fallback_pending());
        assert_eq!(state.status(true, 0), "active");
    }

    #[test]
    fn ready_and_active_passed_to_on_failure_are_ignored() {
        let mut state = available();
        state.on_failure(Outcome::Ready, 0);
        state.on_failure(Outcome::Active, 0);
        assert!(!state.fallback_pending());
        assert!(state.use_infrared(true, 0));
        assert_eq!(state.status(true, 0), "ready");
    }

    #[test]
    fn generation_change_clears_retry_and_keeps_capability() {
        let mut state = available();
        state.on_failure(Outcome::Unusable, 0);
        state.on_failure(Outcome::Unusable, 60_000); // retry 360 000
        state.on_generation_change();
        assert!(state.is_available());
        assert!(!state.fallback_pending());
        assert!(state.use_infrared(true, 0));
        assert_eq!(state.status(true, 0), "ready");
        // The counter restarted too, so the next unusable frame waits 60 s.
        state.on_failure(Outcome::Unusable, 0);
        assert!(!state.use_infrared(true, 59_999));
        assert!(state.use_infrared(true, 60_000));
    }

    #[test]
    fn generation_change_without_capability_stays_none() {
        let mut state = InfraredState::new();
        state.on_generation_change();
        assert!(!state.is_available());
        assert_eq!(state.status(true, 0), "none");
    }

    #[test]
    fn camera_change_resets_to_none() {
        let mut state = available();
        state.on_failure(Outcome::Unusable, 0);
        state.on_failure(Outcome::Unusable, 60_000);
        state.on_camera_change();
        assert!(!state.is_available());
        assert!(!state.fallback_pending());
        assert!(!state.use_infrared(true, u64::MAX));
        assert_eq!(state.status(true, 0), "none");
        // The new camera starts with a fresh failure counter.
        state.apply_report(Report::Available, 0);
        state.on_failure(Outcome::Unusable, 0);
        assert!(!state.use_infrared(true, 59_999));
        assert!(state.use_infrared(true, 60_000));
    }

    #[test]
    fn disabled_setting_reports_off_and_keeps_state() {
        assert_eq!(InfraredState::new().status(false, 0), "off");

        let mut state = available();
        state.on_failure(Outcome::Unusable, 0);
        assert_eq!(state.status(false, 0), "off");
        assert!(!state.use_infrared(false, 0));
        assert!(!state.use_infrared(false, u64::MAX));
        assert!(state.is_available());
        assert!(state.fallback_pending());
        // Turning the setting back on resumes the same retry schedule.
        assert_eq!(state.status(true, 0), "unusable");
        assert!(state.use_infrared(true, 60_000));
    }

    #[test]
    fn report_parse_accepts_exact_lowercase_names_only() {
        assert_eq!(Report::parse("available"), Some(Report::Available));
        assert_eq!(Report::parse("none"), Some(Report::None));
        assert_eq!(Report::parse("unusable"), Some(Report::Unusable));
        assert_eq!(Report::parse("permission"), Some(Report::Permission));
        assert_eq!(Report::parse("busy"), Some(Report::Busy));
        assert_eq!(Report::parse("unsupported"), Some(Report::Unsupported));
        assert_eq!(Report::parse("error"), Some(Report::Error));
        for text in [
            "",
            "Available",
            "NONE",
            "Busy",
            " error",
            "error ",
            "ready",
            "unknown",
        ] {
            assert_eq!(Report::parse(text), None, "{text:?} must be rejected");
        }
    }

    #[test]
    fn outcome_names_match_snapshot_strings() {
        assert_eq!(Outcome::Ready.as_str(), "ready");
        assert_eq!(Outcome::Active.as_str(), "active");
        assert_eq!(Outcome::Unusable.as_str(), "unusable");
        assert_eq!(Outcome::Permission.as_str(), "permission");
        assert_eq!(Outcome::Busy.as_str(), "busy");
        assert_eq!(Outcome::Unsupported.as_str(), "unsupported");
        assert_eq!(Outcome::Error.as_str(), "error");
    }

    #[test]
    fn failure_reports_apply_like_failures() {
        for (report, outcome) in [
            (Report::Unusable, Outcome::Unusable),
            (Report::Permission, Outcome::Permission),
            (Report::Busy, Outcome::Busy),
            (Report::Unsupported, Outcome::Unsupported),
            (Report::Error, Outcome::Error),
        ] {
            let mut state = available();
            state.apply_report(report, 0);
            assert!(state.fallback_pending());
            assert!(!state.use_infrared(true, 0));
            assert_eq!(state.status(true, 0), outcome.as_str());
        }
    }

    #[test]
    fn second_available_report_keeps_pending_failure() {
        let mut state = available();
        state.on_failure(Outcome::Unusable, 0);
        state.apply_report(Report::Available, 10);
        assert!(state.is_available());
        assert!(state.fallback_pending());
        assert!(!state.use_infrared(true, 0));
        assert_eq!(state.status(true, 0), "unusable");
        assert!(state.use_infrared(true, 60_000));
    }

    #[test]
    fn none_report_resets_to_none() {
        let mut state = available();
        state.on_failure(Outcome::Unusable, 0);
        state.apply_report(Report::None, 0);
        assert!(!state.is_available());
        assert!(!state.fallback_pending());
        assert_eq!(state.status(true, 0), "none");
        assert!(!state.use_infrared(true, u64::MAX));
        // A later Available starts clean: no retry is left over.
        state.apply_report(Report::Available, 0);
        assert_eq!(state.status(true, 0), "ready");
        assert!(state.use_infrared(true, 0));
    }

    #[test]
    fn failure_without_capability_is_ignored_by_apply_report() {
        for report in [
            Report::Unusable,
            Report::Permission,
            Report::Busy,
            Report::Unsupported,
            Report::Error,
        ] {
            let mut state = InfraredState::new();
            state.apply_report(report, 0);
            assert!(!state.is_available());
            assert!(!state.fallback_pending());
            assert!(!state.use_infrared(true, u64::MAX));
            assert_eq!(state.status(true, u64::MAX), "none");
            // No retry was scheduled, so the first Available starts clean.
            state.apply_report(Report::Available, 0);
            assert_eq!(state.status(true, 0), "ready");
            assert!(state.use_infrared(true, 0));
        }
    }

    #[test]
    fn on_failure_without_capability_is_ignored() {
        for outcome in [
            Outcome::Unusable,
            Outcome::Permission,
            Outcome::Busy,
            Outcome::Unsupported,
            Outcome::Error,
        ] {
            let mut state = InfraredState::new();
            state.on_failure(outcome, 0);
            assert!(!state.is_available());
            assert!(!state.fallback_pending());
            assert_eq!(state.status(true, u64::MAX), "none");
            state.apply_report(Report::Available, 0);
            assert!(state.use_infrared(true, 0));
        }
    }

    #[test]
    fn stale_failure_after_capability_is_lost_does_not_start_a_retry() {
        // The camera lost its infrared partner, then a late unsupported report arrives.
        let mut state = available();
        state.apply_report(Report::None, 0);
        state.apply_report(Report::Unsupported, 0);
        assert!(!state.is_available());
        assert!(!state.fallback_pending());
        assert_eq!(state.status(true, 0), "none");
        // The failure did not count either: the next unusable frame is the first one (60 s).
        state.apply_report(Report::Available, 0);
        state.apply_report(Report::Unusable, 0);
        assert!(!state.use_infrared(true, 59_999));
        assert!(state.use_infrared(true, 60_000));
    }
}

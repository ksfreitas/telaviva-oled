//! Presence from a boolean MQTT sensor, alone or with the camera. Pure: the clock is passed in, in
//! milliseconds of the sensor clock. The rules follow
//! specs/archived/mqtt-sensor-sources/contracts.md (State Transitions and the combined verdict
//! table) and architecture.md (Decisions 5 and 7).

use crate::sensors::settings::{PresenceSource, SensorSettings};

// Keep awake is renewed at least this often on the sensor clock while the sensor says present.
pub(crate) const KEEP_AWAKE_RENEWAL_MS: u64 = 10_000;
// The lease interval, in seconds, of the keep-awake evidence the sensor gives.
pub(crate) const KEEP_AWAKE_INTERVAL_S: f64 = 10.0;

/// The sensor and the way it is read. A change of any of it starts the presence state again.
#[derive(Clone, Debug)]
pub(crate) struct Binding {
    source: PresenceSource,
    sensor_id: String,
    topic: String,
    field: String,
    present: Option<String>,
    absent: Option<String>,
}

impl PartialEq for Binding {
    fn eq(&self, other: &Self) -> bool {
        (
            self.source,
            &self.sensor_id,
            &self.topic,
            &self.field,
            &self.present,
            &self.absent,
        ) == (
            other.source,
            &other.sensor_id,
            &other.topic,
            &other.field,
            &other.present,
            &other.absent,
        )
    }
}

impl Eq for Binding {}

impl Binding {
    /// The binding of the settings: None with the camera as the only source, and when no sensor is
    /// chosen or the chosen one is not in the list.
    pub(crate) fn of(settings: &SensorSettings) -> Option<Self> {
        if settings.presence_source == PresenceSource::Camera {
            return None;
        }
        let sensor_id = settings.presence_sensor_id.as_deref()?;
        let item = settings.items.iter().find(|item| item.id == sensor_id)?;
        Some(Self {
            source: settings.presence_source,
            sensor_id: item.id.clone(),
            topic: item.topic.clone(),
            field: item.field.clone(),
            present: item.present.clone(),
            absent: item.absent.clone(),
        })
    }
}

/// The presence state of the sensor.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum State {
    Unknown,
    Present,
    // An absence is not confirmed yet. `since` is on the sensor clock.
    Waiting { since: u64 },
    Absent,
}

/// What the camera says, for the combined verdict.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum CameraPart {
    Present,
    // An absence is being confirmed, or the camera has no result since it (re)started.
    Checking,
    Absent,
    Unknown,
}

/// The verdict of the sources. Keep and Waiting leave the effects as they are. Keep reports the
/// last confirmed state, as the combined table says. Waiting, the sensor alone during its absence
/// wait, reports waiting.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Verdict {
    Present,
    Absent,
    Unknown,
    Waiting,
    Keep,
}

/// The verdict for the sources of the settings, from the sensor's state and the camera's part.
pub(crate) fn verdict(source: PresenceSource, sensor: State, camera: CameraPart) -> Verdict {
    match source {
        // The camera source has no sensor verdict; the core never asks for one.
        PresenceSource::Camera => Verdict::Keep,
        PresenceSource::Sensor => match sensor {
            State::Present => Verdict::Present,
            State::Absent => Verdict::Absent,
            State::Unknown => Verdict::Unknown,
            State::Waiting { .. } => Verdict::Waiting,
        },
        PresenceSource::CameraAndSensor => match (sensor, camera) {
            (State::Present, _) | (_, CameraPart::Present) => Verdict::Present,
            (State::Waiting { .. }, _) => Verdict::Keep,
            (State::Absent | State::Unknown, CameraPart::Checking) => Verdict::Keep,
            (State::Absent, _) => Verdict::Absent,
            (State::Unknown, CameraPart::Absent) => Verdict::Absent,
            (State::Unknown, CameraPart::Unknown) => Verdict::Unknown,
        },
    }
}

/// The presence state of the sensor source, with its credibility and the verdict it reported.
#[derive(Debug)]
pub(crate) struct SensorPresence {
    binding: Option<Binding>,
    state: State,
    credible: bool,
    need_present: bool,
    // The last verdict that was not Keep.
    last: Option<Verdict>,
    // The state reported for the last verdict.
    shown: &'static str,
    // Sensor clock of the last keep-awake renewal.
    renewed_at: Option<u64>,
    // The state and problem last logged.
    logged: Option<(&'static str, &'static str)>,
}

impl SensorPresence {
    pub(crate) fn new() -> Self {
        Self {
            binding: None,
            state: State::Unknown,
            credible: false,
            need_present: false,
            last: None,
            shown: "unknown",
            renewed_at: None,
            logged: None,
        }
    }

    /// Brings the state up to date. `reading` is (present, live) when the sensor's value can be used,
    /// and None otherwise. A change of the binding starts again. `now` and `wait_ms` are on the sensor
    /// clock.
    pub(crate) fn update(
        &mut self,
        binding: Option<&Binding>,
        reading: Option<(bool, bool)>,
        now: u64,
        wait_ms: u64,
    ) {
        if self.binding.as_ref() != binding {
            self.reset();
            self.binding = binding.cloned();
        }
        match reading {
            None => self.state = State::Unknown,
            Some((true, _)) => {
                self.state = State::Present;
                self.credible = true;
                self.need_present = false;
            }
            Some((false, live)) => {
                if self.need_present || (!self.credible && !live) {
                    self.state = State::Unknown;
                    return;
                }
                self.credible = true;
                if !matches!(self.state, State::Waiting { .. } | State::Absent) {
                    self.state = State::Waiting { since: now };
                }
                if let State::Waiting { since } = self.state {
                    if now.saturating_sub(since) >= wait_ms {
                        self.state = State::Absent;
                    }
                }
            }
        }
    }

    // A changed sensor or source starts again: nothing is credible, nothing is confirmed.
    fn reset(&mut self) {
        self.state = State::Unknown;
        self.credible = false;
        self.need_present = false;
        self.last = None;
        self.shown = "unknown";
        self.renewed_at = None;
        self.logged = None;
    }

    /// Someone is here, so an absence counts again only after presence is reported (FR-027a): after
    /// an unlock or the end of a screensaver. The last verdict is forgotten too, so a kept absence
    /// from before the hold cannot be reported as absent again.
    pub(crate) fn note_someone_here(&mut self) {
        self.need_present = true;
        self.state = State::Unknown;
        self.last = None;
        self.shown = "unknown";
    }

    pub(crate) fn state(&self) -> State {
        self.state
    }

    /// Milliseconds left of the absence wait while the sensor is waiting.
    pub(crate) fn wait_remaining_ms(&self, now: u64, wait_ms: u64) -> Option<u64> {
        match self.state {
            State::Waiting { since } => {
                Some(since.saturating_add(wait_ms).saturating_sub(now).max(1))
            }
            _ => None,
        }
    }

    /// Records the verdict and returns the state to report. Keep reports the last confirmed state, or
    /// waiting when nothing has been confirmed since the start. Waiting reports waiting and keeps the
    /// last confirmed verdict.
    pub(crate) fn settle(&mut self, verdict: Verdict) -> &'static str {
        match verdict {
            Verdict::Present | Verdict::Absent | Verdict::Unknown => self.last = Some(verdict),
            Verdict::Waiting | Verdict::Keep => {}
        }
        self.shown = match verdict {
            Verdict::Present => "present",
            Verdict::Absent => "absent",
            Verdict::Unknown => "unknown",
            Verdict::Waiting => "waiting",
            Verdict::Keep => match self.last {
                Some(Verdict::Present) => "present",
                Some(Verdict::Absent) => "absent",
                _ => "waiting",
            },
        };
        self.shown
    }

    /// The state reported for the last verdict.
    pub(crate) fn shown(&self) -> &'static str {
        self.shown
    }

    /// True when the last verdict that was not Keep or Waiting is an absence.
    pub(crate) fn confirmed_absent(&self) -> bool {
        self.last == Some(Verdict::Absent)
    }

    /// True when the last confirmed verdict is presence, so a wait for an absence still holds it.
    pub(crate) fn held_present(&self) -> bool {
        self.last == Some(Verdict::Present)
    }

    /// True when the keep-awake evidence must be renewed at this sensor time.
    pub(crate) fn renewal_due(&self, now: u64) -> bool {
        match self.renewed_at {
            None => true,
            Some(at) => now < at || now - at >= KEEP_AWAKE_RENEWAL_MS,
        }
    }

    /// Records a keep-awake renewal at this sensor time.
    pub(crate) fn note_renewal(&mut self, now: u64) {
        self.renewed_at = Some(now);
    }

    /// Milliseconds until the next renewal is due, at least 1 and at most KEEP_AWAKE_RENEWAL_MS.
    pub(crate) fn renewal_remaining_ms(&self, now: u64) -> u64 {
        match self.renewed_at {
            None => 1,
            Some(at) => at
                .saturating_add(KEEP_AWAKE_RENEWAL_MS)
                .saturating_sub(now)
                .clamp(1, KEEP_AWAKE_RENEWAL_MS),
        }
    }

    /// True when the reported state or problem differs from the one last logged. Records it.
    pub(crate) fn log_change(&mut self, shown: &'static str, problem: &'static str) -> bool {
        if self.logged == Some((shown, problem)) {
            return false;
        }
        self.logged = Some((shown, problem));
        true
    }
}

impl Default for SensorPresence {
    fn default() -> Self {
        Self::new()
    }
}

/// The detectors that agree with the reported state: the sensor's own state and the camera's part.
/// None for an unknown state, and when neither agrees, as for a state kept from before.
pub(crate) fn by(
    source: PresenceSource,
    shown: &str,
    sensor: State,
    camera: CameraPart,
) -> Option<&'static str> {
    if shown == "unknown" {
        return None;
    }
    let sensor_agrees = source != PresenceSource::Camera && sensor_word(sensor) == shown;
    let camera_agrees = source != PresenceSource::Sensor && camera_word(camera) == shown;
    match (sensor_agrees, camera_agrees) {
        (true, true) => Some("both"),
        (true, false) => Some("sensor"),
        (false, true) => Some("camera"),
        (false, false) => None,
    }
}

fn sensor_word(sensor: State) -> &'static str {
    match sensor {
        State::Present => "present",
        State::Absent => "absent",
        State::Waiting { .. } => "waiting",
        State::Unknown => "unknown",
    }
}

fn camera_word(camera: CameraPart) -> &'static str {
    match camera {
        CameraPart::Present => "present",
        CameraPart::Absent => "absent",
        CameraPart::Checking => "waiting",
        CameraPart::Unknown => "unknown",
    }
}

/// The problem the snapshot names for the sensor source, or None when the sensor can decide.
pub(crate) fn problem(sensor_set: bool, connection: &str, status: &str) -> Option<&'static str> {
    if !sensor_set {
        return Some("no_sensor");
    }
    if connection != "connected" {
        return Some("server_disconnected");
    }
    match status {
        "offline" => Some("sensor_offline"),
        "waiting" => Some("sensor_waiting"),
        "invalid" => Some("sensor_invalid"),
        _ => None,
    }
}

/// The word of a presence source in the snapshot.
pub(crate) fn source_name(source: PresenceSource) -> &'static str {
    match source {
        PresenceSource::Camera => "camera",
        PresenceSource::Sensor => "sensor",
        PresenceSource::CameraAndSensor => "camera_and_sensor",
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const WAIT_5_S: u64 = 5_000;
    const WAIT_600_S: u64 = 600_000;

    fn binding() -> Binding {
        Binding {
            source: PresenceSource::Sensor,
            sensor_id: "desk".into(),
            topic: "zigbee/desk".into(),
            field: "/occupancy".into(),
            present: Some("true".into()),
            absent: Some("false".into()),
        }
    }

    fn other_topic() -> Binding {
        Binding {
            topic: "zigbee/other".into(),
            ..binding()
        }
    }

    // Feeds one reading at `now` through the binding that the tests use.
    fn feed(p: &mut SensorPresence, reading: Option<(bool, bool)>, now: u64, wait_ms: u64) {
        p.update(Some(&binding()), reading, now, wait_ms);
    }

    fn present(p: &mut SensorPresence, now: u64) {
        feed(p, Some((true, true)), now, WAIT_5_S);
    }

    fn absent_live(p: &mut SensorPresence, now: u64, wait_ms: u64) {
        feed(p, Some((false, true)), now, wait_ms);
    }

    fn absent_retained(p: &mut SensorPresence, now: u64, wait_ms: u64) {
        feed(p, Some((false, false)), now, wait_ms);
    }

    #[test]
    fn no_usable_reading_is_unknown_at_once() {
        let mut p = SensorPresence::new();
        present(&mut p, 0);
        p.update(Some(&binding()), None, 1, WAIT_5_S);
        assert_eq!(p.state(), State::Unknown);
    }

    #[test]
    fn presence_takes_effect_at_once_and_ends_the_wait() {
        let mut p = SensorPresence::new();
        absent_live(&mut p, 0, WAIT_5_S);
        assert_eq!(p.state(), State::Waiting { since: 0 });
        present(&mut p, 100);
        assert_eq!(p.state(), State::Present);
    }

    #[test]
    fn a_zero_wait_makes_an_absence_count_at_once() {
        let mut p = SensorPresence::new();
        absent_live(&mut p, 1000, 0);
        assert_eq!(p.state(), State::Absent);
    }

    #[test]
    fn a_five_second_wait_counts_the_absence_at_five_seconds() {
        let mut p = SensorPresence::new();
        present(&mut p, 0);
        absent_live(&mut p, 0, WAIT_5_S);
        assert_eq!(p.state(), State::Waiting { since: 0 });
        absent_live(&mut p, 4_999, WAIT_5_S);
        assert_eq!(p.state(), State::Waiting { since: 0 });
        absent_live(&mut p, 5_000, WAIT_5_S);
        assert_eq!(p.state(), State::Absent);
    }

    #[test]
    fn a_600_second_wait_counts_the_absence_at_600_seconds() {
        let mut p = SensorPresence::new();
        present(&mut p, 0);
        absent_live(&mut p, 0, WAIT_600_S);
        absent_live(&mut p, 599_999, WAIT_600_S);
        assert_eq!(p.state(), State::Waiting { since: 0 });
        absent_live(&mut p, 600_000, WAIT_600_S);
        assert_eq!(p.state(), State::Absent);
    }

    #[test]
    fn repeated_absence_keeps_the_start_of_the_wait() {
        let mut p = SensorPresence::new();
        present(&mut p, 0);
        absent_live(&mut p, 0, WAIT_5_S);
        absent_live(&mut p, 3_000, WAIT_5_S);
        assert_eq!(p.state(), State::Waiting { since: 0 });
        absent_live(&mut p, 5_000, WAIT_5_S);
        assert_eq!(p.state(), State::Absent);
    }

    #[test]
    fn a_new_absence_after_presence_starts_a_new_wait() {
        let mut p = SensorPresence::new();
        present(&mut p, 0);
        absent_live(&mut p, 1_000, WAIT_5_S);
        present(&mut p, 2_000);
        absent_live(&mut p, 3_000, WAIT_5_S);
        assert_eq!(p.state(), State::Waiting { since: 3_000 });
    }

    #[test]
    fn a_retained_absence_at_launch_is_unknown_and_a_live_one_counts() {
        let mut retained = SensorPresence::new();
        absent_retained(&mut retained, 0, 0);
        assert_eq!(retained.state(), State::Unknown);

        let mut live = SensorPresence::new();
        absent_live(&mut live, 0, WAIT_5_S);
        assert_eq!(live.state(), State::Waiting { since: 0 });
    }

    #[test]
    fn a_changed_sensor_needs_presence_or_a_live_message_again() {
        let mut p = SensorPresence::new();
        present(&mut p, 0);
        p.update(Some(&other_topic()), Some((false, false)), 1, WAIT_5_S);
        assert_eq!(p.state(), State::Unknown);
        p.update(Some(&other_topic()), Some((false, true)), 2, WAIT_5_S);
        assert_eq!(p.state(), State::Waiting { since: 2 });
    }

    #[test]
    fn a_changed_presence_source_resets_like_a_changed_sensor() {
        let mut p = SensorPresence::new();
        present(&mut p, 0);
        let both = Binding {
            source: PresenceSource::CameraAndSensor,
            ..binding()
        };
        p.update(Some(&both), Some((false, false)), 1, WAIT_5_S);
        assert_eq!(p.state(), State::Unknown);
    }

    #[test]
    fn someone_here_holds_an_absence_until_presence_is_reported() {
        let mut p = SensorPresence::new();
        present(&mut p, 0);
        p.note_someone_here();
        assert_eq!(p.state(), State::Unknown);
        absent_live(&mut p, 1_000, 0);
        assert_eq!(p.state(), State::Unknown);
        absent_live(&mut p, 60_000, 0);
        assert_eq!(p.state(), State::Unknown);
        present(&mut p, 61_000);
        absent_live(&mut p, 62_000, WAIT_5_S);
        assert_eq!(p.state(), State::Waiting { since: 62_000 });
    }

    #[test]
    fn a_lost_reading_keeps_the_credibility_it_had() {
        let mut p = SensorPresence::new();
        present(&mut p, 0);
        p.update(Some(&binding()), None, 1_000, WAIT_5_S);
        assert_eq!(p.state(), State::Unknown);
        absent_retained(&mut p, 2_000, WAIT_5_S);
        assert_eq!(p.state(), State::Waiting { since: 2_000 });
    }

    #[test]
    fn the_remaining_wait_counts_down_to_the_absence() {
        let mut p = SensorPresence::new();
        absent_live(&mut p, 1_000, WAIT_5_S);
        assert_eq!(p.wait_remaining_ms(1_000, WAIT_5_S), Some(5_000));
        assert_eq!(p.wait_remaining_ms(4_000, WAIT_5_S), Some(2_000));
        absent_live(&mut p, 6_000, WAIT_5_S);
        assert_eq!(p.state(), State::Absent);
        assert_eq!(p.wait_remaining_ms(6_000, WAIT_5_S), None);
    }

    #[test]
    fn the_sensor_alone_gives_its_state_and_waits_for_its_absence() {
        let cameras = [
            CameraPart::Present,
            CameraPart::Checking,
            CameraPart::Absent,
            CameraPart::Unknown,
        ];
        for camera in cameras {
            let sensor = PresenceSource::Sensor;
            let waiting = State::Waiting { since: 0 };
            assert_eq!(verdict(sensor, State::Present, camera), Verdict::Present);
            assert_eq!(verdict(sensor, State::Absent, camera), Verdict::Absent);
            assert_eq!(verdict(sensor, State::Unknown, camera), Verdict::Unknown);
            assert_eq!(verdict(sensor, waiting, camera), Verdict::Waiting);
        }
    }

    #[test]
    fn the_combined_verdict_follows_the_table_of_the_contracts() {
        use CameraPart::{
            Absent as CameraAbsent, Checking, Present as CameraPresent, Unknown as CameraUnknown,
        };
        // Rows: sensor present, waiting, absent, unknown. Columns: camera present, checking, absent,
        // unknown (contracts.md, Combined verdict).
        let waiting = State::Waiting { since: 0 };
        let rows = [
            (
                State::Present,
                [
                    Verdict::Present,
                    Verdict::Present,
                    Verdict::Present,
                    Verdict::Present,
                ],
            ),
            (
                waiting,
                [
                    Verdict::Present,
                    Verdict::Keep,
                    Verdict::Keep,
                    Verdict::Keep,
                ],
            ),
            (
                State::Absent,
                [
                    Verdict::Present,
                    Verdict::Keep,
                    Verdict::Absent,
                    Verdict::Absent,
                ],
            ),
            (
                State::Unknown,
                [
                    Verdict::Present,
                    Verdict::Keep,
                    Verdict::Absent,
                    Verdict::Unknown,
                ],
            ),
        ];
        let columns = [CameraPresent, Checking, CameraAbsent, CameraUnknown];
        for (sensor, expected) in rows {
            for (camera, want) in columns.into_iter().zip(expected) {
                assert_eq!(
                    verdict(PresenceSource::CameraAndSensor, sensor, camera),
                    want,
                    "sensor {sensor:?}, camera {camera:?}"
                );
            }
        }
    }

    #[test]
    fn keep_reports_the_last_confirmed_state_or_waiting() {
        let mut p = SensorPresence::new();
        assert_eq!(p.settle(Verdict::Keep), "waiting");
        assert_eq!(p.settle(Verdict::Present), "present");
        assert_eq!(p.settle(Verdict::Keep), "present");
        assert_eq!(p.settle(Verdict::Unknown), "unknown");
        assert_eq!(p.settle(Verdict::Keep), "waiting");
        assert_eq!(p.settle(Verdict::Absent), "absent");
        assert_eq!(p.settle(Verdict::Keep), "absent");
    }

    #[test]
    fn waiting_reports_waiting_and_keeps_the_confirmed_verdict() {
        let mut p = SensorPresence::new();
        p.settle(Verdict::Present);
        assert_eq!(p.settle(Verdict::Waiting), "waiting");
        assert!(p.held_present());
        assert!(!p.confirmed_absent());
        assert_eq!(p.settle(Verdict::Keep), "present");
    }

    #[test]
    fn confirmed_absent_follows_the_last_verdict_that_was_not_keep() {
        let mut p = SensorPresence::new();
        p.settle(Verdict::Present);
        assert!(!p.confirmed_absent());
        p.settle(Verdict::Absent);
        assert!(p.confirmed_absent());
        p.settle(Verdict::Keep);
        assert!(p.confirmed_absent());
        p.settle(Verdict::Waiting);
        assert!(p.confirmed_absent());
        p.settle(Verdict::Unknown);
        assert!(!p.confirmed_absent());
    }

    #[test]
    fn keep_awake_is_renewed_every_ten_seconds_of_the_sensor_clock() {
        let mut p = SensorPresence::new();
        assert!(p.renewal_due(0));
        p.note_renewal(0);
        assert!(!p.renewal_due(9_999));
        assert!(p.renewal_due(10_000));
        assert_eq!(p.renewal_remaining_ms(4_000), 6_000);
        assert_eq!(p.renewal_remaining_ms(10_000), 1);
    }

    #[test]
    fn the_binding_exists_only_for_a_chosen_sensor_with_a_source_that_uses_it() {
        use crate::sensors::settings::{SensorItem, SensorKind};
        let item = SensorItem {
            id: "desk".into(),
            name: "Desk".into(),
            kind: SensorKind::Boolean,
            topic: "zigbee/desk".into(),
            field: "/occupancy".into(),
            availability_topic: String::new(),
            present: Some("true".into()),
            absent: Some("false".into()),
        };
        let mut settings = SensorSettings {
            items: vec![item],
            presence_sensor_id: Some("desk".into()),
            ..SensorSettings::default()
        };
        assert!(Binding::of(&settings).is_none());
        settings.presence_source = PresenceSource::Sensor;
        assert!(Binding::of(&settings).is_some());
        settings.presence_sensor_id = None;
        assert!(Binding::of(&settings).is_none());
        settings.presence_sensor_id = Some("missing".into());
        assert!(Binding::of(&settings).is_none());
    }

    #[test]
    fn the_problem_names_the_first_missing_piece() {
        assert_eq!(problem(false, "connected", "ok"), Some("no_sensor"));
        assert_eq!(problem(true, "disabled", "ok"), Some("server_disconnected"));
        assert_eq!(
            problem(true, "disconnected", "ok"),
            Some("server_disconnected")
        );
        assert_eq!(
            problem(true, "connected", "offline"),
            Some("sensor_offline")
        );
        assert_eq!(
            problem(true, "connected", "waiting"),
            Some("sensor_waiting")
        );
        assert_eq!(
            problem(true, "connected", "invalid"),
            Some("sensor_invalid")
        );
        assert_eq!(problem(true, "connected", "ok"), None);
    }

    #[test]
    fn by_names_the_detectors_that_agree_with_the_state() {
        let sensor = PresenceSource::Sensor;
        let both = PresenceSource::CameraAndSensor;
        assert_eq!(
            by(sensor, "present", State::Present, CameraPart::Unknown),
            Some("sensor")
        );
        assert_eq!(
            by(
                sensor,
                "waiting",
                State::Waiting { since: 0 },
                CameraPart::Unknown
            ),
            Some("sensor")
        );
        assert_eq!(
            by(sensor, "unknown", State::Unknown, CameraPart::Unknown),
            None
        );
        assert_eq!(
            by(both, "present", State::Present, CameraPart::Present),
            Some("both")
        );
        assert_eq!(
            by(both, "absent", State::Absent, CameraPart::Absent),
            Some("both")
        );
        assert_eq!(
            by(both, "absent", State::Absent, CameraPart::Unknown),
            Some("sensor")
        );
        assert_eq!(
            by(both, "absent", State::Unknown, CameraPart::Absent),
            Some("camera")
        );
        assert_eq!(
            by(
                both,
                "present",
                State::Waiting { since: 0 },
                CameraPart::Checking
            ),
            None
        );
    }

    #[test]
    fn the_log_line_is_written_only_when_the_state_changes() {
        let mut p = SensorPresence::new();
        assert!(p.log_change("absent", "none"));
        assert!(!p.log_change("absent", "none"));
        assert!(p.log_change("absent", "sensor_offline"));
    }

    #[test]
    fn source_names_match_the_snapshot_words() {
        assert_eq!(source_name(PresenceSource::Camera), "camera");
        assert_eq!(source_name(PresenceSource::Sensor), "sensor");
        assert_eq!(
            source_name(PresenceSource::CameraAndSensor),
            "camera_and_sensor"
        );
    }
}

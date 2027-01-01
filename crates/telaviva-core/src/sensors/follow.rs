//! Follow state of one monitor under the sensor source: mapping, smoothing, hold, loss and
//! fallback. Pure: the clock is passed in, in milliseconds of the sensor clock. The rules follow
//! specs/archived/home-assistant-sensors/spec.md (FR-016 to FR-019). The follow rules are unchanged
//! from specs/archived/mqtt-sensor-sources/architecture.md (Decision 4).

use crate::sensors::settings::SensorPoint;

// Time constant of the exponential filter, in milliseconds.
const FILTER_TAU_MS: f64 = 2000.0;
// A change of the mapped value below this, from the applied one, is ignored.
const START_GAP: f64 = 4.0;
// The filter must also have moved this far from the applied value before a move starts.
const FILTER_GAP: f64 = 3.5;
// Writes to a monitor are at least this far apart.
const MOVE_INTERVAL_MS: u64 = 1000;
// A move lands exactly on the mapped value once the filter is this close to it.
const LAND_GAP: f64 = 1.0;
// A hold ends when the filtered value has moved this far from the value at the hold.
const RELEASE_GAP: f64 = 10.0;
// A gap this small, in points, is rounding. The filter snaps to its input within it, and the
// release and the tick both count a gap of RELEASE_GAP within it, so they agree at exactly 10.0.
const SETTLED_GAP: f64 = 1e-9;
// A value lost for longer than this falls back to the laptop source.
pub(crate) const LOST_LIMIT_MS: u64 = 30_000;
// Tick interval while a follower is moving or its input is far from the applied value.
pub(crate) const TICK_MS: u64 = 1000;

/// The sensor state of one monitor, as the `sensor_follow` field of the snapshot names it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum FollowState {
    Off,
    NotConfigured,
    Waiting,
    Following,
    Held,
    Calibrating,
    Fallback,
}

impl FollowState {
    pub(crate) fn name(self) -> &'static str {
        match self {
            FollowState::Off => "off",
            FollowState::NotConfigured => "not_configured",
            FollowState::Waiting => "waiting",
            FollowState::Following => "following",
            FollowState::Held => "held",
            FollowState::Calibrating => "calibrating",
            FollowState::Fallback => "fallback",
        }
    }
}

/// The brightness percent for a sensor value, by linear interpolation between the points. Points
/// are sorted by value; the first and last brightness hold outside them. None below two points.
pub(crate) fn map_value(points: &[SensorPoint], value: f64) -> Option<f64> {
    let [first, .., last] = points else {
        return None;
    };
    if value <= first.value {
        return Some(first.brightness);
    }
    if value >= last.value {
        return Some(last.brightness);
    }
    points.windows(2).find_map(|pair| match pair {
        [a, b] if value <= b.value => Some(if b.value > a.value {
            a.brightness + (value - a.value) * (b.brightness - a.brightness) / (b.value - a.value)
        } else {
            b.brightness
        }),
        _ => None,
    })
}

/// True when `value` is at least RELEASE_GAP from `held_at`. The release and the tick rule both use
/// it, so that a hold is released exactly when a tick is still needed for it.
fn released_by(held_at: f64, value: f64) -> bool {
    (value - held_at).abs() >= RELEASE_GAP - SETTLED_GAP
}

/// The follower of one monitor, built for one sensor and one curve. A change of either starts a
/// new follower.
#[derive(Clone, Debug)]
pub(crate) struct Follower {
    sensor_id: String,
    points: Vec<SensorPoint>,
    calibrating: bool,
    held: bool,
    held_at: Option<f64>,
    fallback: bool,
    lost_since: Option<u64>,
    // The next value applies directly: the first value, the first after a fallback, the first
    // after a calibration.
    fresh: bool,
    // Mapped value of the latest reading, and the clock at which the filter last advanced.
    input: Option<f64>,
    filtered: Option<f64>,
    applied: Option<f64>,
    moving: bool,
    last_move_at: u64,
    last_advance: u64,
}

impl Follower {
    pub(crate) fn new(sensor_id: &str, points: &[SensorPoint]) -> Self {
        Self {
            sensor_id: sensor_id.to_owned(),
            points: points.to_vec(),
            calibrating: false,
            held: false,
            held_at: None,
            fallback: false,
            lost_since: None,
            fresh: true,
            input: None,
            filtered: None,
            applied: None,
            moving: false,
            last_move_at: 0,
            last_advance: 0,
        }
    }

    /// True when this follower was built for this sensor and this curve.
    pub(crate) fn matches(&self, sensor_id: &str, points: &[SensorPoint]) -> bool {
        self.sensor_id == sensor_id && self.points == points
    }

    /// Advances to `now` and takes the latest reading: its mapped value, or `None` when the value
    /// is lost. `protected` is true while protection holds the monitor. `calibrating` is the
    /// current calibration flag.
    pub(crate) fn step(&mut self, now: u64, raw: Option<f64>, protected: bool, calibrating: bool) {
        if calibrating && !self.calibrating {
            // Calibration starts: nothing is held any more.
            self.calibrating = true;
            self.held = false;
            self.held_at = None;
        } else if !calibrating && self.calibrating {
            self.calibrating = false;
            self.fresh = true;
        }
        match raw.and_then(|value| map_value(&self.points, value)) {
            Some(input) => self.receive(now, input, protected),
            None => self.lose(now),
        }
    }

    /// A manual brightness change: the follower holds at its filtered value. Only from following
    /// or waiting; nothing happens while calibrating or in fallback.
    pub(crate) fn hold(&mut self, now: u64) {
        if !matches!(self.state(), FollowState::Following | FollowState::Waiting) {
            return;
        }
        // A lost value does not move the filter, so only a live value advances it to now.
        if self.lost_since.is_none() {
            self.advance(now);
        }
        self.held = true;
        self.held_at = self.filtered;
        // A hold ends any move in progress: the monitor keeps its value until a release.
        self.moving = false;
    }

    pub(crate) fn held(&self) -> bool {
        self.held
    }

    pub(crate) fn state(&self) -> FollowState {
        if self.calibrating {
            FollowState::Calibrating
        } else if self.held {
            FollowState::Held
        } else if self.fallback {
            FollowState::Fallback
        } else if self.lost_since.is_some() || self.applied.is_none() {
            FollowState::Waiting
        } else {
            FollowState::Following
        }
    }

    /// The brightness percent this follower gives now, or `None` while it gives no target.
    pub(crate) fn target(&self) -> Option<f64> {
        match self.state() {
            FollowState::Following | FollowState::Waiting => self.applied,
            _ => None,
        }
    }

    /// Milliseconds until the next tick is due, or `None` when no tick is needed. A lost value
    /// needs a tick at its fallback. A moving or far-off follower needs one a second. A held one
    /// needs it only while a release can still happen, that is while the input is at least
    /// RELEASE_GAP away from the value held at. Nothing is needed in fallback or while calibrating,
    /// where a tick would change nothing.
    pub(crate) fn next_tick_in(&self, now: u64) -> Option<u64> {
        let mut next: Option<u64> = None;
        if let (Some(since), false) = (self.lost_since, self.fallback) {
            let remaining = LOST_LIMIT_MS
                .saturating_sub(now.saturating_sub(since))
                .max(1);
            next = Some(remaining);
        }
        let needs_tick = if self.held {
            match (self.input, self.held_at) {
                (Some(input), Some(held_at)) => released_by(held_at, input),
                _ => false,
            }
        } else {
            let far = match (self.input, self.applied) {
                (Some(input), Some(applied)) => (input - applied).abs() >= START_GAP,
                _ => false,
            };
            self.moving || far
        };
        if !self.fallback && !self.calibrating && needs_tick {
            next = Some(next.map_or(TICK_MS, |n| n.min(TICK_MS)));
        }
        next
    }

    // A live value: a lost one ended, the follower advances, then applies the value by its rules.
    fn receive(&mut self, now: u64, input: f64, protected: bool) {
        self.lost_since = None;
        if self.calibrating {
            // Calibration gives no target and no filtering; the input waits for its end.
            self.input = Some(input);
            self.last_advance = now;
            return;
        }
        if self.fallback {
            self.fallback = false;
            self.fresh = true;
        }
        if self.fresh || protected || self.filtered.is_none() {
            self.input = Some(input);
            self.filtered = Some(input);
            self.applied = Some(input);
            self.moving = false;
            self.fresh = false;
            self.last_advance = now;
            self.last_move_at = now;
            if self.held && self.held_at.is_none() {
                self.held_at = Some(input);
            }
            return;
        }
        // The filter runs on the previous reading up to now, and only then takes the new one.
        self.advance(now);
        self.input = Some(input);
        if self.held {
            self.release_if_moved();
            return;
        }
        self.move_towards_input(now);
    }

    // No value: the filter stands still, the target stays where it is, and after the limit the
    // follower falls back. Its clock moves on so that resuming does not jump.
    fn lose(&mut self, now: u64) {
        let since = *self.lost_since.get_or_insert(now);
        if !self.fallback && now.saturating_sub(since) >= LOST_LIMIT_MS {
            self.fallback = true;
            self.held = false;
            self.held_at = None;
            self.moving = false;
            self.fresh = true;
        }
        self.last_advance = now;
        self.last_move_at = now;
    }

    // Exponential filter of the input, from the last advance to now. The filter snaps to the input
    // once it is within SETTLED_GAP of it, so it never stops one rounding step short of the input.
    fn advance(&mut self, now: u64) {
        if let (Some(input), Some(filtered)) = (self.input, self.filtered) {
            let elapsed = now.saturating_sub(self.last_advance) as f64;
            let next = input + (filtered - input) * (-elapsed / FILTER_TAU_MS).exp();
            self.filtered = Some(if (next - input).abs() < SETTLED_GAP {
                input
            } else {
                next
            });
        }
        self.last_advance = now;
    }

    // Ends a hold once the filtered value has moved far enough, then the monitor moves on to the
    // input like any other change.
    fn release_if_moved(&mut self) {
        let (Some(filtered), Some(held_at)) = (self.filtered, self.held_at) else {
            return;
        };
        if released_by(held_at, filtered) {
            self.held = false;
            self.held_at = None;
            self.applied = Some(filtered);
            self.moving = true;
            self.last_move_at = self.last_advance;
        }
    }

    // The move rules: a change of at least START_GAP starts moving once the filter is FILTER_GAP
    // away; while moving, the applied value follows the filter once a second and lands on the input
    // when it is close.
    fn move_towards_input(&mut self, now: u64) {
        let (Some(input), Some(filtered), Some(applied)) =
            (self.input, self.filtered, self.applied)
        else {
            return;
        };
        if !self.moving
            && (input - applied).abs() >= START_GAP
            && (filtered - applied).abs() >= FILTER_GAP
        {
            self.moving = true;
        }
        if self.moving && now.saturating_sub(self.last_move_at) >= MOVE_INTERVAL_MS {
            self.applied = Some(filtered);
            self.last_move_at = now;
            if (input - filtered).abs() <= LAND_GAP {
                self.applied = Some(input);
                self.filtered = Some(input);
                self.moving = false;
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn point(value: f64, brightness: f64) -> SensorPoint {
        SensorPoint { value, brightness }
    }

    // Lux to percent, as a user would enter it: 5 lux is 12 percent, 800 lux is 85 percent.
    fn curve() -> Vec<SensorPoint> {
        vec![point(5.0, 12.0), point(800.0, 85.0)]
    }

    // Identity between 1 and 100, so a reading is its own percent in the dynamic tests.
    fn identity() -> Vec<SensorPoint> {
        vec![point(1.0, 1.0), point(100.0, 100.0)]
    }

    fn close(a: f64, b: f64) -> bool {
        (a - b).abs() < 1e-6
    }

    fn mapped(value: f64) -> f64 {
        map_value(&curve(), value).unwrap()
    }

    #[test]
    fn interpolates_between_points_and_holds_the_first_and_last_brightness() {
        let c = curve();
        assert!(close(map_value(&c, 5.0).unwrap(), 12.0));
        assert!(close(map_value(&c, 800.0).unwrap(), 85.0));
        assert!(close(map_value(&c, -100.0).unwrap(), 12.0));
        assert!(close(map_value(&c, 5000.0).unwrap(), 85.0));
        let middle = 12.0 + (402.5 - 5.0) * (85.0 - 12.0) / (800.0 - 5.0);
        assert!(close(map_value(&c, 402.5).unwrap(), middle));
    }

    #[test]
    fn a_falling_curve_maps_brightness_down_as_the_value_rises() {
        let c = vec![point(100.0, 80.0), point(900.0, 20.0)];
        assert!(close(map_value(&c, 500.0).unwrap(), 50.0));
        assert!(close(map_value(&c, 1000.0).unwrap(), 20.0));
    }

    #[test]
    fn there_is_no_implicit_zero_point_so_a_value_of_zero_keeps_the_first_brightness() {
        assert!(close(map_value(&curve(), 0.0).unwrap(), 12.0));
    }

    #[test]
    fn a_curve_with_fewer_than_two_points_maps_nothing() {
        assert_eq!(map_value(&[point(5.0, 12.0)], 5.0), None);
        assert_eq!(map_value(&[], 5.0), None);
    }

    #[test]
    fn the_first_value_applies_at_once() {
        let mut f = Follower::new("s-1", &curve());
        f.step(1000, Some(400.0), false, false);
        assert_eq!(f.state(), FollowState::Following);
        assert!(close(f.target().unwrap(), mapped(400.0)));
    }

    #[test]
    fn a_follower_is_bound_to_its_sensor_and_curve() {
        let f = Follower::new("s-1", &curve());
        assert!(f.matches("s-1", &curve()));
        assert!(!f.matches("s-2", &curve()));
        assert!(!f.matches("s-1", &identity()));
    }

    #[test]
    fn five_percent_noise_for_ten_minutes_never_moves_the_target() {
        // 400 lux plus or minus 5 percent is about plus or minus 1.8 points on this curve, below
        // the 4 point start threshold.
        let mut f = Follower::new("s-1", &curve());
        let mut first = None;
        for second in 0..=600u64 {
            let wobble = ((second * 37 % 21) as f64 - 10.0) / 10.0;
            f.step(
                second * 1000,
                Some(400.0 * (1.0 + 0.05 * wobble)),
                false,
                false,
            );
            let target = f.target();
            assert_eq!(*first.get_or_insert(target), target, "at {second} s");
        }
    }

    #[test]
    fn a_full_range_step_reaches_within_one_point_in_ten_seconds_with_one_write_per_second() {
        let mut f = Follower::new("s-1", &[point(0.0, 1.0), point(1000.0, 100.0)]);
        f.step(0, Some(0.0), false, false);
        let change = 1000;
        f.step(change, Some(1000.0), false, false);
        let mut previous = f.target();
        let mut writes = Vec::new();
        let mut reached = None;
        for second in 1..=12u64 {
            let now = change + second * 1000;
            f.step(now, Some(1000.0), false, false);
            let target = f.target();
            if target != previous {
                writes.push(now);
                previous = target;
            }
            if reached.is_none() && target.is_some_and(|t| (t - 100.0).abs() <= 1.0) {
                reached = Some(second);
            }
        }
        assert!(
            reached.is_some_and(|second| second <= 10),
            "reached at {reached:?}"
        );
        assert!(!writes.is_empty());
        assert!(writes.windows(2).all(|pair| pair[1] - pair[0] >= 1000));
    }

    #[test]
    fn a_spike_of_200_ms_is_ignored() {
        let mut f = Follower::new("s-1", &identity());
        f.step(1000, Some(40.0), false, false);
        let steady = f.target();
        f.step(2000, Some(90.0), false, false);
        f.step(2200, Some(40.0), false, false);
        for second in 3..=20u64 {
            f.step(second * 1000, Some(40.0), false, false);
            assert_eq!(f.target(), steady, "at {second} s");
        }
        assert_eq!(f.state(), FollowState::Following);
    }

    #[test]
    fn a_manual_change_holds_until_the_light_moves_ten_points_then_following_resumes() {
        let mut f = Follower::new("s-1", &identity());
        f.step(1000, Some(40.0), false, false);
        f.hold(2000);
        assert_eq!(f.state(), FollowState::Held);
        assert_eq!(f.target(), None);
        f.step(3000, Some(52.0), false, false);
        f.step(6000, Some(52.0), false, false);
        assert_eq!(f.state(), FollowState::Held);
        assert_eq!(f.target(), None);
        f.step(7000, Some(52.0), false, false);
        assert_eq!(f.state(), FollowState::Following);
        assert!(f.target().is_some());
        for second in 8..=20u64 {
            f.step(second * 1000, Some(52.0), false, false);
        }
        assert!((f.target().unwrap() - 52.0).abs() <= 1.0);
    }

    #[test]
    fn a_hold_set_before_any_value_is_anchored_at_the_first_value() {
        let mut f = Follower::new("s-1", &identity());
        f.hold(500);
        assert_eq!(f.state(), FollowState::Held);
        f.step(1000, Some(40.0), false, false);
        assert_eq!(f.state(), FollowState::Held);
        f.step(2000, Some(60.0), false, false);
        f.step(4000, Some(60.0), false, false);
        assert_eq!(f.state(), FollowState::Following);
    }

    #[test]
    fn a_lost_value_waits_keeps_the_target_and_resumes_without_a_jump() {
        let mut f = Follower::new("s-1", &identity());
        f.step(1000, Some(40.0), false, false);
        f.step(2000, None, false, false);
        assert_eq!(f.state(), FollowState::Waiting);
        assert_eq!(f.target(), Some(40.0));
        f.step(20_000, Some(40.0), false, false);
        assert_eq!(f.state(), FollowState::Following);
        assert_eq!(f.target(), Some(40.0));
    }

    #[test]
    fn a_value_lost_for_thirty_seconds_falls_back_and_the_next_value_applies_directly() {
        let mut f = Follower::new("s-1", &identity());
        f.step(1000, Some(40.0), false, false);
        f.step(2000, None, false, false);
        f.step(31_999, None, false, false);
        assert_eq!(f.state(), FollowState::Waiting);
        f.step(32_000, None, false, false);
        assert_eq!(f.state(), FollowState::Fallback);
        assert_eq!(f.target(), None);
        f.step(40_000, Some(60.0), false, false);
        assert_eq!(f.state(), FollowState::Following);
        assert_eq!(f.target(), Some(60.0));
    }

    #[test]
    fn a_fallback_clears_a_hold() {
        let mut f = Follower::new("s-1", &identity());
        f.step(1000, Some(40.0), false, false);
        f.hold(2000);
        f.step(3000, None, false, false);
        f.step(33_000, None, false, false);
        assert_eq!(f.state(), FollowState::Fallback);
        assert!(!f.held());
    }

    #[test]
    fn protection_sets_the_target_to_the_current_value_and_restores_it() {
        let mut f = Follower::new("s-1", &identity());
        f.step(1000, Some(40.0), false, false);
        f.step(2000, Some(60.0), true, false);
        assert_eq!(f.target(), Some(60.0));
        f.step(3000, Some(60.0), false, false);
        assert_eq!(f.target(), Some(60.0));
    }

    #[test]
    fn calibration_gives_no_target_and_the_first_value_after_it_applies_directly() {
        let mut f = Follower::new("s-1", &identity());
        f.step(1000, Some(40.0), false, false);
        f.step(2000, Some(80.0), false, true);
        assert_eq!(f.state(), FollowState::Calibrating);
        assert_eq!(f.target(), None);
        f.step(3000, Some(80.0), false, true);
        assert_eq!(f.target(), None);
        f.step(5000, Some(80.0), false, false);
        assert_eq!(f.state(), FollowState::Following);
        assert_eq!(f.target(), Some(80.0));
    }

    #[test]
    fn a_tick_is_needed_only_while_the_follower_moves_or_its_input_is_far_from_the_applied_value() {
        let mut f = Follower::new("s-1", &identity());
        f.step(1000, Some(40.0), false, false);
        assert_eq!(f.next_tick_in(1000), None);
        f.step(2000, Some(60.0), false, false);
        assert_eq!(f.next_tick_in(2000), Some(TICK_MS));
    }

    #[test]
    fn while_lost_the_tick_is_the_remaining_time_to_the_fallback() {
        let mut f = Follower::new("s-1", &identity());
        f.step(1000, Some(40.0), false, false);
        f.step(2000, None, false, false);
        assert_eq!(f.next_tick_in(11_000), Some(LOST_LIMIT_MS - 9000));
        assert_eq!(f.next_tick_in(31_999), Some(1));
    }

    #[test]
    fn a_follower_that_is_in_fallback_needs_no_tick() {
        let mut f = Follower::new("s-1", &identity());
        f.step(1000, Some(40.0), false, false);
        f.step(2000, None, false, false);
        f.step(32_000, None, false, false);
        assert_eq!(f.state(), FollowState::Fallback);
        assert_eq!(f.next_tick_in(32_000), None);
    }

    #[test]
    fn a_hold_with_the_input_six_points_away_and_settled_needs_no_tick() {
        let mut f = Follower::new("s-1", &identity());
        f.step(1000, Some(40.0), false, false);
        f.hold(2000);
        f.step(3000, Some(46.0), false, false);
        f.step(20_000, Some(46.0), false, false);
        assert_eq!(f.state(), FollowState::Held);
        assert_eq!(f.next_tick_in(20_000), None);
    }

    #[test]
    fn a_hold_taken_during_a_move_needs_no_tick_while_the_input_is_within_the_release_gap() {
        let mut f = Follower::new("s-1", &identity());
        f.step(1000, Some(40.0), false, false);
        f.step(2000, Some(50.0), false, false);
        f.step(3000, Some(50.0), false, false);
        assert_eq!(f.next_tick_in(3000), Some(TICK_MS));
        f.hold(3000);
        assert_eq!(f.state(), FollowState::Held);
        assert_eq!(f.next_tick_in(3000), None);
        f.step(4000, Some(50.0), false, false);
        assert_eq!(f.state(), FollowState::Held);
        assert_eq!(f.next_tick_in(4000), None);
    }

    #[test]
    fn a_hold_with_the_input_ten_points_away_releases_and_ticks_until_then() {
        let mut f = Follower::new("s-1", &identity());
        f.step(1000, Some(40.0), false, false);
        f.hold(2000);
        f.step(3000, Some(52.0), false, false);
        assert_eq!(f.next_tick_in(3000), Some(TICK_MS));
        for second in 4..=6u64 {
            f.step(second * 1000, Some(52.0), false, false);
            assert_eq!(f.state(), FollowState::Held, "at {second} s");
            assert_eq!(f.next_tick_in(second * 1000), Some(TICK_MS));
        }
        f.step(7000, Some(52.0), false, false);
        assert_eq!(f.state(), FollowState::Following);
        assert_eq!(f.next_tick_in(7000), Some(TICK_MS));
    }

    #[test]
    fn a_hold_releases_when_the_input_settles_exactly_ten_points_up_and_then_stops_ticking() {
        // The filter approaches the input and would stop one ulp short of it, so the release never
        // happened at exactly RELEASE_GAP while the tick kept running.
        let mut f = Follower::new("s-1", &identity());
        f.step(1000, Some(40.0), false, false);
        f.hold(2000);
        for second in 3..=120u64 {
            f.step(second * 1000, Some(50.0), false, false);
        }
        assert_eq!(f.state(), FollowState::Following);
        assert_eq!(f.target(), Some(50.0));
        assert_eq!(f.next_tick_in(120_000), None);
    }

    #[test]
    fn a_hold_releases_when_the_input_settles_exactly_ten_points_down_and_then_stops_ticking() {
        let mut f = Follower::new("s-1", &identity());
        f.step(1000, Some(50.0), false, false);
        f.hold(2000);
        for second in 3..=120u64 {
            f.step(second * 1000, Some(40.0), false, false);
        }
        assert_eq!(f.state(), FollowState::Following);
        assert_eq!(f.target(), Some(40.0));
        assert_eq!(f.next_tick_in(120_000), None);
    }

    #[test]
    fn state_names_match_the_snapshot_words() {
        assert_eq!(FollowState::Off.name(), "off");
        assert_eq!(FollowState::NotConfigured.name(), "not_configured");
        assert_eq!(FollowState::Waiting.name(), "waiting");
        assert_eq!(FollowState::Following.name(), "following");
        assert_eq!(FollowState::Held.name(), "held");
        assert_eq!(FollowState::Calibrating.name(), "calibrating");
        assert_eq!(FollowState::Fallback.name(), "fallback");
    }
}

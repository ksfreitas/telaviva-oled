//! Lock-on-absence stage. Pure state: the core feeds it facts, it never performs OS calls.

// The dim write has this long, after the delay elapsed, to settle. After that the screensaver is
// requested even if a monitor still has a pending write, so a monitor that refuses the command
// never blocks the action.
const DIM_SETTLE_GRACE_MS: u64 = 10_000;

// The action taken on absence: lock the session, or start the screensaver.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AbsenceAction {
    Lock,
    Screensaver,
}

impl AbsenceAction {
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Lock => "lock",
            Self::Screensaver => "screensaver",
        }
    }

    // Only "screensaver" selects the screensaver. Any other value selects the lock.
    pub fn from_setting(value: &str) -> Self {
        match value {
            "screensaver" => Self::Screensaver,
            _ => Self::Lock,
        }
    }
}

// Facts the core observed for one evaluation.
#[derive(Debug, Clone, Copy)]
pub struct LockFacts {
    pub enabled: bool,
    pub dimmed: bool,
    pub session_active: bool,
    // The detector supports the absence: the camera sees a face (camera source), or the sensor's
    // verdict is an absence (sensor sources). The core sets it.
    pub detector_ready: bool,
    // The action the setting selects now. A request copies it, so later changes do not reach it.
    pub action: AbsenceAction,
    // The core's screensaver state is "active".
    pub saver_active: bool,
    // Every presence dim has reached its display. The built-in display always has.
    pub dim_settled: bool,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum LockStage {
    Idle,
    Armed {
        since_ms: u64,
    },
    // seen_inactive: the session went inactive while the request was waiting for its result.
    // action: the absence action fixed when the request was made.
    Requested {
        token: u64,
        seen_inactive: bool,
        action: AbsenceAction,
    },
    Locked {
        token: u64,
        seen_inactive: bool,
        action: AbsenceAction,
    },
    // seen_inactive: the session went inactive after the report, so a late success is accepted.
    Failed {
        token: u64,
        seen_inactive: bool,
        action: AbsenceAction,
    },
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LockState {
    stage: LockStage,
    next_token: u64,
}

impl Default for LockState {
    fn default() -> Self {
        Self::new()
    }
}

impl LockState {
    pub fn new() -> Self {
        Self {
            stage: LockStage::Idle,
            next_token: 1,
        }
    }

    pub fn stage(&self) -> LockStage {
        self.stage
    }

    pub fn name(&self) -> &'static str {
        match self.stage {
            LockStage::Idle => "idle",
            LockStage::Armed { .. } => "armed",
            LockStage::Requested { .. } => "requested",
            LockStage::Locked { .. } => "locked",
            LockStage::Failed { .. } => "failed",
        }
    }

    pub fn requested(&self) -> bool {
        matches!(self.stage, LockStage::Requested { .. })
    }

    pub fn token(&self) -> Option<u64> {
        match self.stage {
            LockStage::Requested { token, .. }
            | LockStage::Locked { token, .. }
            | LockStage::Failed { token, .. } => Some(token),
            LockStage::Idle | LockStage::Armed { .. } => None,
        }
    }

    // The action of the current request while a token exists, otherwise the current setting.
    pub fn action(&self, current: AbsenceAction) -> AbsenceAction {
        match self.stage {
            LockStage::Requested { action, .. }
            | LockStage::Locked { action, .. }
            | LockStage::Failed { action, .. } => action,
            LockStage::Idle | LockStage::Armed { .. } => current,
        }
    }

    // True while this stage holds the camera. A session lock holds it while the session is
    // inactive. A screensaver also holds it while the screensaver runs.
    pub fn holds_camera(&self, session_active: bool, saver_active: bool) -> bool {
        match self.stage {
            LockStage::Locked { action, .. } => match action {
                AbsenceAction::Lock => !session_active,
                AbsenceAction::Screensaver => saver_active || !session_active,
            },
            _ => false,
        }
    }

    // True while a screensaver hold is active. The core keeps the presence dim during the hold.
    pub fn screensaver_held(&self) -> bool {
        match self.stage {
            LockStage::Locked { action, .. } => action == AbsenceAction::Screensaver,
            _ => false,
        }
    }

    // Recomputes the stage from the facts. Returns true when the stage value changed.
    pub fn sync(&mut self, facts: LockFacts) -> bool {
        let before = self.stage;
        let c = condition(facts);
        self.stage = match before {
            LockStage::Idle => LockStage::Idle,
            LockStage::Armed { .. } => {
                if c {
                    before
                } else {
                    LockStage::Idle
                }
            }
            // A request or a failed report survives the session going inactive, because the lock
            // result can arrive after the session state change (or, for Failed, late). It ends
            // when the option or the dim goes away, when the camera loses the face while the
            // session is active, or when the session is active again after having been inactive.
            LockStage::Requested {
                token,
                seen_inactive,
                action,
            } => match pending_seen(facts, seen_inactive) {
                Some(seen_inactive) => LockStage::Requested {
                    token,
                    seen_inactive,
                    action,
                },
                None => LockStage::Idle,
            },
            LockStage::Failed {
                token,
                seen_inactive,
                action,
            } => match pending_seen(facts, seen_inactive) {
                Some(seen_inactive) => LockStage::Failed {
                    token,
                    seen_inactive,
                    action,
                },
                None => LockStage::Idle,
            },
            LockStage::Locked {
                token,
                seen_inactive,
                action,
            } => {
                // Locked ignores detector_ready and the session state, except to note that the
                // session went inactive and then active again. A screensaver hold ends on the
                // screensaver state instead: it ends when the screensaver is no longer running
                // while the session is active.
                let seen_inactive = seen_inactive || !facts.session_active;
                let ends = match action {
                    AbsenceAction::Lock => seen_inactive && facts.session_active,
                    AbsenceAction::Screensaver => !facts.saver_active && facts.session_active,
                };
                if !facts.enabled || !facts.dimmed || ends {
                    LockStage::Idle
                } else {
                    LockStage::Locked {
                        token,
                        seen_inactive,
                        action,
                    }
                }
            }
        };
        self.stage != before
    }

    // Call after an absent sample was applied. Returns true when the stage value changed.
    pub fn observe_absent(&mut self, captured_at_ms: u64, delay_ms: u64, facts: LockFacts) -> bool {
        let before = self.stage;
        self.sync(facts);
        let stage = self.stage;
        let c = condition(facts);
        self.stage = match stage {
            LockStage::Idle if c => LockStage::Armed {
                since_ms: captured_at_ms,
            },
            // Only the screensaver request also waits for the presence dims to settle, and only
            // until DIM_SETTLE_GRACE_MS after the delay. A screensaver that already runs (started
            // by the OS or the user) is not requested, so the stage stays Armed. A saver the app
            // did not start therefore never holds the camera.
            LockStage::Armed { since_ms }
                if c && delay_elapsed(since_ms, captured_at_ms, delay_ms)
                    && dims_ready(facts, since_ms, captured_at_ms, delay_ms)
                    && !(facts.action == AbsenceAction::Screensaver && facts.saver_active) =>
            {
                let token = self.next_token;
                self.next_token += 1;
                LockStage::Requested {
                    token,
                    seen_inactive: false,
                    action: facts.action,
                }
            }
            other => other,
        };
        self.stage != before
    }

    // Drops an armed stage, whose arming time was read on the clock of the presence source that has
    // been replaced. A request or a result is left alone.
    pub fn forget_arming(&mut self) {
        if matches!(self.stage, LockStage::Armed { .. }) {
            self.stage = LockStage::Idle;
        }
    }

    // Applies a lock result. Only the request with the current token is accepted.
    pub fn result(&mut self, token: u64, ok: bool) -> bool {
        let stage = self.stage;
        match stage {
            LockStage::Requested {
                token: current,
                seen_inactive,
                action,
            } if current == token => {
                self.stage = if ok {
                    LockStage::Locked {
                        token,
                        seen_inactive,
                        action,
                    }
                } else {
                    LockStage::Failed {
                        token,
                        seen_inactive,
                        action,
                    }
                };
                true
            }
            // A lock that landed after the shell reported it as not confirmed: the session is now
            // inactive, so the earlier failure was premature. A late failure changes nothing.
            LockStage::Failed {
                token: current,
                seen_inactive: true,
                action,
            } if current == token && ok => {
                self.stage = LockStage::Locked {
                    token,
                    seen_inactive: true,
                    action,
                };
                true
            }
            _ => false,
        }
    }
}

// The absence condition C: the absence action (lock or screensaver) is allowed only while the
// presence dim is on and the detector is ready (see LockFacts::detector_ready) in an active session.
fn condition(facts: LockFacts) -> bool {
    facts.enabled && facts.dimmed && facts.session_active && facts.detector_ready
}

// Shared rule of Requested and Failed. Returns the updated seen_inactive while the stage stays,
// or None when it returns to Idle. The face part applies only while the session is active, and
// an active session after an inactive one ends the stage.
fn pending_seen(facts: LockFacts, seen_inactive: bool) -> Option<bool> {
    let seen_inactive = seen_inactive || !facts.session_active;
    let stays = facts.enabled
        && facts.dimmed
        && if facts.session_active {
            !seen_inactive && facts.detector_ready
        } else {
            true
        };
    stays.then_some(seen_inactive)
}

// True once the confirming sample is at least delay_ms after the arming sample.
fn delay_elapsed(since_ms: u64, captured_at_ms: u64, delay_ms: u64) -> bool {
    captured_at_ms > since_ms && captured_at_ms.saturating_sub(since_ms) >= delay_ms
}

// The lock ignores the dims. The screensaver waits for them to settle, but only until
// DIM_SETTLE_GRACE_MS after the delay, so a monitor that refuses the write cannot block it.
fn dims_ready(facts: LockFacts, since_ms: u64, captured_at_ms: u64, delay_ms: u64) -> bool {
    facts.action == AbsenceAction::Lock
        || facts.dim_settled
        || delay_elapsed(
            since_ms,
            captured_at_ms,
            delay_ms.saturating_add(DIM_SETTLE_GRACE_MS),
        )
}

#[cfg(test)]
mod tests {
    use super::*;

    fn all_on() -> LockFacts {
        LockFacts {
            enabled: true,
            dimmed: true,
            session_active: true,
            detector_ready: true,
            action: AbsenceAction::Lock,
            saver_active: false,
            dim_settled: true,
        }
    }

    // The screensaver action, with the screensaver not running yet.
    fn screensaver_on() -> LockFacts {
        LockFacts {
            action: AbsenceAction::Screensaver,
            ..all_on()
        }
    }

    // The screensaver action, while the screensaver runs.
    fn saver_running() -> LockFacts {
        LockFacts {
            saver_active: true,
            ..screensaver_on()
        }
    }

    // The screensaver action, with the screensaver not running. Stages are built with these
    // facts, because a running screensaver that the app did not start is never requested.
    fn saver_idle() -> LockFacts {
        LockFacts {
            saver_active: false,
            ..saver_running()
        }
    }

    // Each entry turns exactly one part of the condition false.
    fn each_break() -> [LockFacts; 4] {
        let mut out = [all_on(); 4];
        out[0].enabled = false;
        out[1].dimmed = false;
        out[2].session_active = false;
        out[3].detector_ready = false;
        out
    }

    // Armed at 1000 ms, with a 5000 ms delay.
    fn armed(facts: LockFacts) -> LockState {
        let mut s = LockState::new();
        assert!(s.observe_absent(1000, 5000, facts));
        s
    }

    // Requested with token 1 at 6000 ms.
    fn requested(facts: LockFacts) -> LockState {
        let mut s = armed(facts);
        assert!(s.observe_absent(6000, 5000, facts));
        s
    }

    fn locked(facts: LockFacts) -> LockState {
        let mut s = requested(facts);
        assert!(s.result(1, true));
        s
    }

    fn failed(facts: LockFacts) -> LockState {
        let mut s = requested(facts);
        assert!(s.result(1, false));
        s
    }

    #[test]
    fn names_follow_stage() {
        let on = all_on();
        assert_eq!(LockState::default().stage(), LockStage::Idle);
        assert_eq!(LockState::new().name(), "idle");
        assert_eq!(armed(on).name(), "armed");
        assert_eq!(requested(on).name(), "requested");
        assert_eq!(locked(on).name(), "locked");
        assert_eq!(failed(on).name(), "failed");
    }

    #[test]
    fn arms_only_when_condition_holds() {
        for facts in each_break() {
            let mut s = LockState::new();
            assert!(!s.observe_absent(1000, 5000, facts));
            assert_eq!(s.stage(), LockStage::Idle);
        }
        assert_eq!(armed(all_on()).stage(), LockStage::Armed { since_ms: 1000 });
    }

    #[test]
    fn no_request_before_delay() {
        let on = all_on();
        let mut s = armed(on);
        assert!(!s.observe_absent(1000, 5000, on));
        assert!(!s.observe_absent(5999, 5000, on));
        assert_eq!(s.stage(), LockStage::Armed { since_ms: 1000 });
        assert!(!s.requested());
        assert_eq!(s.token(), None);
    }

    #[test]
    fn requests_exactly_at_delay_with_increasing_tokens() {
        let on = all_on();
        let mut s = requested(on);
        assert_eq!(
            s.stage(),
            LockStage::Requested {
                token: 1,
                seen_inactive: false,
                action: AbsenceAction::Lock
            }
        );
        assert!(s.requested());
        assert_eq!(s.token(), Some(1));

        // A sample without a face ends the episode; the next episode takes the next token.
        let mut no_face = all_on();
        no_face.detector_ready = false;
        assert!(s.observe_absent(7000, 5000, no_face));
        assert_eq!(s.stage(), LockStage::Idle);
        assert!(s.observe_absent(8000, 5000, on));
        assert!(!s.observe_absent(12999, 5000, on));
        assert!(s.observe_absent(13000, 5000, on));
        assert_eq!(
            s.stage(),
            LockStage::Requested {
                token: 2,
                seen_inactive: false,
                action: AbsenceAction::Lock
            }
        );
    }

    #[test]
    fn arm_on_dim_then_request_after_delay() {
        let on = all_on();
        let mut s = LockState::new();
        // The absent sample that produced the dim arms the stage.
        assert!(s.observe_absent(2000, 3000, on));
        assert_eq!(s.name(), "armed");
        assert!(!s.observe_absent(4999, 3000, on));
        assert_eq!(s.name(), "armed");
        assert!(s.observe_absent(5000, 3000, on));
        assert_eq!(s.name(), "requested");
        assert_eq!(s.token(), Some(1));
    }

    #[test]
    fn armed_requested_and_failed_return_to_idle_when_condition_breaks() {
        for off in each_break() {
            let mut s = armed(all_on());
            assert!(s.sync(off));
            assert_eq!(s.stage(), LockStage::Idle);

            // An inactive session alone keeps Requested and Failed (see the tests below).
            if !off.session_active {
                continue;
            }
            let mut s = requested(all_on());
            assert!(s.sync(off));
            assert_eq!(s.stage(), LockStage::Idle);

            let mut s = failed(all_on());
            assert!(s.sync(off));
            assert_eq!(s.stage(), LockStage::Idle);
        }
    }

    fn inactive() -> LockFacts {
        let mut f = all_on();
        f.session_active = false;
        f
    }

    #[test]
    fn requested_survives_an_inactive_session_and_accepts_the_result() {
        let mut s = requested(all_on());
        s.sync(inactive());
        assert_eq!(
            s.stage(),
            LockStage::Requested {
                token: 1,
                seen_inactive: true,
                action: AbsenceAction::Lock
            }
        );
        // The camera also loses the face once the session is inactive; the request stays.
        let mut inactive_no_face = inactive();
        inactive_no_face.detector_ready = false;
        s.sync(inactive_no_face);
        assert_eq!(s.name(), "requested");
        assert!(s.result(1, true));
        assert_eq!(s.name(), "locked");
        assert!(s.holds_camera(false, false));
    }

    #[test]
    fn requested_after_inactive_returns_to_idle_when_session_is_active_again() {
        let mut s = requested(all_on());
        s.sync(inactive());
        assert!(s.sync(all_on()));
        assert_eq!(s.stage(), LockStage::Idle);
    }

    #[test]
    fn requested_and_failed_after_inactive_end_when_option_or_dim_goes() {
        let mut off = inactive();
        off.enabled = false;
        let mut undimmed = inactive();
        undimmed.dimmed = false;
        for facts in [off, undimmed] {
            let mut s = requested(all_on());
            s.sync(inactive());
            assert!(s.sync(facts));
            assert_eq!(s.stage(), LockStage::Idle);

            let mut s = failed(all_on());
            s.sync(inactive());
            assert!(s.sync(facts));
            assert_eq!(s.stage(), LockStage::Idle);
        }
    }

    #[test]
    fn late_success_moves_failed_to_locked_only_when_the_session_went_inactive() {
        let mut s = failed(all_on());
        // Still active: a success for a Failed stage is ignored.
        assert!(!s.result(1, true));
        assert_eq!(s.name(), "failed");

        s.sync(inactive());
        // A late failure and a wrong token change nothing.
        assert!(!s.result(1, false));
        assert!(!s.result(2, true));
        assert_eq!(s.name(), "failed");
        assert!(s.result(1, true));
        assert_eq!(
            s.stage(),
            LockStage::Locked {
                token: 1,
                seen_inactive: true,
                action: AbsenceAction::Lock
            }
        );
        assert!(s.holds_camera(false, false));
    }

    #[test]
    fn failed_after_inactive_returns_to_idle_when_session_is_active_again() {
        let mut s = failed(all_on());
        s.sync(inactive());
        assert!(s.sync(all_on()));
        assert_eq!(s.stage(), LockStage::Idle);
        assert!(!s.result(1, true));
    }

    #[test]
    fn locked_stays_while_session_inactive_or_face_missing() {
        let on = all_on();
        let mut inactive = all_on();
        inactive.session_active = false;
        let mut no_face = all_on();
        no_face.detector_ready = false;

        let mut s = locked(on);
        assert!(!s.sync(on));
        assert_eq!(s.name(), "locked");

        s.sync(inactive);
        assert_eq!(s.name(), "locked");
        assert_eq!(s.token(), Some(1));

        // A missing face does not end a locked episode, even with the session inactive.
        let mut inactive_no_face = inactive;
        inactive_no_face.detector_ready = false;
        s.sync(inactive_no_face);
        assert_eq!(s.name(), "locked");

        let mut s = locked(on);
        assert!(!s.sync(no_face));
        assert_eq!(s.name(), "locked");
    }

    #[test]
    fn locked_leaves_when_session_active_again_after_inactive() {
        let on = all_on();
        let mut inactive = all_on();
        inactive.session_active = false;
        let mut s = locked(on);
        s.sync(inactive);
        assert!(s.sync(on));
        assert_eq!(s.stage(), LockStage::Idle);
    }

    #[test]
    fn locked_leaves_when_dimmed_or_disabled() {
        let on = all_on();
        let mut undimmed = all_on();
        undimmed.dimmed = false;
        let mut s = locked(on);
        assert!(s.sync(undimmed));
        assert_eq!(s.stage(), LockStage::Idle);

        let mut disabled = all_on();
        disabled.enabled = false;
        let mut s = locked(on);
        assert!(s.sync(disabled));
        assert_eq!(s.stage(), LockStage::Idle);
    }

    #[test]
    fn result_moves_requested_to_locked_or_failed() {
        let on = all_on();
        let mut s = requested(on);
        assert!(s.result(1, true));
        assert_eq!(s.name(), "locked");
        assert_eq!(s.token(), Some(1));

        let mut s = requested(on);
        assert!(s.result(1, false));
        assert_eq!(
            s.stage(),
            LockStage::Failed {
                token: 1,
                seen_inactive: false,
                action: AbsenceAction::Lock
            }
        );
    }

    #[test]
    fn result_ignores_wrong_token_or_stage() {
        let on = all_on();
        let mut s = requested(on);
        assert!(!s.result(2, true));
        assert!(!s.result(2, false));
        assert_eq!(
            s.stage(),
            LockStage::Requested {
                token: 1,
                seen_inactive: false,
                action: AbsenceAction::Lock
            }
        );

        let mut s = LockState::new();
        assert!(!s.result(1, true));
        assert_eq!(s.name(), "idle");

        let mut s = armed(on);
        assert!(!s.result(1, false));
        assert_eq!(s.stage(), LockStage::Armed { since_ms: 1000 });

        let mut s = locked(on);
        assert!(!s.result(1, false));
        assert_eq!(s.name(), "locked");

        let mut s = failed(on);
        assert!(!s.result(1, true));
        assert_eq!(
            s.stage(),
            LockStage::Failed {
                token: 1,
                seen_inactive: false,
                action: AbsenceAction::Lock
            }
        );
    }

    #[test]
    fn holds_camera_only_when_locked_and_session_inactive() {
        let on = all_on();
        assert!(locked(on).holds_camera(false, false));
        assert!(!locked(on).holds_camera(true, false));
        assert!(!LockState::new().holds_camera(false, false));
        assert!(!armed(on).holds_camera(false, false));
        assert!(!requested(on).holds_camera(false, false));
        assert!(!failed(on).holds_camera(false, false));
    }

    #[test]
    fn failed_does_not_request_again_until_idle() {
        let on = all_on();
        let mut no_face = all_on();
        no_face.detector_ready = false;

        let mut s = failed(on);
        assert!(!s.observe_absent(10_000, 5000, on));
        assert!(!s.observe_absent(20_000, 5000, on));
        assert_eq!(
            s.stage(),
            LockStage::Failed {
                token: 1,
                seen_inactive: false,
                action: AbsenceAction::Lock
            }
        );

        assert!(s.observe_absent(30_000, 5000, no_face));
        assert_eq!(s.name(), "idle");
        assert!(s.observe_absent(31_000, 5000, on));
        assert!(s.observe_absent(36_000, 5000, on));
        assert_eq!(
            s.stage(),
            LockStage::Requested {
                token: 2,
                seen_inactive: false,
                action: AbsenceAction::Lock
            }
        );
    }

    #[test]
    fn request_carries_its_action_through_every_stage() {
        let saver = AbsenceAction::Screensaver;
        let on = screensaver_on();

        let mut s = requested(on);
        assert_eq!(
            s.stage(),
            LockStage::Requested {
                token: 1,
                seen_inactive: false,
                action: saver
            }
        );
        assert!(s.result(1, true));
        assert_eq!(
            s.stage(),
            LockStage::Locked {
                token: 1,
                seen_inactive: false,
                action: saver
            }
        );

        let mut s = failed(on);
        assert_eq!(
            s.stage(),
            LockStage::Failed {
                token: 1,
                seen_inactive: false,
                action: saver
            }
        );
        // A late success after the session went inactive keeps the action.
        let mut inactive_saver = on;
        inactive_saver.session_active = false;
        s.sync(inactive_saver);
        assert!(s.result(1, true));
        assert_eq!(
            s.stage(),
            LockStage::Locked {
                token: 1,
                seen_inactive: true,
                action: saver
            }
        );
    }

    #[test]
    fn stored_action_ignores_a_later_setting_change() {
        let saver = AbsenceAction::Screensaver;
        let mut lock_setting = saver_running();
        lock_setting.action = AbsenceAction::Lock;

        let mut s = requested(screensaver_on());
        assert!(!s.sync(lock_setting));
        assert_eq!(s.action(AbsenceAction::Lock), saver);
        assert!(s.result(1, true));
        assert!(!s.sync(lock_setting));
        assert_eq!(
            s.stage(),
            LockStage::Locked {
                token: 1,
                seen_inactive: false,
                action: saver
            }
        );
        // A new request takes the setting that is current when it is made.
        let next = requested(lock_setting);
        assert_eq!(next.action(saver), AbsenceAction::Lock);
    }

    #[test]
    fn action_is_stored_while_a_token_exists_and_current_otherwise() {
        let saver = AbsenceAction::Screensaver;
        let lock = AbsenceAction::Lock;
        assert_eq!(LockState::new().action(saver), saver);
        assert_eq!(armed(screensaver_on()).action(lock), lock);
        assert_eq!(requested(screensaver_on()).action(lock), saver);
        assert_eq!(locked(screensaver_on()).action(lock), saver);
        assert_eq!(failed(screensaver_on()).action(lock), saver);
    }

    #[test]
    fn screensaver_hold_covers_the_running_saver_or_an_inactive_session() {
        let s = locked(saver_idle());
        assert!(s.holds_camera(true, true));
        assert!(s.holds_camera(false, true));
        assert!(s.holds_camera(false, false));
        assert!(!s.holds_camera(true, false));
        // Requested and Failed never hold the camera.
        assert!(!requested(saver_idle()).holds_camera(false, true));
        assert!(!failed(saver_idle()).holds_camera(false, true));
    }

    #[test]
    fn screensaver_hold_releases_when_the_saver_ends_with_the_session_active() {
        let mut s = locked(saver_idle());
        let mut ended = saver_running();
        ended.saver_active = false;
        assert!(s.sync(ended));
        assert_eq!(s.stage(), LockStage::Idle);
    }

    #[test]
    fn screensaver_hold_survives_an_inactive_session_while_the_saver_runs() {
        let mut s = locked(saver_idle());
        let mut inactive = saver_running();
        inactive.session_active = false;
        s.sync(inactive);
        // The session is active again but the screensaver still runs: the hold stays.
        assert!(!s.sync(saver_running()));
        assert_eq!(
            s.stage(),
            LockStage::Locked {
                token: 1,
                seen_inactive: true,
                action: AbsenceAction::Screensaver
            }
        );
    }

    #[test]
    fn screensaver_hold_stays_when_the_saver_ends_while_the_session_is_inactive() {
        let mut s = locked(saver_idle());
        let mut ended_inactive = saver_running();
        ended_inactive.saver_active = false;
        ended_inactive.session_active = false;
        s.sync(ended_inactive);
        assert_eq!(s.name(), "locked");
        assert!(s.holds_camera(false, false));
        // The session is active again and the saver has stopped: the hold ends.
        let mut ended = saver_running();
        ended.saver_active = false;
        assert!(s.sync(ended));
        assert_eq!(s.stage(), LockStage::Idle);
    }

    #[test]
    fn lock_action_ignores_the_screensaver() {
        let mut s = locked(all_on());
        let mut saver_on = all_on();
        saver_on.saver_active = true;
        assert!(!s.sync(saver_on));
        assert_eq!(s.name(), "locked");
        assert!(!s.holds_camera(true, true));
        assert!(s.holds_camera(false, true));
        assert!(s.holds_camera(false, false));
    }

    #[test]
    fn screensaver_request_waits_until_the_dims_settle() {
        let mut unsettled = screensaver_on();
        unsettled.dim_settled = false;
        let mut s = LockState::new();
        assert!(s.observe_absent(1000, 5000, unsettled));
        // The delay has elapsed, but the dim is not settled: the stage stays Armed.
        assert!(!s.observe_absent(6000, 5000, unsettled));
        assert_eq!(s.stage(), LockStage::Armed { since_ms: 1000 });
        assert!(!s.requested());
        // The next absent sample with the dim settled requests the screensaver.
        assert!(s.observe_absent(7000, 5000, screensaver_on()));
        assert_eq!(
            s.stage(),
            LockStage::Requested {
                token: 1,
                seen_inactive: false,
                action: AbsenceAction::Screensaver
            }
        );
    }

    #[test]
    fn screensaver_request_stops_waiting_for_unsettled_dims_after_the_grace() {
        let mut unsettled = screensaver_on();
        unsettled.dim_settled = false;
        let mut s = LockState::new();
        assert!(s.observe_absent(1000, 5000, unsettled));
        // The dim never settles. Past the delay but within the grace, the stage stays Armed.
        assert!(!s.observe_absent(6000, 5000, unsettled));
        assert!(!s.observe_absent(15_999, 5000, unsettled));
        assert_eq!(s.stage(), LockStage::Armed { since_ms: 1000 });
        assert!(!s.requested());
        // At the end of the grace the screensaver is requested, though the dim is still unsettled.
        assert!(s.observe_absent(16_000, 5000, unsettled));
        assert_eq!(
            s.stage(),
            LockStage::Requested {
                token: 1,
                seen_inactive: false,
                action: AbsenceAction::Screensaver
            }
        );
    }

    #[test]
    fn screensaver_request_is_not_delayed_when_the_dims_settle() {
        let mut s = LockState::new();
        assert!(s.observe_absent(1000, 5000, screensaver_on()));
        // With the dims settled, the screensaver is requested at the delay, with no grace.
        assert!(s.observe_absent(6000, 5000, screensaver_on()));
        assert_eq!(s.name(), "requested");
        assert_eq!(s.token(), Some(1));
    }

    #[test]
    fn lock_request_ignores_the_dim_settled_fact() {
        let mut unsettled = all_on();
        unsettled.dim_settled = false;
        let mut s = armed(unsettled);
        assert!(s.observe_absent(6000, 5000, unsettled));
        assert_eq!(
            s.stage(),
            LockStage::Requested {
                token: 1,
                seen_inactive: false,
                action: AbsenceAction::Lock
            }
        );
    }

    #[test]
    fn locked_screensaver_leaves_when_undimmed_or_disabled() {
        let mut undimmed = saver_running();
        undimmed.dimmed = false;
        let mut s = locked(saver_idle());
        assert!(s.sync(undimmed));
        assert_eq!(s.stage(), LockStage::Idle);

        let mut disabled = saver_running();
        disabled.enabled = false;
        let mut s = locked(saver_idle());
        assert!(s.sync(disabled));
        assert_eq!(s.stage(), LockStage::Idle);
    }

    #[test]
    fn screensaver_held_is_true_only_for_a_screensaver_lock() {
        assert!(locked(saver_idle()).screensaver_held());
        assert!(!locked(all_on()).screensaver_held());
        assert!(!requested(screensaver_on()).screensaver_held());
        assert!(!failed(screensaver_on()).screensaver_held());
        assert!(!armed(screensaver_on()).screensaver_held());
        assert!(!LockState::new().screensaver_held());
    }

    #[test]
    fn screensaver_request_waits_while_a_screensaver_already_runs() {
        let mut s = LockState::new();
        assert!(s.observe_absent(1000, 5000, screensaver_on()));
        // The delay has elapsed and the dims are settled, but a saver already runs: stays Armed.
        assert!(!s.observe_absent(6000, 5000, saver_running()));
        assert_eq!(s.stage(), LockStage::Armed { since_ms: 1000 });
        assert!(!s.requested());
        // Once the saver has stopped, the next absent sample requests it.
        assert!(s.observe_absent(7000, 5000, screensaver_on()));
        assert_eq!(
            s.stage(),
            LockStage::Requested {
                token: 1,
                seen_inactive: false,
                action: AbsenceAction::Screensaver
            }
        );
    }

    #[test]
    fn lock_request_ignores_a_running_screensaver() {
        let mut s = LockState::new();
        let mut lock_with_saver = all_on();
        lock_with_saver.saver_active = true;
        assert!(s.observe_absent(1000, 5000, lock_with_saver));
        assert!(s.observe_absent(6000, 5000, lock_with_saver));
        assert_eq!(
            s.stage(),
            LockStage::Requested {
                token: 1,
                seen_inactive: false,
                action: AbsenceAction::Lock
            }
        );
    }
}

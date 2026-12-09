import CoreGraphics
import Foundation

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else { fatalError("OsdLogicTests: \(message)") }
}

/// Records every timer the model arms and fires them by hand, as Foundation would.
private final class FakeTimers {
    final class Armed {
        let delay: TimeInterval
        let action: () -> Void
        /// The virtual time at which the timer comes due.
        var due: TimeInterval = 0
        var cancelled = false
        var fired = false

        init(delay: TimeInterval, action: @escaping () -> Void) {
            self.delay = delay
            self.action = action
        }

        /// Armed means it has neither fired nor been cancelled.
        var isLive: Bool {
            !cancelled && !fired
        }
    }

    private(set) var armed: [Armed] = []

    /// The virtual clock, in seconds from the start of the test. Only `advance(by:)` moves it.
    private(set) var now: TimeInterval = 0

    /// The timers that are armed and have neither fired nor been cancelled.
    var live: [Armed] {
        armed.filter { $0.isLive }
    }

    /// The scheduler the model is given.
    func schedule(_ delay: TimeInterval, _ action: @escaping () -> Void) -> () -> Void {
        let timer = Armed(delay: delay, action: action)
        timer.due = now + delay
        armed.append(timer)
        return { timer.cancelled = true }
    }

    /// Runs the action of the timer at `index`, as if Foundation had fired it. A cancelled timer's
    /// action can also be run, which is how a late fire is tested.
    func fire(_ index: Int) {
        armed[index].fired = true
        armed[index].action()
    }

    /// Moves the virtual clock forward by `seconds`, firing each live timer that comes due on the way,
    /// earliest first. A timer re-armed by a fired action is due relative to the time it fired at.
    func advance(by seconds: TimeInterval) {
        let target = now + seconds
        while let index = nextDue(upTo: target) {
            now = armed[index].due
            fire(index)
        }
        now = target
    }

    /// The index of the live timer that comes due earliest, no later than `target`.
    private func nextDue(upTo target: TimeInterval) -> Int? {
        var best: Int?
        for index in armed.indices where armed[index].isLive && armed[index].due <= target {
            if let current = best, armed[current].due <= armed[index].due {
                continue
            }
            best = index
        }
        return best
    }
}

/// The callbacks of one model, recorded.
private final class Recorder {
    var shown: [OsdContent] = []
    var updated: [OsdContent] = []
    var hidden = 0
    var announced: [OsdContent] = []
}

private struct Harness {
    let model: OsdModel
    let timers: FakeTimers
    let recorder: Recorder
}

private func makeHarness() -> Harness {
    let timers = FakeTimers()
    let model = OsdModel(schedule: timers.schedule)
    let recorder = Recorder()
    model.onShow = { recorder.shown.append($0) }
    model.onUpdate = { recorder.updated.append($0) }
    model.onHide = { recorder.hidden += 1 }
    model.onAnnounce = { recorder.announced.append($0) }
    return Harness(model: model, timers: timers, recorder: recorder)
}

private func content(kind: OsdKind = .brightness, value: Double = 50) -> OsdContent {
    OsdContent(monitorID: "monitor-a", monitorName: "Test Monitor", kind: kind, value: value, displayID: 7)
}

/// The number of live timers armed with `delay`.
private func liveCount(_ timers: FakeTimers, delay: TimeInterval) -> Int {
    timers.live.filter { $0.delay == delay }.count
}

/// Fires the one live timer armed with `delay`.
private func fireLive(_ timers: FakeTimers, delay: TimeInterval) {
    guard let index = timers.armed.firstIndex(where: { $0.isLive && $0.delay == delay }) else {
        fatalError("OsdLogicTests: no live timer with delay \(delay)")
    }
    timers.fire(index)
}

/// The index of the first timer armed with `delay`, live or not.
private func firstIndex(_ timers: FakeTimers, delay: TimeInterval) -> Int {
    guard let index = timers.armed.firstIndex(where: { $0.delay == delay }) else {
        fatalError("OsdLogicTests: no timer was armed with delay \(delay)")
    }
    return index
}

@main
private struct OsdLogicTests {
    static func main() {
        triggerTableOnlyShowsForAKeyOnAnExternalDisplayWithItsSwitchOn()

        segmentsForZeroPercentAreEmpty()
        segmentsForFortyOnePercentPartlyFillSegmentSix()
        segmentsForOneHundredPercentAreFull()
        segmentsMutedAreAllZero()
        segmentsClampThePercent()

        resolverDraftWins()
        resolverUsesConfirmedWithoutDraft()
        resolverIgnoresAFailedDraft()
        resolverIsNilWhenNothingIsKnown()

        pickerFindsTheDisplay()
        pickerFallsBackToMainWhenTheDisplayIsMissing()
        pickerIsNilWithoutMain()

        placementIsTopRightBelowTheMenuBar()
        placementWithANonZeroOrigin()
        placementIsTopCenterWhenFullScreen()
        placementOnA2560x1440Screen()
        fullScreenDetection()

        firstShowReportsOnShowOnce()
        laterShowReportsOnUpdate()
        showCancelsAndRearmsBothTimers()
        firingTheHideTimerHidesAndClearsBothTimers()
        unchangedValueDoesNothing()
        changedValueRearmsBothTimers()
        changedValueRestartsTheHideTimer()
        updateWhileHiddenDoesNothing()
        announceFiresWithTheLatestContent()
        hideCancelsEverythingAndLateFiresDoNothing()
        lateFireOfAnEarlierTimerDoesNothing()
        aHiddenModelSchedulesNothing()
        volumeAtZeroIsMutedAndBrightnessAtZeroIsNot()
        valueBetweenZeroAndHalfIsNotMutedButRoundsToZero()
        nanValuesAreNotMutedAndAlwaysCountAsChanged()

        featureFromTheHandledKey()
        announcementKeyChoosesMutedVolumeAndBrightness()
        announcementTextFillsTheNameAndTheValue()
        announcementTextKeepsPlaceholdersInTheNameLiteral()

        print("OSD logic tests passed")
    }

    // MARK: - Trigger policy

    private static func triggerTableOnlyShowsForAKeyOnAnExternalDisplayWithItsSwitchOn() {
        for origin in OsdOrigin.allCases {
            for feature in OsdFeature.allCases {
                for external in [true, false] {
                    for brightnessOn in [true, false] {
                        for volumeOn in [true, false] {
                            // Mute follows the volume switch.
                            let switchOn = feature == .brightness ? brightnessOn : volumeOn
                            let expected = origin == .key && external && switchOn
                            let actual = OsdTriggerPolicy.shouldShow(origin: origin, feature: feature,
                                                                     displayIsExternal: external,
                                                                     brightnessEnabled: brightnessOn,
                                                                     volumeEnabled: volumeOn)
                            expect(actual == expected,
                                   "\(origin) \(feature) external \(external) brightness \(brightnessOn) volume \(volumeOn) gave \(actual)")
                        }
                    }
                }
            }
        }
    }

    // MARK: - Segments

    private static func segmentsForZeroPercentAreEmpty() {
        expect(OsdSegments.fill(percent: 0, muted: false) == Array(repeating: 0, count: 16),
               "0% leaves every segment empty")
    }

    private static func segmentsForFortyOnePercentPartlyFillSegmentSix() {
        let fill = OsdSegments.fill(percent: 41, muted: false)
        expect(fill.count == OsdSegments.count, "41% has one fraction per segment")
        for index in 0..<6 {
            expect(fill[index] == 1, "41% fills segment \(index)")
        }
        expect(abs(fill[6] - 0.56) < 0.001, "41% fills about 0.56 of segment 6, got \(fill[6])")
        for index in 7..<16 {
            expect(fill[index] == 0, "41% leaves segment \(index) empty")
        }
    }

    private static func segmentsForOneHundredPercentAreFull() {
        expect(OsdSegments.fill(percent: 100, muted: false) == Array(repeating: 1, count: 16),
               "100% fills every segment")
    }

    private static func segmentsMutedAreAllZero() {
        expect(OsdSegments.fill(percent: 80, muted: true) == Array(repeating: 0, count: 16),
               "a muted value gives all zeros")
    }

    private static func segmentsClampThePercent() {
        expect(OsdSegments.fill(percent: -5, muted: false) == Array(repeating: 0, count: 16),
               "-5% clamps to 0")
        expect(OsdSegments.fill(percent: 150, muted: false) == Array(repeating: 1, count: 16),
               "150% clamps to 100")
    }

    // MARK: - Value resolver

    private static func resolverDraftWins() {
        expect(OsdValueResolver.value(draft: 40, draftFailed: false, confirmed: 30) == 40,
               "a draft wins over the confirmed value")
    }

    private static func resolverUsesConfirmedWithoutDraft() {
        expect(OsdValueResolver.value(draft: nil, draftFailed: false, confirmed: 30) == 30,
               "without a draft the confirmed value is used")
    }

    private static func resolverIgnoresAFailedDraft() {
        expect(OsdValueResolver.value(draft: 40, draftFailed: true, confirmed: 30) == 30,
               "a failed draft gives way to the confirmed value")
    }

    private static func resolverIsNilWhenNothingIsKnown() {
        expect(OsdValueResolver.value(draft: nil, draftFailed: false, confirmed: nil) == nil,
               "with no draft and no confirmed value the result is nil")
        expect(OsdValueResolver.value(draft: 40, draftFailed: true, confirmed: nil) == nil,
               "a failed draft with no confirmed value gives nil")
    }

    // MARK: - Screen picker

    private static func pickerFindsTheDisplay() {
        expect(OsdScreenPicker.pick(displayID: 2, available: [1, 2, 3], main: 1) == 2,
               "a display that is still connected is picked")
    }

    private static func pickerFallsBackToMainWhenTheDisplayIsMissing() {
        expect(OsdScreenPicker.pick(displayID: 9, available: [1, 2, 3], main: 1) == 1,
               "a display that is not connected falls back to main")
        expect(OsdScreenPicker.pick(displayID: nil, available: [1, 2, 3], main: 1) == 1,
               "no display falls back to main")
    }

    private static func pickerIsNilWithoutMain() {
        expect(OsdScreenPicker.pick(displayID: 9, available: [1, 2], main: nil) == nil,
               "a missing display with no main gives nil")
        expect(OsdScreenPicker.pick(displayID: nil, available: [], main: nil) == nil,
               "no display and no main gives nil")
    }

    // MARK: - Placement

    private static func placementIsTopRightBelowTheMenuBar() {
        let screen = CGRect(x: 0, y: 0, width: 1440, height: 900)
        let visible = CGRect(x: 0, y: 0, width: 1440, height: 875)
        let size = CGSize(width: OsdPlacement.width, height: 60)
        let frame = OsdPlacement.frame(screenFrame: screen, visibleFrame: visible, size: size)
        expect(frame == CGRect(x: 1128, y: 805, width: 300, height: 60),
               "on a 1440x900 screen the indicator sits top right below the menu bar, got \(frame)")
    }

    private static func placementWithANonZeroOrigin() {
        let screen = CGRect(x: -1440, y: 100, width: 1440, height: 900)
        let visible = CGRect(x: -1440, y: 100, width: 1440, height: 875)
        let size = CGSize(width: OsdPlacement.width, height: 60)
        let frame = OsdPlacement.frame(screenFrame: screen, visibleFrame: visible, size: size)
        expect(frame == CGRect(x: -312, y: 905, width: 300, height: 60),
               "a screen at (-1440, 100) sits top right of its own visible frame, got \(frame)")
    }

    private static func placementIsTopCenterWhenFullScreen() {
        let screen = CGRect(x: 0, y: 0, width: 1440, height: 900)
        let size = CGSize(width: OsdPlacement.width, height: 60)
        let frame = OsdPlacement.frame(screenFrame: screen, visibleFrame: screen, size: size)
        expect(frame == CGRect(x: 570, y: 830, width: 300, height: 60),
               "a full-screen display centers the indicator at the top, got \(frame)")
    }

    private static func placementOnA2560x1440Screen() {
        let screen = CGRect(x: 0, y: 0, width: 2560, height: 1440)
        let visible = CGRect(x: 0, y: 0, width: 2560, height: 1415)
        let size = CGSize(width: OsdPlacement.width, height: 60)
        let frame = OsdPlacement.frame(screenFrame: screen, visibleFrame: visible, size: size)
        expect(frame == CGRect(x: 2248, y: 1345, width: 300, height: 60),
               "on a 2560x1440 screen the indicator sits top right below the menu bar, got \(frame)")
    }

    private static func fullScreenDetection() {
        let screen = CGRect(x: 0, y: 0, width: 1440, height: 900)
        expect(OsdPlacement.isFullScreen(screenFrame: screen, visibleFrame: screen),
               "a visible frame equal to the screen is full screen")
        expect(!OsdPlacement.isFullScreen(screenFrame: screen,
                                          visibleFrame: CGRect(x: 0, y: 0, width: 1440, height: 875)),
               "a visible frame 25 pt short of the top is not full screen")
    }

    // MARK: - Model

    private static func firstShowReportsOnShowOnce() {
        let h = makeHarness()
        h.model.show(content())
        expect(h.recorder.shown.count == 1 && h.recorder.updated.isEmpty,
               "the first show reports onShow once and no onUpdate")
        expect(h.model.isVisible, "the model is visible after the first show")
    }

    private static func laterShowReportsOnUpdate() {
        let h = makeHarness()
        h.model.show(content(value: 50))
        h.model.show(content(value: 60))
        expect(h.recorder.shown.count == 1, "a second show does not report onShow again")
        expect(h.recorder.updated.count == 1 && h.recorder.updated[0].value == 60,
               "a second show reports onUpdate with its content")
    }

    private static func showCancelsAndRearmsBothTimers() {
        let h = makeHarness()
        h.model.show(content())
        h.model.show(content(value: 60))
        expect(h.timers.armed.count == 4, "two shows arm four timers in total")
        expect(h.timers.live.count == 2, "exactly two timers are live after two shows")
        expect(liveCount(h.timers, delay: OsdModel.hideDelay) == 1, "exactly one hide timer is live")
        expect(liveCount(h.timers, delay: OsdModel.announceDelay) == 1, "exactly one announce timer is live")
    }

    private static func firingTheHideTimerHidesAndClearsBothTimers() {
        let h = makeHarness()
        h.model.show(content())
        fireLive(h.timers, delay: OsdModel.hideDelay)
        expect(h.recorder.hidden == 1, "the hide timer calls onHide once")
        expect(!h.model.isVisible && h.model.content == nil, "the model is hidden after the hide timer")
        expect(!h.model.hasPendingTimers, "no timer is pending after the hide timer")
        expect(h.timers.live.isEmpty, "the announce timer is cancelled by the hide")
    }

    private static func unchangedValueDoesNothing() {
        let h = makeHarness()
        h.model.show(content(value: 50))
        let armedBefore = h.timers.armed.count
        h.model.update(value: 50)
        expect(h.recorder.updated.isEmpty, "an unchanged value does not report onUpdate")
        expect(h.timers.armed.count == armedBefore, "an unchanged value arms no timer")
    }

    private static func changedValueRearmsBothTimers() {
        let h = makeHarness()
        h.model.show(content(value: 50))
        let hideTimers = h.timers.armed.filter { $0.delay == OsdModel.hideDelay }
        let announceTimers = h.timers.armed.filter { $0.delay == OsdModel.announceDelay }
        expect(hideTimers.count == 1 && announceTimers.count == 1, "show armed one hide and one announce timer")

        h.model.update(value: 60)
        expect(h.recorder.updated.count == 1 && h.recorder.updated[0].value == 60,
               "a new value reports onUpdate with the new value")
        expect(h.model.content?.value == 60, "a new value is stored")
        expect(h.timers.armed.count == 4, "a new value arms exactly one hide and one announce timer")
        expect(h.timers.armed[2].delay == OsdModel.hideDelay, "the first new timer is a hide timer")
        expect(h.timers.armed[3].delay == OsdModel.announceDelay, "the second new timer is an announce timer")
        expect(!hideTimers[0].isLive, "the previous hide timer is cancelled by a new value")
        expect(!announceTimers[0].isLive, "the previous announce timer is cancelled by a new value")
        expect(liveCount(h.timers, delay: OsdModel.hideDelay) == 1, "exactly one hide timer is live")
        expect(liveCount(h.timers, delay: OsdModel.announceDelay) == 1, "exactly one announce timer is live")
    }

    private static func changedValueRestartsTheHideTimer() {
        let h = makeHarness()
        h.model.show(content(value: 50))
        h.timers.advance(by: 1.4)
        h.model.update(value: 60)
        h.timers.advance(by: 0.2)
        expect(h.model.isVisible && h.recorder.hidden == 0,
               "a change at 1.4 s keeps the indicator visible at 1.6 s")
        h.timers.advance(by: 1.4)
        expect(!h.model.isVisible && h.recorder.hidden == 1,
               "the indicator hides 1.5 s after the last change")
    }

    private static func updateWhileHiddenDoesNothing() {
        let h = makeHarness()
        h.model.update(value: 60)
        expect(h.recorder.updated.isEmpty && h.model.content == nil,
               "an update while hidden stores and reports nothing")
        expect(h.timers.armed.isEmpty, "an update while hidden arms no timer")
    }

    private static func announceFiresWithTheLatestContent() {
        let h = makeHarness()
        h.model.show(content(value: 50))
        h.model.update(value: 70)
        h.model.update(value: 80)
        fireLive(h.timers, delay: OsdModel.announceDelay)
        expect(h.recorder.announced.count == 1, "the announce timer calls onAnnounce once")
        expect(h.recorder.announced.first?.value == 80, "onAnnounce gets the latest content")
        expect(h.model.isVisible, "the announce does not hide the indicator")
        expect(liveCount(h.timers, delay: OsdModel.announceDelay) == 0, "the fired announce timer is no longer live")
        expect(liveCount(h.timers, delay: OsdModel.hideDelay) == 1, "the hide timer is still live after an announce")
    }

    private static func hideCancelsEverythingAndLateFiresDoNothing() {
        let h = makeHarness()
        h.model.show(content(value: 50))
        h.model.hide()
        expect(h.timers.live.isEmpty, "hide cancels both timers")
        expect(h.recorder.hidden == 1 && !h.model.isVisible, "hide reports onHide and hides the model")
        for index in h.timers.armed.indices {
            h.timers.fire(index)
        }
        expect(h.recorder.hidden == 1, "a late fire of a cancelled timer does not report onHide again")
        expect(h.recorder.announced.isEmpty, "a late fire of a cancelled timer does not announce")
        expect(!h.model.isVisible && !h.model.hasPendingTimers, "a late fire does not show or re-arm anything")
    }

    private static func lateFireOfAnEarlierTimerDoesNothing() {
        let h = makeHarness()
        h.model.show(content(value: 50))
        let staleHide = firstIndex(h.timers, delay: OsdModel.hideDelay)
        let staleAnnounce = firstIndex(h.timers, delay: OsdModel.announceDelay)
        h.model.show(content(value: 60))
        h.timers.fire(staleHide)
        expect(h.model.isVisible && h.recorder.hidden == 0,
               "a late fire of a replaced hide timer does not hide the new show")
        expect(liveCount(h.timers, delay: OsdModel.hideDelay) == 1, "the new hide timer is still live")

        h.model.update(value: 70)
        h.timers.fire(staleAnnounce)
        expect(h.recorder.announced.isEmpty, "a late fire of a replaced announce timer announces nothing")
    }

    private static func aHiddenModelSchedulesNothing() {
        let h = makeHarness()
        expect(!h.model.hasPendingTimers && h.timers.live.isEmpty, "a new model is hidden with no live timer")
        h.model.show(content())
        h.model.hide()
        expect(!h.model.hasPendingTimers, "a hidden model has no pending timer")
        expect(h.timers.live.isEmpty, "no timer is live after hide")
        h.model.hide()
        expect(h.recorder.hidden == 1, "hide while hidden does not report onHide again")
        expect(h.timers.armed.count == 2, "hide while hidden arms nothing")
    }

    // MARK: - Content

    private static func volumeAtZeroIsMutedAndBrightnessAtZeroIsNot() {
        expect(content(kind: .volume, value: 0).isMuted, "volume at 0 is muted")
        expect(!content(kind: .brightness, value: 0).isMuted, "brightness at 0 is not muted")
        expect(!content(kind: .volume, value: 1).isMuted, "volume above 0 is not muted")
    }

    /// Current behavior, documented and not changed: muting is decided on the raw value (`value <= 0`),
    /// while the text is rounded. OsdPanel shows `Int(value.rounded())`, so 0.3 reads "0" without being muted.
    private static func valueBetweenZeroAndHalfIsNotMutedButRoundsToZero() {
        let volume = content(kind: .volume, value: 0.3)
        expect(!volume.isMuted, "a volume of 0.3 is not muted, because muting is value <= 0")
        expect(Int(volume.value.rounded()) == 0, "a volume of 0.3 is shown as 0")
        expect(OsdAnnouncement.key(for: volume) == "osd.announce.volume",
               "a volume of 0.3 is announced with the volume key, not the muted one")
        let brightness = content(kind: .brightness, value: 0.3)
        expect(!brightness.isMuted && Int(brightness.value.rounded()) == 0,
               "a brightness of 0.3 is not muted and is shown as 0")
    }

    /// Current behavior, documented and not changed. NaN is not claimed anywhere in the macOS
    /// code, so these assert what the comparisons give: `NaN <= 0` is false, and `NaN != NaN` is true.
    private static func nanValuesAreNotMutedAndAlwaysCountAsChanged() {
        expect(!content(kind: .volume, value: .nan).isMuted, "a volume of NaN is not muted, because NaN <= 0 is false")
        expect(!content(kind: .brightness, value: .nan).isMuted, "a brightness of NaN is not muted")
        expect(OsdAnnouncement.key(for: content(kind: .volume, value: .nan)) == "osd.announce.volume",
               "a volume of NaN is announced with the volume key")

        // The clamp does not catch NaN (both comparisons are false), so every segment fraction is NaN.
        let fill = OsdSegments.fill(percent: .nan, muted: false)
        expect(fill.count == OsdSegments.count && fill.allSatisfy { $0.isNaN },
               "a NaN percent gives NaN segment fractions")

        let h = makeHarness()
        h.model.show(content(value: 50))
        h.model.update(value: .nan)
        expect(h.recorder.updated.count == 1 && h.recorder.updated[0].value.isNaN,
               "a NaN update replaces the value and reports onUpdate")
        h.model.update(value: .nan)
        expect(h.recorder.updated.count == 2,
               "NaN never compares equal to the stored value, so a second NaN update also counts as a change")
    }

    private static func featureFromTheHandledKey() {
        expect(OsdFeature.from(isMute: true, isBrightness: false) == .mute, "a mute key is mute")
        expect(OsdFeature.from(isMute: true, isBrightness: true) == .mute, "a mute key is mute whatever the feature says")
        expect(OsdFeature.from(isMute: false, isBrightness: true) == .brightness, "a brightness key is brightness")
        expect(OsdFeature.from(isMute: false, isBrightness: false) == .volume, "a volume key is volume")
    }

    // MARK: - Announcement

    private static func announcementKeyChoosesMutedVolumeAndBrightness() {
        expect(OsdAnnouncement.key(for: content(kind: .volume, value: 50)) == "osd.announce.volume",
               "a volume above zero uses the volume key")
        expect(OsdAnnouncement.key(for: content(kind: .volume, value: 0)) == "osd.announce.muted",
               "a volume at zero uses the muted key")
        expect(OsdAnnouncement.key(for: content(kind: .brightness, value: 50)) == "osd.announce.brightness",
               "a brightness uses the brightness key")
        expect(OsdAnnouncement.key(for: content(kind: .brightness, value: 0)) == "osd.announce.brightness",
               "a brightness at zero is not muted and uses the brightness key")
    }

    private static func announcementTextFillsTheNameAndTheValue() {
        expect(OsdAnnouncement.text(format: "Brightness of {0}: {1}%", monitorName: "Dell U2723QE", value: "41")
                   == "Brightness of Dell U2723QE: 41%",
               "the brightness format is filled with the name and the value")
        expect(OsdAnnouncement.text(format: "Volume of {0}: muted", monitorName: "Dell", value: "0")
                   == "Volume of Dell: muted",
               "the muted format is filled with the name")
        expect(OsdAnnouncement.text(format: "Muted", monitorName: "Dell", value: "0") == "Muted",
               "a format without placeholders is returned as it is")
    }

    private static func announcementTextKeepsPlaceholdersInTheNameLiteral() {
        // A monitor name that contains a placeholder is not filled again.
        expect(OsdAnnouncement.text(format: "Volume of {0}: {1}%", monitorName: "Panel {1}", value: "30")
                   == "Volume of Panel {1}: 30%",
               "a name that contains {1} stays literal")
        expect(OsdAnnouncement.text(format: "Volume of {0}: {1}%", monitorName: "Panel {0}", value: "30")
                   == "Volume of Panel {0}: 30%",
               "a name that contains {0} stays literal")
        // A substituted value is not scanned for placeholders either.
        expect(OsdAnnouncement.text(format: "{1} of {0}", monitorName: "X", value: "{0}") == "{0} of X",
               "a value that contains {0} stays literal")
        expect(OsdAnnouncement.text(format: "a{b", monitorName: "X", value: "1") == "a{b",
               "an unmatched brace is kept as it is")
    }
}

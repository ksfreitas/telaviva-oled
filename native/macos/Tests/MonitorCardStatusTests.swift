import Foundation

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else {
        FileHandle.standardError.write(Data("MonitorCardStatusTests: \(message)\n".utf8))
        exit(1)
    }
}

@main
private struct MonitorCardStatusTests {
    static func main() {
        identityComesFirst()
        asleepComesBeforeControlReasons()
        unsupportedWhenNeitherControlIsSupported()
        failedControlIsUnavailable()
        settlingStatusesAreNotFailures()
        missingFieldsCountAsStableAndReady()
        healthyMonitorHasNoStatus()
        followCaptionsFollowTheWindowsRules()
        subtitleGivesFollowCaptionsTheirPlace()
        print("Monitor card status tests passed")
    }

    /// A healthy, awake monitor with both controls supported and ready; each test changes only what it checks.
    private static func key(identity: String? = "stable", state: String? = "awake",
                            brightnessSupported: Bool = true, brightnessStatus: String? = "ready",
                            volumeSupported: Bool = true, volumeStatus: String? = "ready") -> String? {
        MonitorCardStatus.key(identityStatus: identity, displayState: state,
                              brightnessSupported: brightnessSupported, brightnessStatus: brightnessStatus,
                              volumeSupported: volumeSupported, volumeStatus: volumeStatus)
    }

    private static func identityComesFirst() {
        expect(key(identity: "ambiguous", state: "asleep") == "flyout.status.ambiguous",
               "an ambiguous identity wins over asleep")
        expect(key(identity: "ambiguous", brightnessSupported: false, volumeSupported: false) == "flyout.status.ambiguous",
               "an ambiguous identity wins over unsupported")
        expect(key(identity: "unstable", volumeStatus: "failed") == "flyout.status.ambiguous",
               "an unstable identity wins over unavailable")
    }

    private static func asleepComesBeforeControlReasons() {
        expect(key(state: "asleep") == "flyout.status.asleep",
               "an asleep display shows asleep")
        expect(key(state: "asleep", brightnessSupported: false, volumeSupported: false) == "flyout.status.asleep",
               "asleep wins over unsupported")
        expect(key(state: "asleep", brightnessStatus: "failed") == "flyout.status.asleep",
               "asleep wins over unavailable")
    }

    private static func unsupportedWhenNeitherControlIsSupported() {
        expect(key(brightnessSupported: false, volumeSupported: false) == "flyout.status.unsupported",
               "no supported control shows controls not supported")
        expect(key(brightnessSupported: false, brightnessStatus: "failed", volumeSupported: false) == "flyout.status.unsupported",
               "an unsupported control is never a failure")
    }

    private static func failedControlIsUnavailable() {
        expect(key(brightnessStatus: "failed") == "flyout.status.unavailable",
               "a failed brightness shows not responding")
        expect(key(volumeStatus: "failed") == "flyout.status.unavailable",
               "a failed volume shows not responding")
        expect(key(brightnessSupported: false, volumeStatus: "failed") == "flyout.status.unavailable",
               "a failed volume counts when brightness is unsupported")
    }

    private static func settlingStatusesAreNotFailures() {
        for status in ["ready", "pending", "verifying_ownership", "read_required"] {
            expect(key(brightnessStatus: status, volumeStatus: status) == nil,
                   "\(status) is still settling, not a failure")
        }
    }

    private static func missingFieldsCountAsStableAndReady() {
        expect(key(identity: nil, state: nil, brightnessStatus: nil, volumeStatus: nil) == nil,
               "a nil identity and nil statuses count as stable and ready")
    }

    private static func healthyMonitorHasNoStatus() {
        expect(key() == nil, "a healthy monitor has no status line")
    }

    /// Each row of the Windows followSubtitleKey: the follow state pair and the caption it gives, or none.
    private static func followCaptionsFollowTheWindowsRules() {
        let rows: [(String, String, String?)] = [
            ("laptop", "following", "popup.followsBuiltIn"),
            ("laptop", "fallback", "flyout.sensorFallbackLaptop"),
            ("none", "fallback", "flyout.sensorFallbackManual"),
            ("sensor", "fallback", "flyout.sensorFallbackManual"),
            ("none", "held", "flyout.sensorHeld"),
            ("sensor", "held", "flyout.sensorHeld"),
            ("none", "waiting", "flyout.sensorWaiting"),
            ("sensor", "following", "flyout.followsSensor"),
            ("sensor", "calibrating", nil),
            ("none", "following", nil),
            ("none", "off", nil),
            ("none", "not_configured", nil),
        ]
        for (followActive, sensorFollow, expected) in rows {
            expect(MonitorCardStatus.followKey(followActive: followActive, sensorFollow: sensorFollow) == expected,
                   "follow \(followActive)/\(sensorFollow) gives \(String(describing: expected))")
        }
    }

    /// The card subtitle: the MacBook screen's follow caption wins, while an error status keeps priority over the sensor captions.
    private static func subtitleGivesFollowCaptionsTheirPlace() {
        expect(MonitorCardStatus.subtitleKey(followActive: "laptop", sensorFollow: "following",
                                             statusKey: "flyout.status.unavailable") == "popup.followsBuiltIn",
               "a card the MacBook screen follows shows its follow caption even when not ready")
        expect(MonitorCardStatus.subtitleKey(followActive: "sensor", sensorFollow: "following",
                                             statusKey: "flyout.status.unavailable") == "flyout.status.unavailable",
               "an error status keeps priority over the sensor caption")
        expect(MonitorCardStatus.subtitleKey(followActive: "none", sensorFollow: "fallback",
                                             statusKey: "flyout.status.unsupported") == "flyout.status.unsupported",
               "an unsupported control keeps priority over the manual fallback caption")
        expect(MonitorCardStatus.subtitleKey(followActive: "sensor", sensorFollow: "following", statusKey: nil)
               == "flyout.followsSensor",
               "a ready sensor-driven card says it follows a sensor")
        expect(MonitorCardStatus.subtitleKey(followActive: "none", sensorFollow: "held", statusKey: nil)
               == "flyout.sensorHeld",
               "a ready card held at a manual level says so")
        expect(MonitorCardStatus.subtitleKey(followActive: "laptop", sensorFollow: "fallback", statusKey: "flyout.status.asleep")
               == "flyout.sensorFallbackLaptop",
               "a MacBook-followed card in fallback names the MacBook screen, even when asleep")
        expect(MonitorCardStatus.subtitleKey(followActive: "none", sensorFollow: "off", statusKey: nil) == nil,
               "a ready card with no follow caption shows none")
        expect(MonitorCardStatus.subtitleKey(followActive: "none", sensorFollow: "off", statusKey: "flyout.status.asleep")
               == "flyout.status.asleep",
               "a status shows on a card with no follow caption")
    }
}

/// The status line under a monitor's name in the popup, as a localization key, or nil when the card needs none.
/// The first reason that applies wins, in this order, to match the Windows card.
enum MonitorCardStatus {
    /// Control statuses that are still settling: a supported control in one of them has not failed.
    private static let settlingStatuses: Set<String> = ["ready", "pending", "verifying_ownership", "read_required"]

    /// Takes plain values rather than `CoreMonitor`, so the tests compile this file alone. A nil identity status counts as
    /// stable and a nil control status as ready, so older snapshots without these fields show no reason.
    static func key(identityStatus: String?, displayState: String?,
                    brightnessSupported: Bool, brightnessStatus: String?,
                    volumeSupported: Bool, volumeStatus: String?) -> String? {
        if (identityStatus ?? "stable") != "stable" { return "flyout.status.ambiguous" }
        if displayState == "asleep" { return "flyout.status.asleep" }
        if !brightnessSupported && !volumeSupported { return "flyout.status.unsupported" }
        if hasFailed(supported: brightnessSupported, status: brightnessStatus) ||
            hasFailed(supported: volumeSupported, status: volumeStatus) {
            return "flyout.status.unavailable"
        }
        return nil
    }

    private static func hasFailed(supported: Bool, status: String?) -> Bool {
        supported && !settlingStatuses.contains(status ?? "ready")
    }

    /// The caption that says how the MacBook screen or a sensor sets the brightness, as a localization key, or nil when
    /// neither does. The same rules as the Windows card. A fallback names what takes over: the MacBook screen when the card
    /// is followed by it, otherwise manual control.
    static func followKey(followActive: String, sensorFollow: String) -> String? {
        if sensorFollow == "fallback" {
            return followActive == "laptop" ? "flyout.sensorFallbackLaptop" : "flyout.sensorFallbackManual"
        }
        if followActive == "laptop" { return "popup.followsBuiltIn" }
        if sensorFollow == "held" { return "flyout.sensorHeld" }
        if sensorFollow == "waiting" { return "flyout.sensorWaiting" }
        if followActive == "sensor" && sensorFollow == "following" { return "flyout.followsSensor" }
        return nil
    }

    /// The caption under a monitor's name: its follow caption, or else its status key. A card that the MacBook screen follows
    /// shows the follow caption even when its status is not ready. Otherwise a status that is not ready keeps priority over
    /// the sensor captions, and a ready card without a follow caption shows none.
    static func subtitleKey(followActive: String, sensorFollow: String, statusKey: String?) -> String? {
        if let follow = followKey(followActive: followActive, sensorFollow: sensorFollow),
           followActive == "laptop" || statusKey == nil {
            return follow
        }
        return statusKey
    }
}

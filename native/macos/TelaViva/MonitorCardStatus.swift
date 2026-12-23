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
}

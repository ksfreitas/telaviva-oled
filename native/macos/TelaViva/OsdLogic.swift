import Foundation
import CoreGraphics

// Pure logic for the macOS on-screen indicator. It has no UI dependencies, so it compiles and
// tests on its own. The window that draws the indicator is a separate file.

/// What started a brightness or volume change.
enum OsdOrigin: CaseIterable {
    case key
    case popup
    case follow
    case adaptive
    case protection
}

/// The features whose changes the indicator can show.
enum OsdFeature: CaseIterable {
    case brightness
    case volume
    case mute

    /// Maps a handled hardware key to the feature the indicator shows. A mute key is always `.mute`,
    /// whatever the key's feature says; any other key is brightness or volume.
    static func from(isMute: Bool, isBrightness: Bool) -> OsdFeature {
        if isMute {
            return .mute
        }
        return isBrightness ? .brightness : .volume
    }
}

/// The kind of value the indicator shows.
enum OsdKind: Equatable {
    case brightness
    case volume
}

/// Decides whether a change shows the indicator.
enum OsdTriggerPolicy {
    /// True only for a hardware key press on an external display whose matching switch is on.
    /// Mute uses the volume switch.
    static func shouldShow(origin: OsdOrigin, feature: OsdFeature, displayIsExternal: Bool,
                           brightnessEnabled: Bool, volumeEnabled: Bool) -> Bool {
        guard origin == .key, displayIsExternal else { return false }
        switch feature {
        case .brightness:
            return brightnessEnabled
        case .volume, .mute:
            return volumeEnabled
        }
    }
}

/// Turns a percent value into the fill of the segmented bar.
enum OsdSegments {
    static let count = 16

    /// One fill fraction per segment, each in 0...1. The percent is clamped to 0...100, and a muted
    /// value gives all zeros. Segment i is clamp(percent / 100 * count - i, 0, 1).
    static func fill(percent: Double, muted: Bool, count: Int = OsdSegments.count) -> [Double] {
        guard count > 0 else { return [] }
        if muted {
            return Array(repeating: 0, count: count)
        }
        let clamped = min(max(percent, 0), 100)
        let filled = clamped / 100 * Double(count)
        return (0..<count).map { index in
            min(max(filled - Double(index), 0), 1)
        }
    }
}

/// Builds the VoiceOver announcement text for the indicator.
enum OsdAnnouncement {
    /// The localization key for `content`: muted for a volume at zero, else the key of its kind.
    static func key(for content: OsdContent) -> String {
        if content.isMuted {
            return "osd.announce.muted"
        }
        return content.kind == .brightness ? "osd.announce.brightness" : "osd.announce.volume"
    }

    /// Fills `{0}` with the monitor name and `{1}` with the value in one pass over `format`. A substituted
    /// value is appended as it is and never scanned again, so a monitor name that contains `{1}` stays literal.
    static func text(format: String, monitorName: String, value: String) -> String {
        var result = ""
        var index = format.startIndex
        while index < format.endIndex {
            let rest = format[index...]
            if rest.hasPrefix("{0}") {
                result += monitorName
                index = format.index(index, offsetBy: 3)
            } else if rest.hasPrefix("{1}") {
                result += value
                index = format.index(index, offsetBy: 3)
            } else {
                result.append(format[index])
                index = format.index(after: index)
            }
        }
        return result
    }
}

/// Chooses the value the indicator shows.
enum OsdValueResolver {
    /// A draft value wins unless its write failed. Otherwise the confirmed value is used.
    /// Returns nil when nothing is known.
    static func value(draft: Double?, draftFailed: Bool, confirmed: Double?) -> Double? {
        if !draftFailed, let draft {
            return draft
        }
        return confirmed
    }
}

/// Chooses the display the indicator goes to.
enum OsdScreenPicker {
    /// The display of the change if it is still connected, else the main display, else nil.
    static func pick(displayID: UInt32?, available: [UInt32], main: UInt32?) -> UInt32? {
        if let displayID, available.contains(displayID) {
            return displayID
        }
        return main
    }
}

/// Where the indicator window sits, in Cocoa screen coordinates (y grows upward).
enum OsdPlacement {
    static let width: CGFloat = 300
    static let topInset: CGFloat = 10
    static let sideInset: CGFloat = 12

    /// True when the visible frame reaches the top of the screen, so there is no menu bar inset.
    static func isFullScreen(screenFrame: CGRect, visibleFrame: CGRect) -> Bool {
        screenFrame.maxY - visibleFrame.maxY < 1
    }

    /// Top right of the visible area, or top center of the screen when it is full screen.
    static func frame(screenFrame: CGRect, visibleFrame: CGRect, size: CGSize) -> CGRect {
        let fullScreen = isFullScreen(screenFrame: screenFrame, visibleFrame: visibleFrame)
        let x = fullScreen
            ? screenFrame.midX - size.width / 2
            : visibleFrame.maxX - sideInset - size.width
        let y = (fullScreen ? screenFrame.maxY : visibleFrame.maxY) - topInset - size.height
        return CGRect(x: x, y: y, width: size.width, height: size.height)
    }
}

/// What the indicator shows: the monitor that changed, the kind of value, and the value.
struct OsdContent: Equatable {
    var monitorID: String
    var monitorName: String
    var kind: OsdKind
    var value: Double            // percent 0...100
    var displayID: UInt32?
    /// Volume at zero is muted. Brightness at zero is not.
    var isMuted: Bool { kind == .volume && value <= 0 }
}

/// Runs `action` once after `delay` seconds and returns a closure that cancels it.
typealias OsdSchedule = (TimeInterval, @escaping () -> Void) -> (() -> Void)

/// One armed timer. Its action runs only while the timer is still live, so a timer that was
/// cancelled, or replaced by a later arm, does nothing even when the scheduler fires it late.
private final class OsdArmedTimer {
    private(set) var isLive = true
    private var cancelScheduled: (() -> Void)?

    init(delay: TimeInterval, schedule: OsdSchedule, action: @escaping () -> Void) {
        cancelScheduled = schedule(delay) { [weak self] in
            guard let self, self.isLive else { return }
            self.isLive = false
            self.cancelScheduled = nil
            action()
        }
    }

    func cancel() {
        guard isLive else { return }
        isLive = false
        cancelScheduled?()
        cancelScheduled = nil
    }
}

/// The state of the indicator: what it shows, and when it hides or announces.
final class OsdModel {
    /// The indicator hides this long after the last show.
    static let hideDelay: TimeInterval = 1.5
    /// The announce callback fires once the content has stayed the same for this long.
    static let announceDelay: TimeInterval = 0.4

    var onShow: ((OsdContent) -> Void)?
    var onUpdate: ((OsdContent) -> Void)?
    var onHide: (() -> Void)?
    var onAnnounce: ((OsdContent) -> Void)?

    /// What the indicator shows, or nil while it is hidden.
    private(set) var content: OsdContent?

    private let schedule: OsdSchedule
    private var hideTimer: OsdArmedTimer?
    private var announceTimer: OsdArmedTimer?

    init(schedule: @escaping OsdSchedule) {
        self.schedule = schedule
    }

    var isVisible: Bool {
        content != nil
    }

    /// True while the hide or the announce timer is armed.
    var hasPendingTimers: Bool {
        hideTimer != nil || announceTimer != nil
    }

    /// Shows the indicator. The first show while hidden reports onShow, and a show while visible
    /// reports onUpdate. Both timers are cancelled and armed again.
    func show(_ content: OsdContent) {
        let wasVisible = isVisible
        self.content = content
        cancelTimers()
        armHideTimer()
        armAnnounceTimer()
        if wasVisible {
            onUpdate?(content)
        } else {
            onShow?(content)
        }
    }

    /// Changes the shown value. Ignored while hidden or when the value is unchanged. Otherwise the
    /// content is stored, both the hide and the announce timers are cancelled and armed again (so the
    /// indicator fades out 1.5 s after the last change), and onUpdate runs.
    func update(value: Double) {
        guard var next = content, next.value != value else { return }
        next.value = value
        content = next
        hideTimer?.cancel()
        armHideTimer()
        announceTimer?.cancel()
        armAnnounceTimer()
        onUpdate?(next)
    }

    /// Hides the indicator and cancels both timers. Reports onHide if it was visible.
    func hide() {
        cancelTimers()
        guard content != nil else { return }
        content = nil
        onHide?()
    }

    private func armHideTimer() {
        hideTimer = OsdArmedTimer(delay: OsdModel.hideDelay, schedule: schedule) { [weak self] in
            self?.hideTimerFired()
        }
    }

    private func armAnnounceTimer() {
        announceTimer = OsdArmedTimer(delay: OsdModel.announceDelay, schedule: schedule) { [weak self] in
            self?.announceTimerFired()
        }
    }

    private func cancelTimers() {
        hideTimer?.cancel()
        hideTimer = nil
        announceTimer?.cancel()
        announceTimer = nil
    }

    private func hideTimerFired() {
        hideTimer = nil
        hide()
    }

    private func announceTimerFired() {
        announceTimer = nil
        guard let content else { return }
        onAnnounce?(content)
    }
}

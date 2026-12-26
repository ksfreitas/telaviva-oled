import Foundation

/// Pure conversions for the face-confidence setting, with no UI dependency so the tests can compile them alone.
enum FaceConfidence {
    static let minimumPercent: Double = 30
    static let maximumPercent: Double = 90
    static let stepPercent: Double = 5
    static let defaultPercent: Double = 50

    static var range: ClosedRange<Double> { minimumPercent...maximumPercent }

    /// The detector's minimum for a percentage; 50 gives exactly 0.5.
    static func fraction(percent: Double) -> Float {
        Float(percent / 100)
    }

    /// The detector's minimum for a setting that may be absent. A nil setting uses the default, the value the core
    /// emits when no percentage is stored.
    static func minimum(percent: Double?) -> Float {
        fraction(percent: percent ?? defaultPercent)
    }

    /// The confidence to attach to a presence observation. Only present and absent carry it, the only statuses
    /// the core accepts it with; any other status, or a missing reading, sends none.
    static func observationConfidence(status: String, confidence: Float?) -> Float? {
        guard status == "present" || status == "absent" else { return nil }
        return confidence
    }

    /// Whole percentage shown in Settings, rounded down; nil when there is no reading.
    static func readingPercent(_ confidence: Double?) -> Int? {
        guard let value = confidence, value.isFinite else { return nil }
        // A whole percentage that went through Float can land just below itself (0.65 is 0.6499999...),
        // so the small offset keeps it on its whole number.
        return Int(floor(value * 100 + 0.001))
    }
}

/// The value the slider shows: loaded from the stored setting, then owned by the user, so a late snapshot never moves the thumb.
struct FaceConfidenceDraft {
    private(set) var percent: Double = FaceConfidence.defaultPercent

    mutating func load(_ stored: Double?) {
        percent = stored ?? FaceConfidence.defaultPercent
    }

    /// True when the choice differs from the last value shown or sent, so it must be written.
    mutating func choose(_ value: Double) -> Bool {
        guard value != percent else { return false }
        percent = value
        return true
    }
}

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

    /// Whole percentage shown in Settings, rounded down; nil when there is no reading.
    static func readingPercent(_ confidence: Double?) -> Int? {
        guard let value = confidence else { return nil }
        // A whole percentage that went through Float can land just below itself (0.65 is 0.6499999...),
        // so the small offset keeps it on its whole number.
        return Int(floor(value * 100 + 0.001))
    }
}

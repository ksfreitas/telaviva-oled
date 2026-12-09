import CoreGraphics

/// Pure geometry and stepping for `CapsuleSlider`, kept free of SwiftUI so the tests can cover it.
enum CapsuleSliderMath {
    /// The value under the pointer at `x` on a track `width` points wide whose end circles are `thumb` points across.
    /// The usable track runs from the center of the left circle to the center of the right one, and positions outside it clamp to the range.
    /// A track no wider than the thumb has no room to move and returns the lower bound.
    static func value(forX x: CGFloat, width: CGFloat, thumb: CGFloat, range: ClosedRange<Double>) -> Double {
        guard width > thumb else { return range.lowerBound }
        let start = thumb / 2
        let span = width - thumb
        let fraction = min(max(Double((x - start) / span), 0), 1)
        return range.lowerBound + fraction * (range.upperBound - range.lowerBound)
    }

    /// The share of the range that `value` covers, from 0 to 1. A degenerate range fills nothing.
    static func fillFraction(value: Double, range: ClosedRange<Double>) -> Double {
        let span = range.upperBound - range.lowerBound
        guard span > 0 else { return 0 }
        return min(max((value - range.lowerBound) / span, 0), 1)
    }

    /// The width of the fill on a track `width` points wide, `fraction` of the way along the usable track.
    /// The fill always covers the end circle, `thumb` points across, and never extends past the track; a track of no width has no fill.
    static func fillWidth(width: CGFloat, thumb: CGFloat, fraction: Double) -> CGFloat {
        guard width > 0 else { return 0 }
        return min(thumb + max(width - thumb, 0) * CGFloat(fraction), width)
    }

    /// `value` moved by `delta`, kept inside the range.
    static func stepped(_ value: Double, by delta: Double, range: ClosedRange<Double>) -> Double {
        min(max(value + delta, range.lowerBound), range.upperBound)
    }

    /// `value` moved by `delta` inside the range, or nil while `isLocked`, when the control ignores input.
    static func nudged(_ value: Double, by delta: Double, range: ClosedRange<Double>, isLocked: Bool) -> Double? {
        guard !isLocked else { return nil }
        return stepped(value, by: delta, range: range)
    }
}

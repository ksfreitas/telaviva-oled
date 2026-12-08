import Foundation
import CoreGraphics

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else {
        FileHandle.standardError.write(Data("CapsuleSliderTests: \(message)\n".utf8))
        exit(1)
    }
}

@main
private struct CapsuleSliderTests {
    static func main() {
        valueFromPositionSpansTheUsableTrack()
        valueFromPositionClampsOutsideTheTrack()
        narrowTrackReturnsLowerBound()
        fillFractionCoversTheRange()
        fillFractionOfDegenerateRangeFillsNothing()
        steppedMovesByDeltaAndClamps()
        nudgedIsIgnoredWhileLocked()
        nudgedMovesByDeltaAndClamps()
        fillWidthRunsFromTheThumbToTheTrack()
        valueAtUsableEndsMatchesCircleCenters()
        print("Capsule slider tests passed")
    }

    private static func valueFromPositionSpansTheUsableTrack() {
        // Width 200 with a 28 pt thumb: the usable track runs from x 14 to x 186.
        expect(CapsuleSliderMath.value(forX: 0, width: 200, thumb: 28, range: 0...100) == 0,
               "left edge maps to the lower bound")
        expect(CapsuleSliderMath.value(forX: 100, width: 200, thumb: 28, range: 0...100) == 50,
               "middle maps to the midpoint")
        expect(CapsuleSliderMath.value(forX: 200, width: 200, thumb: 28, range: 0...100) == 100,
               "right edge maps to the upper bound")
    }

    private static func valueFromPositionClampsOutsideTheTrack() {
        expect(CapsuleSliderMath.value(forX: -40, width: 200, thumb: 28, range: 0...100) == 0,
               "pointer left of the track clamps to the lower bound")
        expect(CapsuleSliderMath.value(forX: 260, width: 200, thumb: 28, range: 0...100) == 100,
               "pointer right of the track clamps to the upper bound")
    }

    private static func narrowTrackReturnsLowerBound() {
        expect(CapsuleSliderMath.value(forX: 120, width: 28, thumb: 28, range: 0...100) == 0,
               "track as wide as the thumb has no room and returns the lower bound")
        expect(CapsuleSliderMath.value(forX: 120, width: 10, thumb: 28, range: 0...100) == 0,
               "track narrower than the thumb returns the lower bound")
    }

    private static func fillFractionCoversTheRange() {
        expect(CapsuleSliderMath.fillFraction(value: 0, range: 0...100) == 0,
               "lower bound fills nothing")
        expect(CapsuleSliderMath.fillFraction(value: 50, range: 0...100) == 0.5,
               "midpoint fills half")
        expect(CapsuleSliderMath.fillFraction(value: 100, range: 0...100) == 1,
               "upper bound fills all")
        expect(CapsuleSliderMath.fillFraction(value: 150, range: 0...100) == 1,
               "value above the range is clamped")
    }

    private static func steppedMovesByDeltaAndClamps() {
        expect(CapsuleSliderMath.stepped(50, by: 1, range: 0...100) == 51,
               "step up moves by the delta")
        expect(CapsuleSliderMath.stepped(50, by: -1, range: 0...100) == 49,
               "step down moves by the delta")
        expect(CapsuleSliderMath.stepped(100, by: 1, range: 0...100) == 100,
               "step past the upper bound clamps")
        expect(CapsuleSliderMath.stepped(0, by: -1, range: 0...100) == 0,
               "step past the lower bound clamps")
    }

    private static func fillFractionOfDegenerateRangeFillsNothing() {
        expect(CapsuleSliderMath.fillFraction(value: 5, range: 5...5) == 0,
               "range with no span fills nothing")
    }

    private static func nudgedIsIgnoredWhileLocked() {
        expect(CapsuleSliderMath.nudged(50, by: 1, range: 0...100, isLocked: true) == nil,
               "locked control ignores a step up")
        expect(CapsuleSliderMath.nudged(50, by: -1, range: 0...100, isLocked: true) == nil,
               "locked control ignores a step down")
    }

    private static func nudgedMovesByDeltaAndClamps() {
        expect(CapsuleSliderMath.nudged(50, by: 1, range: 0...100, isLocked: false) == 51,
               "unlocked step up moves by the delta")
        expect(CapsuleSliderMath.nudged(50, by: -1, range: 0...100, isLocked: false) == 49,
               "unlocked step down moves by the delta")
        expect(CapsuleSliderMath.nudged(100, by: 1, range: 0...100, isLocked: false) == 100,
               "unlocked step past the upper bound clamps")
        expect(CapsuleSliderMath.nudged(0, by: -1, range: 0...100, isLocked: false) == 0,
               "unlocked step past the lower bound clamps")
    }

    private static func fillWidthRunsFromTheThumbToTheTrack() {
        // Width 200 with a 28 pt thumb: an empty fill still covers the thumb, a full fill covers the track.
        expect(CapsuleSliderMath.fillWidth(width: 200, thumb: 28, fraction: 0) == 28,
               "empty fill covers the end circle")
        expect(CapsuleSliderMath.fillWidth(width: 200, thumb: 28, fraction: 0.5) == 114,
               "half fill spans the thumb plus half the remaining track")
        expect(CapsuleSliderMath.fillWidth(width: 200, thumb: 28, fraction: 1) == 200,
               "full fill covers the whole track")
        expect(CapsuleSliderMath.fillWidth(width: 0, thumb: 28, fraction: 0.5) == 0,
               "track of no width has no fill")
    }

    private static func valueAtUsableEndsMatchesCircleCenters() {
        // Width 200 with a 28 pt thumb: the circle centers sit at x 14 and x 186.
        expect(CapsuleSliderMath.value(forX: 14, width: 200, thumb: 28, range: 0...100) == 0,
               "left circle center maps to the lower bound")
        expect(CapsuleSliderMath.value(forX: 186, width: 200, thumb: 28, range: 0...100) == 100,
               "right circle center maps to the upper bound")
    }
}

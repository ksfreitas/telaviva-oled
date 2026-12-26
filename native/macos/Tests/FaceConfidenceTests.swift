import Foundation

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else {
        FileHandle.standardError.write(Data("FaceConfidenceTests: \(message)\n".utf8))
        exit(1)
    }
}

@main
private struct FaceConfidenceTests {
    static func main() {
        constantsDescribeTheSettingsRange()
        fractionIsThePercentageOfOne()
        minimumFallsBackToTheDefault()
        observationConfidenceIsOnlyForPresentAndAbsent()
        readingPercentRoundsDown()
        readingPercentIsNotThrownOffByFloatRounding()
        readingPercentCoversTheEdgesAndMissingReading()
        readingPercentIgnoresNonFiniteReadings()
        draftStartsAtTheDefault()
        draftLoadsTheStoredValueOrTheDefault()
        draftWritesOnlyChangedValues()
        print("Face confidence tests passed")
    }

    private static func constantsDescribeTheSettingsRange() {
        expect(FaceConfidence.minimumPercent == 30,
               "the minimum is 30 percent")
        expect(FaceConfidence.maximumPercent == 90,
               "the maximum is 90 percent")
        expect(FaceConfidence.stepPercent == 5,
               "Settings steps by 5 percent")
        expect(FaceConfidence.defaultPercent == 50,
               "the default is 50 percent")
        expect(FaceConfidence.range.lowerBound == 30 && FaceConfidence.range.upperBound == 90,
               "the range runs from the minimum to the maximum")
    }

    private static func fractionIsThePercentageOfOne() {
        expect(FaceConfidence.fraction(percent: 50) == 0.5,
               "50 percent is exactly 0.5")
        expect(FaceConfidence.fraction(percent: 30) == Float(0.3),
               "30 percent is Float(0.3)")
        expect(FaceConfidence.fraction(percent: 90) == Float(0.9),
               "90 percent is Float(0.9)")
    }

    private static func minimumFallsBackToTheDefault() {
        expect(FaceConfidence.minimum(percent: nil) == 0.5,
               "a missing setting gives the default 0.5")
        expect(FaceConfidence.minimum(percent: 65) == Float(0.65),
               "65 percent is Float(0.65)")
    }

    private static func observationConfidenceIsOnlyForPresentAndAbsent() {
        expect(FaceConfidence.observationConfidence(status: "present", confidence: 0.7) == 0.7,
               "a present observation keeps its confidence")
        expect(FaceConfidence.observationConfidence(status: "absent", confidence: 0.3) == 0.3,
               "an absent observation keeps its confidence")
        for status in ["insufficient_light", "usable_light", "unavailable", "unknown"] {
            expect(FaceConfidence.observationConfidence(status: status, confidence: 0.7) == nil,
                   "\(status) carries no confidence")
        }
        expect(FaceConfidence.observationConfidence(status: "present", confidence: nil) == nil,
               "a present observation without a reading has no confidence")
        expect(FaceConfidence.observationConfidence(status: "absent", confidence: nil) == nil,
               "an absent observation without a reading has no confidence")
    }

    private static func readingPercentRoundsDown() {
        expect(FaceConfidence.readingPercent(0.648) == 64,
               "0.648 shows as 64 percent")
        expect(FaceConfidence.readingPercent(0.649) == 64,
               "0.649 shows as 64 percent, not rounded up")
    }

    private static func readingPercentIsNotThrownOffByFloatRounding() {
        expect(FaceConfidence.readingPercent(Double(Float(0.65))) == 65,
               "a reading that came from Float 0.65 shows as 65 percent")
    }

    private static func readingPercentCoversTheEdgesAndMissingReading() {
        expect(FaceConfidence.readingPercent(0.0) == 0,
               "a zero reading shows as 0 percent")
        expect(FaceConfidence.readingPercent(1.0) == 100,
               "a full reading shows as 100 percent")
        expect(FaceConfidence.readingPercent(nil) == nil,
               "a missing reading shows as nil")
    }

    private static func readingPercentIgnoresNonFiniteReadings() {
        expect(FaceConfidence.readingPercent(.nan) == nil,
               "a NaN reading shows as nil")
        expect(FaceConfidence.readingPercent(.infinity) == nil,
               "an infinite reading shows as nil")
    }

    private static func draftStartsAtTheDefault() {
        expect(FaceConfidenceDraft().percent == 50,
               "a new draft shows the default 50 percent")
    }

    private static func draftLoadsTheStoredValueOrTheDefault() {
        var draft = FaceConfidenceDraft()
        draft.load(nil)
        expect(draft.percent == 50,
               "a missing stored setting loads the default 50 percent")
        draft.load(65)
        expect(draft.percent == 65,
               "a stored 65 percent loads as 65 percent")
    }

    private static func draftWritesOnlyChangedValues() {
        var draft = FaceConfidenceDraft()
        expect(!draft.choose(50),
               "choosing the value already shown writes nothing")
        expect(draft.choose(55),
               "choosing 55 percent writes it")
        expect(draft.choose(50),
               "choosing 50 again after 55 writes it back, even while the snapshot still says 50")
    }
}

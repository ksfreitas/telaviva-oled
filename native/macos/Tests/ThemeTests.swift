import Foundation
import SwiftUI

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else {
        FileHandle.standardError.write(Data("ThemeTests: \(message)\n".utf8))
        exit(1)
    }
}

@main
private struct ThemeTests {
    static func main() {
        statusKindsAreDistinctAndOKIsCyan()
        popupAndCapsuleMetricsAreFixed()
        colorBuildsFromHex()
        clampKeepsValuesInsideTheRange()
        parseKeepsFallbackForNonNumericText()
        parseTrimsAndAcceptsWholeNumbers()
        parseReadsWhitespaceAndNewlinesAroundDigits()
        parseRejectsDecimalAndSignedForms()
        parseClampsOutOfRangeNumbers()
        parseClampsTheFallbackIntoTheRange()
        liveValueAcceptsOnlyInRangeWholeNumbers()
        print("Theme tests passed")
    }

    private static func statusKindsAreDistinctAndOKIsCyan() {
        let kinds: Set<StatusKind> = [.ok, .warning, .error, .neutral]
        expect(kinds.count == 4,
               "the four status kinds are distinct cases")
        // SwiftUI colors cannot be compared here, so `.ok` is checked through the hex value that `Theme.statusOK`
        // is built from.
        expect(Theme.statusOKHex == 0x5EC8F2,
               "the positive status color is the cyan dot 0x5EC8F2")
    }

    private static func popupAndCapsuleMetricsAreFixed() {
        expect(Theme.popupWidth == 344,
               "popup panel is 344 points wide")
        expect(Theme.capsuleHeight == 28,
               "capsule slider is 28 points high")
    }

    private static func colorBuildsFromHex() {
        // Only checks that the conversion builds a color without trapping; SwiftUI colors cannot be compared here.
        _ = Color(hex: 0x0A84FF)
    }

    private static func clampKeepsValuesInsideTheRange() {
        expect(StepperValue.clamp(0, range: 1...15) == 1,
               "value below the range clamps to the lower bound")
        expect(StepperValue.clamp(7, range: 1...15) == 7,
               "value inside the range is kept")
        expect(StepperValue.clamp(16, range: 1...15) == 15,
               "value above the range clamps to the upper bound")
    }

    private static func parseKeepsFallbackForNonNumericText() {
        expect(StepperValue.parse("", range: 1...15, fallback: 5) == 5,
               "empty text keeps the fallback")
        expect(StepperValue.parse("abc", range: 1...15, fallback: 5) == 5,
               "non-numeric text keeps the fallback")
        expect(StepperValue.parse("-", range: 1...15, fallback: 5) == 5,
               "a lone minus sign keeps the fallback")
        expect(StepperValue.parse("12abc", range: 1...15, fallback: 5) == 5,
               "digits followed by letters keep the fallback")
    }

    private static func parseTrimsAndAcceptsWholeNumbers() {
        expect(StepperValue.parse(" 7 ", range: 1...15, fallback: 5) == 7,
               "surrounding spaces are ignored")
        expect(StepperValue.parse("007", range: 1...15, fallback: 5) == 7,
               "leading zeros are read as the same number")
    }

    private static func parseReadsWhitespaceAndNewlinesAroundDigits() {
        expect(StepperValue.parse("   ", range: 1...15, fallback: 5) == 5,
               "whitespace-only text keeps the fallback")
        expect(StepperValue.parse("\n7\t", range: 1...15, fallback: 5) == 7,
               "a newline or tab around digits is trimmed")
    }

    private static func parseRejectsDecimalAndSignedForms() {
        expect(StepperValue.parse("7.5", range: 1...15, fallback: 5) == 5,
               "a decimal keeps the fallback")
        expect(StepperValue.parse("+5", range: 1...15, fallback: 5) == 5,
               "a plus sign keeps the fallback")
        expect(StepperValue.parse("--5", range: 1...15, fallback: 5) == 5,
               "a doubled minus sign keeps the fallback")
    }

    private static func parseClampsOutOfRangeNumbers() {
        expect(StepperValue.parse("99", range: 1...15, fallback: 5) == 15,
               "number above the range clamps to the upper bound")
        expect(StepperValue.parse("-3", range: 1...15, fallback: 5) == 1,
               "negative number clamps to the lower bound")
        expect(StepperValue.parse("99999999999999999999", range: 1...15, fallback: 5) == 15,
               "number too large for Int clamps to the upper bound")
        expect(StepperValue.parse("-99999999999999999999", range: 1...15, fallback: 5) == 1,
               "number too negative for Int clamps to the lower bound")
    }

    private static func parseClampsTheFallbackIntoTheRange() {
        // The fallback is clamped into the range as well, so a fallback of 50 for range 1...15 gives 15.
        expect(StepperValue.parse("", range: 1...15, fallback: 50) == 15,
               "empty text with a fallback above the range gives the upper bound")
    }

    private static func liveValueAcceptsOnlyInRangeWholeNumbers() {
        expect(StepperValue.liveValue("40", range: 1...100) == 40,
               "a whole number inside the range is stored as typed")
        expect(StepperValue.liveValue(" 7 ", range: 1...100) == 7,
               "surrounding spaces are ignored while typing")
        expect(StepperValue.liveValue("0", range: 1...100) == nil,
               "a number below the range waits for Return or focus loss")
        expect(StepperValue.liveValue("101", range: 1...100) == nil,
               "a number above the range waits for Return or focus loss")
        expect(StepperValue.liveValue("4a", range: 1...100) == nil,
               "digits followed by letters wait for Return or focus loss")
        expect(StepperValue.liveValue("", range: 1...100) == nil,
               "empty text waits for Return or focus loss")
        expect(StepperValue.liveValue("-3", range: 1...100) == nil,
               "a signed number waits for Return or focus loss")
    }
}

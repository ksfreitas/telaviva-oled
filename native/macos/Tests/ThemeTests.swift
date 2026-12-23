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
        decimalParseAcceptsCommaAndPoint()
        decimalParseKeepsFallbackAndClamps()
        decimalClampRoundsAndLimits()
        decimalSteppingByQuarterStaysOnTheGrid()
        decimalFormatShowsTwoDecimalsWhereNeeded()
        decimalFormatUsesTheLocaleSeparator()
        decimalLiveValueWaitsForCompleteNumbers()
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

    private static func decimalParseAcceptsCommaAndPoint() {
        expect(StepperValue.parseDecimal("1,5", range: 0.25...5, decimals: 2, fallback: 1) == 1.5,
               "a comma as the decimal separator reads as 1.5")
        expect(StepperValue.parseDecimal("1.5", range: 0.25...5, decimals: 2, fallback: 1) == 1.5,
               "a point as the decimal separator reads as 1.5")
        expect(StepperValue.parseDecimal(" 2 ", range: 0.25...5, decimals: 2, fallback: 1) == 2,
               "a whole number with surrounding spaces is accepted")
        expect(StepperValue.parseDecimal("1,256", range: 0.25...5, decimals: 2, fallback: 1) == 1.26,
               "decimals beyond the field's two places are rounded")
        expect(StepperValue.parseDecimal("1,", range: 0.25...5, decimals: 2, fallback: 1) == 1,
               "a trailing separator reads as the whole number")
    }

    private static func decimalParseKeepsFallbackAndClamps() {
        expect(StepperValue.parseDecimal("", range: 0.25...5, decimals: 2, fallback: 1.5) == 1.5,
               "empty text keeps the fallback")
        expect(StepperValue.parseDecimal("1,2,3", range: 0.25...5, decimals: 2, fallback: 1.5) == 1.5,
               "two separators keep the fallback")
        expect(StepperValue.parseDecimal("+1.5", range: 0.25...5, decimals: 2, fallback: 1.5) == 1.5,
               "a plus sign keeps the fallback")
        expect(StepperValue.parseDecimal("0,1", range: 0.25...5, decimals: 2, fallback: 1.5) == 0.25,
               "a number below the range clamps to the lower bound")
        expect(StepperValue.parseDecimal("-2", range: 0.25...5, decimals: 2, fallback: 1.5) == 0.25,
               "a negative number clamps to the lower bound")
        expect(StepperValue.parseDecimal("7.5", range: 0.25...5, decimals: 2, fallback: 1.5) == 5,
               "a number above the range clamps to the upper bound")
        expect(StepperValue.parseDecimal("abc", range: 0.25...5, decimals: 2, fallback: 50) == 5,
               "a fallback above the range is clamped into it")
    }

    private static func decimalClampRoundsAndLimits() {
        expect(StepperValue.clampDecimal(0.1, range: 0.25...5, decimals: 2) == 0.25,
               "value below the range clamps to the lower bound")
        expect(StepperValue.clampDecimal(2.5, range: 0.25...5, decimals: 2) == 2.5,
               "value inside the range is kept")
        expect(StepperValue.clampDecimal(5.3, range: 0.25...5, decimals: 2) == 5,
               "value above the range clamps to the upper bound")
        expect(StepperValue.clampDecimal(1.256, range: 0.25...5, decimals: 2) == 1.26,
               "value is rounded to the field's decimals before it is clamped")
    }

    private static func decimalSteppingByQuarterStaysOnTheGrid() {
        // SwiftUI's stepper adds the step; the stored value then goes through clampDecimal.
        expect(StepperValue.clampDecimal(1 + 0.25, range: 0.25...5, decimals: 2) == 1.25,
               "one step up from 1 gives 1.25")
        expect(StepperValue.clampDecimal(1.25 - 0.25, range: 0.25...5, decimals: 2) == 1,
               "one step down from 1.25 gives 1")
        expect(StepperValue.clampDecimal(0.25 - 0.25, range: 0.25...5, decimals: 2) == 0.25,
               "a step below the lower bound stops at 0.25")
        expect(StepperValue.clampDecimal(5 + 0.25, range: 0.25...5, decimals: 2) == 5,
               "a step above the upper bound stops at 5")
    }

    private static func decimalFormatShowsTwoDecimalsWhereNeeded() {
        let enUS = Locale(identifier: "en-US")
        expect(StepperValue.formatDecimal(1.5, decimals: 2, locale: enUS) == "1.5",
               "a half shows one decimal")
        expect(StepperValue.formatDecimal(2, decimals: 2, locale: enUS) == "2",
               "a whole number shows no decimal point")
        expect(StepperValue.formatDecimal(0.25, decimals: 2, locale: enUS) == "0.25",
               "a quarter shows both decimals")
        expect(StepperValue.formatDecimal(4.75, decimals: 2, locale: enUS) == "4.75",
               "4.75 keeps both decimals")
        expect(StepperValue.formatDecimal(1.333, decimals: 2, locale: enUS) == "1.33",
               "extra decimals are rounded to two places")
    }

    private static func decimalFormatUsesTheLocaleSeparator() {
        let ptBR = Locale(identifier: "pt-BR")
        expect(StepperValue.formatDecimal(1.5, decimals: 2, locale: ptBR) == "1,5",
               "pt-BR shows a half with a comma")
        expect(StepperValue.formatDecimal(0.25, decimals: 2, locale: ptBR) == "0,25",
               "pt-BR shows a quarter with a comma")
        expect(StepperValue.formatDecimal(2, decimals: 2, locale: ptBR) == "2",
               "pt-BR shows a whole number without a separator")
        // The pt-BR text must read back to the same number, and a point must still be accepted.
        expect(StepperValue.parseDecimal("1,5", range: 0.25...5, decimals: 2, fallback: 1) == 1.5,
               "the pt-BR text 1,5 reads back as 1.5")
        expect(StepperValue.parseDecimal("1.5", range: 0.25...5, decimals: 2, fallback: 1) == 1.5,
               "a point still reads as 1.5 for pt-BR")
        expect(StepperValue.liveDecimalValue("1,50", range: 0.25...5, decimals: 2) == 1.5,
               "a typed comma stores as 1.5 while typing")
    }

    private static func decimalLiveValueWaitsForCompleteNumbers() {
        expect(StepperValue.liveDecimalValue("1,5", range: 0.25...5, decimals: 2) == 1.5,
               "a complete decimal with a comma is stored as typed")
        expect(StepperValue.liveDecimalValue("1.50", range: 0.25...5, decimals: 2) == 1.5,
               "trailing zeros within the field's decimals are stored")
        expect(StepperValue.liveDecimalValue("1,", range: 0.25...5, decimals: 2) == nil,
               "a separator with no digit after it waits for Return or focus loss")
        expect(StepperValue.liveDecimalValue("1.255", range: 0.25...5, decimals: 2) == nil,
               "more decimals than the field shows wait for Return or focus loss")
        expect(StepperValue.liveDecimalValue("0.1", range: 0.25...5, decimals: 2) == nil,
               "a number below the range waits for Return or focus loss")
        expect(StepperValue.liveDecimalValue("", range: 0.25...5, decimals: 2) == nil,
               "empty text waits for Return or focus loss")
    }
}

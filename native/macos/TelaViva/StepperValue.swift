import Foundation

/// Pure clamp, parse and live-value rules for `StepperRow` and `DecimalStepperRow`, kept free of SwiftUI so the tests
/// can cover them.
enum StepperValue {
    /// `value` limited to `range`.
    static func clamp(_ value: Int, range: ClosedRange<Int>) -> Int {
        min(max(value, range.lowerBound), range.upperBound)
    }

    /// Reads a whole number typed in a number field. Surrounding whitespace and newlines are ignored and a leading "-" is allowed.
    /// Out-of-range numbers clamp to the nearer bound. Anything else, including empty text, keeps `fallback`, clamped to `range`.
    static func parse(_ text: String, range: ClosedRange<Int>, fallback: Int) -> Int {
        let trimmed = trimmedWhitespace(text)
        let isNegative = trimmed.hasPrefix("-")
        let digits = isNegative ? String(trimmed.dropFirst()) : trimmed
        guard isASCIIDigits(digits) else {
            return clamp(fallback, range: range)
        }
        // Digits too long for Int are out of range in the direction of their sign.
        guard let number = Int(trimmed) else {
            return isNegative ? range.lowerBound : range.upperBound
        }
        return clamp(number, range: range)
    }

    /// The number typed so far, when it can be stored while the user is still typing: a plain whole number (digits
    /// only, no sign or decimal point) inside `range`, ignoring surrounding whitespace. Anything else is nil, and the
    /// text waits for Return or focus loss. Out-of-range numbers are not clamped here.
    static func liveValue(_ text: String, range: ClosedRange<Int>) -> Int? {
        let trimmed = trimmedWhitespace(text)
        guard isASCIIDigits(trimmed), let number = Int(trimmed), range.contains(number) else {
            return nil
        }
        return number
    }

    /// `value` rounded to `decimals` places, then limited to `range`. Rounding first keeps float noise from a step
    /// out of the stored value.
    static func clampDecimal(_ value: Double, range: ClosedRange<Double>, decimals: Int) -> Double {
        let scale = pow(10, Double(decimals))
        let rounded = (value * scale).rounded() / scale
        return min(max(rounded, range.lowerBound), range.upperBound)
    }

    /// Reads a decimal typed with a comma or a point. Surrounding whitespace is ignored. Out-of-range numbers clamp to
    /// the nearer bound and extra decimals are rounded to `decimals`. Anything else keeps `fallback`, clamped to `range`.
    static func parseDecimal(_ text: String, range: ClosedRange<Double>, decimals: Int, fallback: Double) -> Double {
        guard let literal = decimalLiteral(text) else {
            return clampDecimal(fallback, range: range, decimals: decimals)
        }
        // A literal too long for Double is out of range in the direction of its sign.
        guard let number = Double(literal) else {
            return literal.hasPrefix("-") ? range.lowerBound : range.upperBound
        }
        return clampDecimal(number, range: range, decimals: decimals)
    }

    /// The decimal typed so far, when it can be stored while the user is still typing: a complete number (a separator
    /// needs a digit after it), with no more decimals than the field shows, inside `range`. Anything else is nil.
    static func liveDecimalValue(_ text: String, range: ClosedRange<Double>, decimals: Int) -> Double? {
        let typed = trimmedWhitespace(text).replacingOccurrences(of: ",", with: ".")
        guard !typed.hasSuffix("."), let literal = decimalLiteral(typed), let number = Double(literal) else {
            return nil
        }
        let fractionDigits = typed.firstIndex(of: ".").map { typed[typed.index(after: $0)...].count } ?? 0
        guard fractionDigits <= decimals, range.contains(number) else {
            return nil
        }
        return number
    }

    /// The number with up to `decimals` places and its trailing zeros dropped, written with the decimal separator of
    /// `locale`: 1.5 gives "1.5" in en-US and "1,5" in pt-BR, and 2 gives "2".
    static func formatDecimal(_ value: Double, decimals: Int, locale: Locale) -> String {
        // The C format always writes a point, so the digits are the same in every locale; only the separator changes.
        var text = String(format: "%.\(decimals)f", value)
        guard text.contains(".") else { return text }
        while text.hasSuffix("0") {
            text.removeLast()
        }
        if text.hasSuffix(".") {
            text.removeLast()
        }
        return text.replacingOccurrences(of: ".", with: locale.decimalSeparator ?? ".")
    }

    /// The text as a literal `Double` can read it, with a comma or a point as the separator: "1,5" gives "1.5", ".5"
    /// gives "0.5" and "1," gives "1". At least one digit is required; nil for anything else.
    private static func decimalLiteral(_ text: String) -> String? {
        let normalized = trimmedWhitespace(text).replacingOccurrences(of: ",", with: ".")
        let isNegative = normalized.hasPrefix("-")
        let unsigned = isNegative ? String(normalized.dropFirst()) : normalized
        let pieces = unsigned.components(separatedBy: ".")
        guard pieces.count <= 2 else { return nil }
        let whole = pieces[0]
        let fraction = pieces.count == 2 ? pieces[1] : ""
        guard whole.isEmpty || isASCIIDigits(whole), fraction.isEmpty || isASCIIDigits(fraction),
              !(whole.isEmpty && fraction.isEmpty) else {
            return nil
        }
        let sign = isNegative ? "-" : ""
        let wholePart = whole.isEmpty ? "0" : whole
        let fractionPart = fraction.isEmpty ? "" : ".\(fraction)"
        return sign + wholePart + fractionPart
    }

    /// True when the text has at least one character and every character is an ASCII digit.
    private static func isASCIIDigits(_ text: String) -> Bool {
        !text.isEmpty && text.unicodeScalars.allSatisfy { $0.value >= 0x30 && $0.value <= 0x39 }
    }

    /// The text without leading and trailing whitespace and newlines.
    private static func trimmedWhitespace(_ text: String) -> String {
        var rest = Substring(text)
        while let first = rest.first, first.isWhitespace {
            rest.removeFirst()
        }
        while let last = rest.last, last.isWhitespace {
            rest.removeLast()
        }
        return String(rest)
    }
}

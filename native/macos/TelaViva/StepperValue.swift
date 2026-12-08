import Foundation

/// Pure clamp, parse and live-value rules for `StepperRow`, kept free of SwiftUI so the tests can cover them.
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

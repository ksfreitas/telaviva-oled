import SwiftUI

/// A bounded whole number shown as a number field, a stepper and a unit, used where a slider would be too coarse.
/// The stored value is always a whole number inside `range`. A valid number inside `range` is stored as it is typed;
/// other text is parsed on Return and when the field loses focus.
struct StepperRow: View {
    let title: String
    let value: Binding<Double>
    let range: ClosedRange<Int>
    let unit: String

    /// The text in the number field, kept in step with the stored value.
    @State private var draft: String
    @FocusState private var isFieldFocused: Bool

    init(title: String, value: Binding<Double>, range: ClosedRange<Int>, unit: String) {
        self.title = title
        self.value = value
        self.range = range
        self.unit = unit
        _draft = State(initialValue: String(StepperValue.clamp(Int(value.wrappedValue.rounded()), range: range)))
    }

    /// The stored value as a whole number inside the range.
    private var current: Int {
        StepperValue.clamp(Int(value.wrappedValue.rounded()), range: range)
    }

    /// The stepper reads and writes whole numbers; the stored Double is always one of them.
    private var stepperBinding: Binding<Int> {
        Binding(
            get: { current },
            set: { value.wrappedValue = Double($0) }
        )
    }

    var body: some View {
        LabeledContent(title) {
            HStack(spacing: 6) {
                TextField("", text: $draft)
                    .textFieldStyle(.roundedBorder)
                    .font(.body.monospacedDigit())
                    .multilineTextAlignment(.trailing)
                    .frame(width: 44)
                    .focused($isFieldFocused)
                    .onSubmit { commitDraft() }
                    .accessibilityLabel(title)
                Stepper("", value: stepperBinding, in: range)
                    .labelsHidden()
                    .accessibilityLabel(title)
                    .accessibilityValue("\(current) \(unit)")
                Text(unit)
                    .foregroundStyle(.secondary)
                    .accessibilityHidden(true)
            }
        }
        .onChange(of: isFieldFocused) { _, focused in
            if !focused {
                commitDraft()
            }
        }
        .onChange(of: current) { _, next in
            draft = String(next)
        }
        .onChange(of: draft) { _, text in
            // Stores a valid in-range number as it is typed. Setting `draft` from `current` comes back here with the
            // number already stored, so nothing is written. The one exception is a stored value outside `range`, which
            // is rewritten once to its bound.
            if let live = StepperValue.liveValue(text, range: range), live != Int(value.wrappedValue.rounded()) {
                value.wrappedValue = Double(live)
            }
        }
    }

    /// Applies the typed text. Bad input restores the current value and out-of-range input is clamped.
    private func commitDraft() {
        let stored = Int(value.wrappedValue.rounded())
        let next = StepperValue.parse(draft, range: range, fallback: current)
        if next != stored {
            value.wrappedValue = Double(next)
        }
        draft = String(next)
    }
}

/// A bounded decimal number shown as a number field, a stepper and a unit, for values such as seconds in quarter steps.
/// The stored value is always a number inside `range`, rounded to `decimals` places. The field reads a comma or a point
/// as the separator and shows the number without trailing zeros, with the separator of the app's language.
struct DecimalStepperRow: View {
    let title: String
    let value: Binding<Double>
    let range: ClosedRange<Double>
    let step: Double
    let decimals: Int
    let unit: String
    /// The app's locale setting ("pt-BR", "en-US" or "auto"); it picks the separator the number is shown with.
    let locale: String

    /// The text in the number field, kept in step with the stored value.
    @State private var draft: String
    @FocusState private var isFieldFocused: Bool

    init(title: String, value: Binding<Double>, range: ClosedRange<Double>, step: Double, decimals: Int, unit: String,
         locale: String) {
        self.title = title
        self.value = value
        self.range = range
        self.step = step
        self.decimals = decimals
        self.unit = unit
        self.locale = locale
        let initial = StepperValue.clampDecimal(value.wrappedValue, range: range, decimals: decimals)
        _draft = State(initialValue: StepperValue.formatDecimal(initial, decimals: decimals,
                                                                locale: decimalFormatLocale(locale)))
    }

    /// The stored value as a number inside the range, rounded to the field's decimals.
    private var current: Double {
        StepperValue.clampDecimal(value.wrappedValue, range: range, decimals: decimals)
    }

    /// The stepper reads the clamped value and writes its result through the same clamp, so the stored Double stays on
    /// the field's grid.
    private var stepperBinding: Binding<Double> {
        Binding(
            get: { current },
            set: { value.wrappedValue = StepperValue.clampDecimal($0, range: range, decimals: decimals) }
        )
    }

    var body: some View {
        LabeledContent(title) {
            HStack(spacing: 6) {
                TextField("", text: $draft)
                    .textFieldStyle(.roundedBorder)
                    .font(.body.monospacedDigit())
                    .multilineTextAlignment(.trailing)
                    .frame(width: 44)
                    .focused($isFieldFocused)
                    .onSubmit { commitDraft() }
                    .accessibilityLabel(title)
                Stepper("", value: stepperBinding, in: range, step: step)
                    .labelsHidden()
                    .accessibilityLabel(title)
                    .accessibilityValue("\(StepperValue.formatDecimal(current, decimals: decimals, locale: decimalFormatLocale(locale))) \(unit)")
                Text(unit)
                    .foregroundStyle(.secondary)
                    .accessibilityHidden(true)
            }
        }
        .onChange(of: isFieldFocused) { _, focused in
            if !focused {
                commitDraft()
            }
        }
        .onChange(of: current) { _, next in
            // A draft that already means `next` keeps the typed spelling, such as "1,50"; any other draft is replaced.
            if StepperValue.liveDecimalValue(draft, range: range, decimals: decimals) != next {
                draft = StepperValue.formatDecimal(next, decimals: decimals, locale: decimalFormatLocale(locale))
            }
        }
        .onChange(of: draft) { _, text in
            // Stores a complete in-range number as it is typed. Setting `draft` from `current` comes back here with the
            // number already stored, so nothing is written.
            if let live = StepperValue.liveDecimalValue(text, range: range, decimals: decimals), live != value.wrappedValue {
                value.wrappedValue = live
            }
        }
    }

    /// Applies the typed text. Bad input restores the current value and out-of-range input is clamped.
    private func commitDraft() {
        let next = StepperValue.parseDecimal(draft, range: range, decimals: decimals, fallback: current)
        if next != value.wrappedValue {
            value.wrappedValue = next
        }
        draft = StepperValue.formatDecimal(next, decimals: decimals, locale: decimalFormatLocale(locale))
    }
}

/// The locale the decimal fields format with: the app's resolved language, so pt-BR shows "1,5" and en-US shows "1.5".
private func decimalFormatLocale(_ setting: String) -> Locale {
    Locale(identifier: AppText.resolvedLanguage(setting))
}

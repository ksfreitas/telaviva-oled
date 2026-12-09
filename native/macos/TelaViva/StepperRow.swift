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

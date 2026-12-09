import SwiftUI

/// The popup's brightness and volume control: a 28 pt capsule with the symbol inside its left end.
/// Dragging, the arrow keys and the VoiceOver adjustable action all move the value, reporting edits like `Slider` does.
/// While `isLocked` the control is dimmed and ignores input.
struct CapsuleSlider: View {
    let value: Binding<Double>
    let range: ClosedRange<Double>
    let symbol: String
    let isLocked: Bool
    let label: String
    let hint: String
    let onEditingChanged: (Bool) -> Void

    /// True between the first and the last move of a pointer drag.
    @State private var isDragging = false

    init(value: Binding<Double>,
         range: ClosedRange<Double> = 0...100,
         symbol: String,
         isLocked: Bool = false,
         label: String,
         hint: String,
         onEditingChanged: @escaping (Bool) -> Void = { _ in }) {
        self.value = value
        self.range = range
        self.symbol = symbol
        self.isLocked = isLocked
        self.label = label
        self.hint = hint
        self.onEditingChanged = onEditingChanged
    }

    var body: some View {
        // One read of the binding per body evaluation, since each read is a synchronous core query.
        let current = value.wrappedValue
        GeometryReader { proxy in
            let width = proxy.size.width
            let thumb = Theme.capsuleHeight
            let fraction = CapsuleSliderMath.fillFraction(value: current, range: range)
            // The fill always shows at least the circle that holds the symbol.
            let fillWidth = CapsuleSliderMath.fillWidth(width: width, thumb: thumb, fraction: fraction)
            ZStack(alignment: .leading) {
                Capsule()
                    .fill(Color.white.opacity(0.14))
                Capsule()
                    .fill(Color(white: 0.96).opacity(isLocked ? 0.55 : 1))
                    .frame(width: fillWidth)
                Image(systemName: symbol)
                    .font(.system(size: 13))
                    .foregroundStyle(Color(white: 0.1))
                    .frame(width: thumb, height: thumb)
            }
            .contentShape(Capsule())
            .gesture(
                DragGesture(minimumDistance: 0)
                    .onChanged { gesture in
                        guard !isLocked else { return }
                        beginDragIfNeeded()
                        value.wrappedValue = CapsuleSliderMath.value(
                            forX: gesture.location.x, width: width, thumb: thumb, range: range)
                    }
                    .onEnded { _ in
                        endDragIfNeeded()
                    }
            )
        }
        .frame(height: Theme.capsuleHeight)
        .opacity(isLocked ? 0.55 : 1)
        .focusable()
        .onKeyPress(.leftArrow) { nudgeFromKey(-1) }
        .onKeyPress(.downArrow) { nudgeFromKey(-1) }
        .onKeyPress(.rightArrow) { nudgeFromKey(1) }
        .onKeyPress(.upArrow) { nudgeFromKey(1) }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(label)
        .accessibilityHint(hint)
        .help(hint)
        .accessibilityValue("\(Int(current.rounded())) %")
        .accessibilityAdjustableAction { direction in
            switch direction {
            case .increment: nudge(by: 1)
            case .decrement: nudge(by: -1)
            @unknown default: break
            }
        }
    }

    /// Reports the start of a pointer drag once, however many moves follow.
    private func beginDragIfNeeded() {
        guard !isDragging else { return }
        isDragging = true
        onEditingChanged(true)
    }

    /// Reports the end of a pointer drag, if one was started.
    private func endDragIfNeeded() {
        guard isDragging else { return }
        isDragging = false
        onEditingChanged(false)
    }

    /// One discrete step from the keyboard or VoiceOver, reported like a `Slider` edit.
    /// A step during a pointer drag is ignored, so it cannot end the drag's editing early.
    private func nudge(by delta: Double) {
        guard !isDragging else { return }
        guard let next = CapsuleSliderMath.nudged(
            value.wrappedValue, by: delta, range: range, isLocked: isLocked
        ) else { return }
        onEditingChanged(true)
        value.wrappedValue = next
        onEditingChanged(false)
    }

    /// The arrow-key handler: a locked control lets the key pass on, an unlocked one takes it.
    private func nudgeFromKey(_ delta: Double) -> KeyPress.Result {
        guard !isLocked else { return .ignored }
        nudge(by: delta)
        return .handled
    }
}

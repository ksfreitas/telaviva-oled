import SwiftUI

extension Color {
    /// Creates an sRGB color from a 0xRRGGBB value, with the same conversion the sidebar tiles use.
    init(hex: UInt32) {
        self.init(red: Double((hex >> 16) & 0xFF) / 255,
                  green: Double((hex >> 8) & 0xFF) / 255,
                  blue: Double(hex & 0xFF) / 255)
    }
}

/// Design tokens shared by the popup and the Settings pages; see docs/styleguide.md.
enum Theme {
    /// Positive status (detected, granted, up to date, in use): the cyan dot.
    static let statusOKHex: UInt32 = 0x5EC8F2
    static let statusOK = Color(hex: statusOKHex)

    /// Width of the menu-bar popup panel in points.
    static let popupWidth: CGFloat = 344
    /// Corner radius of a display card in points.
    static let cardRadius: CGFloat = 14
    /// Height of the popup's capsule slider; its left circle is the same size.
    static let capsuleHeight: CGFloat = 28
    /// Diameter of the circular display icon in points.
    static let iconCircle: CGFloat = 26
    /// Side of the app icon in the popup header, in points.
    static let popupAppIcon: CGFloat = 36
}

/// The meaning of a status dot; the text next to it always says the same thing, so color is never the only signal.
enum StatusKind {
    case ok, warning, error, neutral

    /// The dot color: cyan for positive status, orange and red for problems, secondary text color otherwise.
    var color: Color {
        switch self {
        case .ok: return Theme.statusOK
        case .warning: return .orange
        case .error: return .red
        case .neutral: return .secondary
        }
    }
}

/// An 8 pt status dot. It is hidden from accessibility because the status text carries the meaning.
struct StatusDot: View {
    let kind: StatusKind

    var body: some View {
        Circle()
            .fill(kind.color)
            .frame(width: 8, height: 8)
            .accessibilityHidden(true)
    }
}

/// A status dot followed by its text, read by VoiceOver as one element.
struct StatusLabel: View {
    let kind: StatusKind
    let text: String

    init(kind: StatusKind, text: String) {
        self.kind = kind
        self.text = text
    }

    var body: some View {
        HStack(spacing: 6) {
            StatusDot(kind: kind)
            Text(text)
        }
        .accessibilityElement(children: .combine)
    }
}

import Foundation
import Combine

/// Pages of the settings window, in sidebar order.
enum SettingsTab: String, CaseIterable, Hashable {
    case general, protection, keyboard, ambient, sensors, advanced, about

    /// Localization key of the page's title, shown in the sidebar and as the window title.
    var titleKey: String { "settings.tab.\(rawValue)" }

    /// SF Symbol drawn in the page's sidebar tile. The symbols match the ones the popup and the pages already use.
    var symbolName: String {
        switch self {
        case .general: return "gearshape.fill"
        case .protection: return "shield.fill"
        case .keyboard: return "keyboard.fill"
        case .ambient: return "sun.max.fill"
        case .sensors: return "antenna.radiowaves.left.and.right"
        case .advanced: return "cpu.fill"
        case .about: return "info.circle.fill"
        }
    }

    /// Fill of the page's sidebar tile as 0xRRGGBB. Neutral pages use the system grays; the OLED pages use the
    /// app icon's gradient colors (coral, amber, violet).
    var tileColor: UInt32 {
        switch self {
        case .general: return 0x8E8E93
        case .protection: return 0xFF4D6A
        case .keyboard: return 0x8E8E93
        case .ambient: return 0xFFB224
        case .sensors: return 0x8E8E93
        case .advanced: return 0x7B3FF2
        case .about: return 0x636366
        }
    }
}

/// Shared page selection: menus write it, SettingsView binds to it.
final class SettingsNavigation: ObservableObject {
    @Published var tab: SettingsTab = .general

    init() {}
}

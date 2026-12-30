import Foundation

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else {
        FileHandle.standardError.write(Data("SettingsNavigationTests: \(message)\n".utf8))
        exit(1)
    }
}

@main
private struct SettingsNavigationTests {
    static func main() {
        tabsFollowToolbarOrder()
        titleKeysUseTheTabPrefix()
        symbolNamesAreSetAndUnique()
        tileColorsMatchThePages()
        navigationStartsOnGeneral()
        print("Settings navigation tests passed")
    }

    private static func tabsFollowToolbarOrder() {
        expect(SettingsTab.allCases == [.general, .protection, .keyboard, .ambient, .sensors, .advanced, .about],
               "settings tabs follow toolbar order")
    }

    private static func titleKeysUseTheTabPrefix() {
        for tab in SettingsTab.allCases {
            expect(tab.titleKey == "settings.tab." + tab.rawValue,
                   "title key of \(tab.rawValue) uses the settings.tab. prefix")
        }
        let keys = Set(SettingsTab.allCases.map { $0.titleKey })
        expect(keys.count == SettingsTab.allCases.count,
               "settings tab title keys are unique")
    }

    private static func symbolNamesAreSetAndUnique() {
        for tab in SettingsTab.allCases {
            expect(!tab.symbolName.isEmpty,
                   "symbol name of \(tab.rawValue) is set")
        }
        let symbols = Set(SettingsTab.allCases.map { $0.symbolName })
        expect(symbols.count == SettingsTab.allCases.count,
               "settings tab symbol names are unique")
        expect(SettingsTab.sensors.symbolName == "antenna.radiowaves.left.and.right",
               "the sensors page uses the antenna symbol")
    }

    private static func tileColorsMatchThePages() {
        // Neutral pages use the system grays; the OLED pages use the app icon's coral, amber and violet.
        let expected: [SettingsTab: UInt32] = [
            .general: 0x8E8E93,
            .protection: 0xFF4D6A,
            .keyboard: 0x8E8E93,
            .ambient: 0xFFB224,
            .sensors: 0x8E8E93,
            .advanced: 0x7B3FF2,
            .about: 0x636366,
        ]
        for tab in SettingsTab.allCases {
            expect(tab.tileColor == expected[tab],
                   "tile color of \(tab.rawValue) matches the styleguide")
        }
    }

    private static func navigationStartsOnGeneral() {
        expect(SettingsNavigation().tab == .general,
               "settings navigation starts on the general tab")
    }
}

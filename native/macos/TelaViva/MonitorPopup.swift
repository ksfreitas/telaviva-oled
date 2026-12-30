import SwiftUI

struct MonitorPopup: View {
    @ObservedObject var core: CoreBridge
    @ObservedObject var controls: ManualMonitorControls
    let openSettings: () -> Void
    let refreshDisplays: () -> Void
    /// Nil when the built-in screen is not wired in; the card is then never listed.
    var builtIn: BuiltInControls? = nil
    @State private var cardHeights: [String: CGFloat] = [:]
    /// The Privacy & Security pane for the camera, opened from the notice when the camera permission is missing.
    private static let cameraPrivacyURL = URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Camera")!

    private var monitors: [CoreMonitor] { core.snapshot.monitors ?? [] }

    /// The built-in card is listed only while the screen is protectable and available, so it is absent with the lid closed.
    private var showsBuiltIn: Bool {
        let bp = core.snapshot.builtinProtection
        return builtIn != nil && bp.protectable && bp.available
    }

    /// Card IDs in list order, matching the cards above, so the height estimate covers the built-in card too.
    private var cardIDs: [String] {
        var ids = monitors.map(\.id)
        if showsBuiltIn { ids.insert(BuiltInProtectionController.displayID, at: 0) }
        return ids
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            header
            Divider()
            cameraProblemNotice
            if AppText.cameraInLowLight(core.snapshot) {
                PopupNoticeBanner(title: AppText.string("popup.lowLight.title", locale: core.snapshot.settings?.locale),
                                  text: AppText.string("popup.lowLight.text", locale: core.snapshot.settings?.locale))
            }
            if showsBuiltIn || !monitors.isEmpty {
                ScrollView {
                    VStack(spacing: 12) {
                        if let builtIn, showsBuiltIn {
                            BuiltInCardView(core: core, builtIn: builtIn, protection: builtIn.protection)
                                .reportPopupCardHeight(id: BuiltInProtectionController.displayID)
                        }
                        ForEach(monitors) { MonitorControls(monitor: $0, core: core, controls: controls).reportPopupCardHeight(id: $0.id) }
                    }
                }
                // The low-light banner and the camera notice sit outside the list and take room from it.
                .frame(height: PopupLayout.listHeight(
                    cardHeights: cardIDs.map { cardHeights[$0] ?? PopupLayout.estimatedCardHeight },
                    spacing: 12,
                    screenCap: PopupLayout.listCap(visibleScreenHeight: NSScreen.main?.visibleFrame.height ?? 800,
                                                   extraChrome: (AppText.cameraInLowLight(core.snapshot) ? PopupLayout.lowLightBannerHeight : 0)
                                                       + (cameraProblemStatus != nil ? PopupLayout.cameraNoticeHeight : 0))))
                .onPreferenceChange(PopupCardHeightsKey.self) { cardHeights = $0 }
            } else {
                ContentUnavailableView(AppText.string("noDisplays", locale: core.snapshot.settings?.locale), systemImage: "display", description: Text(AppText.string("ddcUnavailable", locale: core.snapshot.settings?.locale)))
                    .frame(maxWidth: .infinity, minHeight: 210)
            }
            if core.snapshot.revision == nil {
                Label(AppText.string("coreUnavailable", locale: core.snapshot.settings?.locale), systemImage: "exclamationmark.triangle")
                    .font(.caption).foregroundStyle(.secondary)
            }
            Divider()
            footer
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 12)
        .frame(width: Theme.popupWidth)
    }

    /// App icon, title, the camera state with its status dot, and the circular refresh button.
    private var header: some View {
        HStack(spacing: 10) {
            Image(nsImage: NSApplication.shared.applicationIconImage)
                .resizable()
                .frame(width: Theme.popupAppIcon, height: Theme.popupAppIcon)
                .accessibilityHidden(true)
            VStack(alignment: .leading, spacing: 2) {
                Text(AppText.string("app", locale: core.snapshot.settings?.locale))
                    .font(.system(size: 13, weight: .semibold))
                StatusLabel(kind: cameraStatusKind, text: cameraStatus)
                    .font(.caption).foregroundStyle(.secondary).lineLimit(1)
                // With the camera and a sensor, the sensor's problem shows under the camera line.
                if let problem = AppText.presenceProblem(core.snapshot, locale: core.snapshot.settings?.locale) {
                    Text(problem)
                        .font(.caption).foregroundStyle(.secondary)
                }
            }
            Spacer()
            Button { core.refresh(); refreshDisplays() } label: {
                Image(systemName: "arrow.clockwise")
                    .font(.system(size: 12, weight: .medium))
                    .frame(width: 28, height: 28)
                    .background(Circle().fill(Color.primary.opacity(0.12)))
                    .contentShape(Circle())
            }
            .buttonStyle(.plain)
            .help(AppText.string("refresh", locale: core.snapshot.settings?.locale))
            .accessibilityLabel(AppText.string("refresh", locale: core.snapshot.settings?.locale))
        }
    }

    /// Two full-width menu-style rows: settings and quit, each with its shortcut at the right.
    private var footer: some View {
        VStack(spacing: 2) {
            footerRow(symbol: "gearshape", titleKey: "popup.footer.settings", shortcut: "⌘,", action: openSettings)
                .keyboardShortcut(",")
            footerRow(symbol: "power", titleKey: "popup.footer.quit", shortcut: "⌘Q") { NSApp.terminate(nil) }
                .keyboardShortcut("q")
        }
    }

    /// The header line: the camera state, or, with a sensor source, the presence text that replaces it.
    private var cameraStatus: String {
        if core.snapshot.presence.source == .sensor {
            return AppText.presenceStatus(core.snapshot, locale: core.snapshot.settings?.locale)
        }
        return "\(AppText.string("camera", locale: core.snapshot.settings?.locale)): \(AppText.cameraStatus(core.snapshot, locale: core.snapshot.settings?.locale))"
    }

    /// The status dot's kind. The rule lives in `AppText.cameraStatusKind`, shared with tests.
    private var cameraStatusKind: StatusKind {
        AppText.cameraStatusKind(core.snapshot)
    }

    /// The camera states the user can act on; the notice shows only for these.
    private var cameraProblemStatus: String? {
        // A sensor source has no camera notice: its problems show in the header.
        guard core.snapshot.presence.source != .sensor else { return nil }
        guard let status = core.snapshot.camera?.display_status ?? core.snapshot.camera?.status else { return nil }
        return ["permission", "busy", "unavailable", "error"].contains(status) ? status : nil
    }

    /// A notice near the top of the popup for a camera problem: the camera status line, and for a missing permission a
    /// button to the Camera privacy settings. The header keeps its own status line.
    @ViewBuilder private var cameraProblemNotice: some View {
        if let status = cameraProblemStatus {
            PopupNoticeBanner(title: cameraStatus,
                              buttonTitle: status == "permission" ? AppText.string("cameraPrivacyLink", locale: core.snapshot.settings?.locale) : nil,
                              buttonAction: { _ = NSWorkspace.shared.open(MonitorPopup.cameraPrivacyURL) })
        }
    }

    /// A full-width footer row: icon, title, and the shortcut at the right. The title is the tooltip and accessibility label.
    private func footerRow(symbol: String, titleKey: String, shortcut: String, action: @escaping () -> Void) -> some View {
        let title = AppText.string(titleKey, locale: core.snapshot.settings?.locale)
        return Button(action: action) {
            HStack(spacing: 8) {
                Image(systemName: symbol)
                    .frame(width: 16)
                Text(title)
                Spacer()
                Text(shortcut)
                    .foregroundStyle(.secondary)
            }
            .font(.system(size: 13))
            .padding(.horizontal, 8)
            .frame(height: 28)
            .frame(maxWidth: .infinity, alignment: .leading)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .help(title)
        .accessibilityLabel(title)
    }
}

private struct MonitorControls: View {
    let monitor: CoreMonitor
    let core: CoreBridge
    @ObservedObject var controls: ManualMonitorControls
    @State private var protectionBrightnessDraft = ProtectionBrightnessDraft()

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(spacing: 8) {
                PopupCardIcon(symbol: "display")
                VStack(alignment: .leading, spacing: 1) {
                    Text(monitor.name).font(.system(size: 13, weight: .semibold))
                    // The caption says why a followed monitor hides its slider, or what is wrong with the card.
                    if let caption = statusCaption {
                        Text(caption)
                            .font(.caption).foregroundStyle(.secondary)
                    }
                }
                Spacer()
                if core.snapshot.settings?.presence_protection_enabled == true || core.snapshot.settings?.screensaver_protection_enabled == true {
                    PopupProtectControl(title: AppText.string("popup.protect", locale: core.snapshot.settings?.locale), toggle: protectionToggle)
                }
            }
            if !isFollowed {
                control(AppText.string("brightness", locale: core.snapshot.settings?.locale), value: monitor.brightness, feature: .brightness)
            }
            control(AppText.string("volume", locale: core.snapshot.settings?.locale), value: monitor.volume, feature: .volume)
            if core.snapshot.settings?.presence_protection_enabled == true || core.snapshot.settings?.screensaver_protection_enabled == true, monitor.protected != false {
                screensaverTarget
            }
        }
        .popupCardSurface()
    }

    /// Followed monitors are driven by the MacBook screen, so the card hides the manual brightness control. A monitor that a
    /// sensor drives keeps its control.
    private var isFollowed: Bool {
        monitor.followActive == "laptop"
    }

    /// The line under the name: how the MacBook screen or a sensor sets the brightness, or else the card's status.
    private var statusCaption: String? {
        let locale = core.snapshot.settings?.locale
        let statusKey = MonitorCardStatus.key(identityStatus: monitor.identity_status, displayState: monitor.display_state,
                                              brightnessSupported: monitor.brightness?.supported ?? false,
                                              brightnessStatus: monitor.brightness?.status,
                                              volumeSupported: monitor.volume?.supported ?? false,
                                              volumeStatus: monitor.volume?.status)
        guard let key = MonitorCardStatus.subtitleKey(followActive: monitor.followActive, sensorFollow: monitor.sensorFollow,
                                                      statusKey: statusKey) else { return nil }
        return AppText.string(key, locale: locale)
    }

    /// Fixed 1...50 range, independent of the screen's brightness: with ambient follow the monitor's brightness can sit near 0.
    private var screensaverTarget: some View {
        let target = protectionBrightnessDraft.displayed(snapshotValue: core.snapshot.settings?.screensaver_targets[monitor.id])
        return VStack(alignment: .leading, spacing: 4) {
            // The caption above the slider says what it sets. VoiceOver reads the slider's label instead.
            HStack {
                Text(AppText.string("protectionBrightness", locale: core.snapshot.settings?.locale))
                    .font(.caption).foregroundStyle(.secondary)
                    .accessibilityHidden(true)
                Spacer()
                Text("\(Int(target.rounded()))%")
                    .monospacedDigit()
                    .font(.caption).foregroundStyle(.secondary)
            }
            Slider(value: Binding(get: {
                protectionBrightnessDraft.displayed(snapshotValue: core.snapshot.settings?.screensaver_targets[monitor.id])
            }, set: { value in
                let target = protectionBrightnessDraft.set(value)
                core.updateProtectionBrightness(displayID: monitor.id, value: target)
            }), in: 1...50, onEditingChanged: { editing in
                if editing {
                    protectionBrightnessDraft.begin(snapshotValue: core.snapshot.settings?.screensaver_targets[monitor.id])
                } else {
                    protectionBrightnessDraft.endEditing()
                }
            })
            .controlSize(.small)
            .accessibilityLabel("\(AppText.string("protectionBrightness", locale: core.snapshot.settings?.locale)), \(monitor.name)")
            .accessibilityHint(AppText.string("control.protectionBrightness.help", locale: core.snapshot.settings?.locale))
            .help(AppText.string("control.protectionBrightness.help", locale: core.snapshot.settings?.locale))
        }
        .onChange(of: core.snapshot.settings?.screensaver_targets[monitor.id]) { _, value in
            protectionBrightnessDraft.receive(snapshotValue: value)
        }
    }

    private var protectionToggle: some View {
        let title = AppText.string("protection.monitor.toggle", locale: core.snapshot.settings?.locale)
        return Toggle(isOn: Binding(get: {
            monitor.protected ?? true
        }, set: { enabled in
            setProtection(enabled)
        })) {
            Text(title)
        }
        .toggleStyle(.switch).controlSize(.mini).labelsHidden()
        .help(title)
        .accessibilityLabel(title)
    }

    /// Writes the full `protection_disabled` set; the core treats a monitor as unprotected while its ID is listed.
    private func setProtection(_ enabled: Bool) {
        guard var settings = core.snapshot.settings else { return }
        var disabled = Set(settings.protectionDisabled ?? [])
        if enabled { disabled.remove(monitor.id) } else { disabled.insert(monitor.id) }
        settings.protectionDisabled = disabled.sorted()
        core.updateSettings(settings)
    }

    @ViewBuilder private func control(_ title: String, value: VcpValue?, feature: HardwareKeyFeature) -> some View {
        if let value, value.supported, let confirmed = value.value, monitor.generation != nil {
            let shown = controls.displayValue(monitor: monitor, feature: feature) ?? confirmed
            let helpKey = feature == .brightness ? "control.brightness.help" : "control.volume.help"
            VStack(alignment: .leading, spacing: 4) {
                HStack(spacing: 8) {
                    CapsuleSlider(value: Binding(get: {
                        controls.displayValue(monitor: monitor, feature: feature) ?? confirmed
                    }, set: { newValue in
                        controls.setValue(newValue, monitor: monitor, feature: feature)
                    }), range: 0...100,
                    symbol: feature == .brightness ? "sun.max" : "speaker.wave.2",
                    label: "\(title), \(monitor.name)",
                    hint: AppText.string(helpKey, locale: core.snapshot.settings?.locale),
                    onEditingChanged: { controls.setEditing($0, monitor: monitor, feature: feature) })
                    Text("\(Int(shown.rounded()))%")
                        .monospacedDigit()
                        .font(.system(size: 12))
                        .frame(width: 36, alignment: .trailing)
                }
                if controls.status(monitor: monitor, feature: feature) == .failed {
                    Label(AppText.string("controlFailed", locale: core.snapshot.settings?.locale), systemImage: "exclamationmark.circle")
                        .font(.caption).foregroundStyle(.red)
                        .frame(maxWidth: .infinity, alignment: .trailing)
                }
            }
        } else {
            Label("\(title) \(AppText.string("unavailable", locale: core.snapshot.settings?.locale))", systemImage: "minus.circle")
                .font(.caption).foregroundStyle(.secondary)
        }
    }
}

/// The 26 pt circular icon that heads a popup card. It is decorative: the card's name says what the card is.
struct PopupCardIcon: View {
    let symbol: String

    var body: some View {
        Image(systemName: symbol)
            .font(.system(size: 12))
            .frame(width: Theme.iconCircle, height: Theme.iconCircle)
            .background(Circle().fill(Color.primary.opacity(0.12)))
            .accessibilityHidden(true)
    }
}

/// A card's protect control: a shield glyph, the "Protect" label and the mini switch passed in as `toggle`.
struct PopupProtectControl<Content: View>: View {
    let title: String
    let toggle: Content

    var body: some View {
        HStack(spacing: 6) {
            Image(systemName: "shield")
                .font(.caption)
                .foregroundStyle(.secondary)
                .accessibilityHidden(true)
            Text(title)
                .font(.caption)
                .foregroundStyle(.secondary)
            toggle
        }
    }
}

extension View {
    /// The surface every popup card shares: 12 pt padding on a faint primary tint with the card radius.
    func popupCardSurface() -> some View {
        padding(12)
            .background(Color.primary.opacity(0.07), in: RoundedRectangle(cornerRadius: Theme.cardRadius, style: .continuous))
    }
}

/// The notice under the header for a camera problem or low light: an orange warning icon, a title, an optional text and
/// an optional button. The title and text are one accessibility element, so VoiceOver reads the message as one item;
/// the button is outside that element, so VoiceOver can still reach it.
private struct PopupNoticeBanner: View {
    let title: String
    /// The explanation under the title; nil for a title-only notice.
    var text: String? = nil
    /// The button's title; nil leaves the button out.
    var buttonTitle: String? = nil
    /// Runs when the button is pressed; never used without a button title.
    var buttonAction: () -> Void = {}

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack(alignment: .top, spacing: 8) {
                Image(systemName: "exclamationmark.triangle.fill")
                    .font(.system(size: 14))
                    .foregroundStyle(.orange)
                    .accessibilityHidden(true)
                VStack(alignment: .leading, spacing: 2) {
                    Text(title)
                        .font(.system(size: 13, weight: .semibold))
                        .fixedSize(horizontal: false, vertical: true)
                    if let text {
                        Text(text)
                            .font(.caption)
                            .foregroundStyle(.secondary)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                }
                .accessibilityElement(children: .combine)
                Spacer(minLength: 0)
            }
            if let buttonTitle {
                Button(buttonTitle, action: buttonAction)
                    .controlSize(.small)
            }
        }
        .padding(10)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(RoundedRectangle(cornerRadius: Theme.cardRadius, style: .continuous).fill(Color.orange.opacity(0.14)))
    }
}

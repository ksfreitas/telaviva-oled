import AppKit
import Combine
import os
import SwiftUI

/// What the indicator reads from the rest of the app. The panel never references the core or the settings store.
struct OsdDependencies {
    /// The current `osd_brightness_enabled` and `osd_volume_enabled` switches.
    var settings: () -> (brightness: Bool, volume: Bool)
    /// The draft of one slider; `hasDraft` is false when the core holds none.
    var draft: (_ monitorID: String, _ kind: OsdKind) -> ControlsDraft
    /// The confirmed value of one control from the snapshot, 0...100.
    var confirmed: (_ monitorID: String, _ kind: OsdKind) -> Double?
    /// The monitor's display name.
    var monitorName: (_ monitorID: String) -> String
    /// A localized string by key; `{0}` and `{1}` are placeholders.
    var text: (_ key: String) -> String
}

/// Shows the on-screen indicator for a key that the core consumed for an external monitor.
/// Everything runs on the main thread except `draftChanged`, which checks a lock-protected flag and then hops to the main queue.
final class OsdController {
    private let dependencies: OsdDependencies
    private let model: OsdModel
    private let state = OsdPanelState()
    private var panel: OsdPanel?
    private var hostingView: NSHostingView<OsdView>?
    /// Reduce Motion as read when the indicator was last shown or updated; hiding reuses it instead of reading it again.
    private var reduceMotionAtShow = false
    /// Whether the indicator is shown. Set by the show and hide handlers on the main thread and read by
    /// `draftChanged` on any thread, so it is lock-protected.
    private let visibleFlag = OSAllocatedUnfairLock(initialState: false)

    init(_ dependencies: OsdDependencies) {
        self.dependencies = dependencies
        self.model = OsdModel(schedule: OsdController.schedule)
        model.onShow = { [weak self] content in
            self?.visibleFlag.withLock { $0 = true }
            self?.present(content, animated: true)
        }
        model.onUpdate = { [weak self] content in self?.present(content, animated: false) }
        model.onHide = { [weak self] in
            self?.visibleFlag.withLock { $0 = false }
            self?.hidePanel()
        }
        model.onAnnounce = { [weak self] content in self?.announce(content) }
    }

    /// Main thread, after the core consumed a key for an external monitor. Shows the indicator when the trigger policy allows it.
    func keyHandled(_ action: HardwareKeyHandled) {
        let feature = OsdFeature.from(isMute: action.isMute, isBrightness: action.feature == .brightness)
        let switches = dependencies.settings()
        guard OsdTriggerPolicy.shouldShow(origin: .key, feature: feature, displayIsExternal: true,
                                          brightnessEnabled: switches.brightness,
                                          volumeEnabled: switches.volume) else { return }
        let kind: OsdKind = feature == .brightness ? .brightness : .volume
        guard let value = resolvedValue(monitorID: action.monitorID, kind: kind) else { return }
        // Mute is shown as volume 0: OsdContent.isMuted is derived from the value, so no separate flag is passed.
        let content = OsdContent(monitorID: action.monitorID,
                                 monitorName: dependencies.monitorName(action.monitorID),
                                 kind: kind,
                                 value: value,
                                 displayID: action.displayID)
        model.show(content)
    }

    /// Any thread. Returns at once while the indicator is hidden, since the next show resolves the draft anyway;
    /// otherwise it hops to the main queue to refresh the shown value.
    func draftChanged(monitorID: String) {
        guard visibleFlag.withLock({ $0 }) else { return }
        DispatchQueue.main.async { [weak self] in
            self?.refreshShown(monitorID: monitorID)
        }
    }

    /// Main thread. Re-resolves the shown value from the snapshot; a no-op while hidden.
    func snapshotChanged() {
        refreshShown(monitorID: nil)
    }

    /// Re-resolves the value of the shown content and updates the model. With `monitorID` set, only that monitor counts.
    private func refreshShown(monitorID: String?) {
        guard model.isVisible, let current = model.content else { return }
        if let monitorID, current.monitorID != monitorID { return }
        guard let value = resolvedValue(monitorID: current.monitorID, kind: current.kind) else { return }
        model.update(value: value)
    }

    /// The draft wins, then the confirmed value; nil when neither is known.
    private func resolvedValue(monitorID: String, kind: OsdKind) -> Double? {
        let draft = dependencies.draft(monitorID, kind)
        return OsdValueResolver.value(draft: draft.hasDraft ? draft.draft : nil,
                                      draftFailed: draft.status == .failed,
                                      confirmed: dependencies.confirmed(monitorID, kind))
    }

    /// Shows or updates the panel for `content`. `animated` is true on a show, which fades in unless Reduce Motion is on.
    private func present(_ content: OsdContent, animated: Bool) {
        let reduceMotion = NSWorkspace.shared.accessibilityDisplayShouldReduceMotion
        let reduceTransparency = NSWorkspace.shared.accessibilityDisplayShouldReduceTransparency
        reduceMotionAtShow = reduceMotion
        let panel = makePanelIfNeeded()
        state.content = content
        state.title = dependencies.text(content.kind == .brightness ? "osd.label.brightness" : "osd.label.volume")
        state.reduceTransparency = reduceTransparency
        guard let hostingView, let screen = targetScreen(displayID: content.displayID) else { return }
        let size = CGSize(width: OsdPlacement.width, height: hostingView.fittingSize.height)
        panel.setFrame(OsdPlacement.frame(screenFrame: screen.frame, visibleFrame: screen.visibleFrame, size: size),
                       display: true)
        if animated {
            if reduceMotion {
                panel.alphaValue = 1
            } else if !panel.isVisible {
                panel.alphaValue = 0
            }
        }
        panel.orderFrontRegardless()
        if animated && !reduceMotion {
            NSAnimationContext.runAnimationGroup({ context in
                context.duration = 0.1
                panel.animator().alphaValue = 1
            })
        }
    }

    /// Fades the panel out over 0.2 s and orders it out, unless the indicator was shown again in the meantime.
    private func hidePanel() {
        guard let panel else { return }
        if reduceMotionAtShow {
            panel.orderOut(nil)
            return
        }
        NSAnimationContext.runAnimationGroup({ context in
            context.duration = 0.2
            panel.animator().alphaValue = 0
        }, completionHandler: { [weak self, weak panel] in
            guard let self, let panel, !self.model.isVisible else { return }
            panel.orderOut(nil)
        })
    }

    /// Posts the VoiceOver announcement for `content`. Focus does not move.
    private func announce(_ content: OsdContent) {
        let text = OsdAnnouncement.text(format: dependencies.text(OsdAnnouncement.key(for: content)),
                                        monitorName: content.monitorName,
                                        value: "\(Int(content.value.rounded()))")
        NSAccessibility.post(element: NSApp as Any,
                             notification: .announcementRequested,
                             userInfo: [.announcement: text, .priority: NSAccessibilityPriorityLevel.high.rawValue])
    }

    /// The screen that shows the monitor, by display ID, else the main screen.
    private func targetScreen(displayID: UInt32?) -> NSScreen? {
        let screens = NSScreen.screens
        let mainScreen = NSScreen.main
        let available = screens.compactMap { displayNumber(of: $0) }
        let mainNumber = mainScreen.flatMap { displayNumber(of: $0) }
        guard let chosen = OsdScreenPicker.pick(displayID: displayID, available: available, main: mainNumber) else {
            return mainScreen ?? screens.first
        }
        return screens.first(where: { displayNumber(of: $0) == chosen }) ?? mainScreen ?? screens.first
    }

    /// Creates the panel on first use; later calls return the same panel.
    private func makePanelIfNeeded() -> OsdPanel {
        if let panel { return panel }
        let created = OsdPanel(contentRect: .zero,
                               styleMask: [.borderless, .nonactivatingPanel],
                               backing: .buffered,
                               defer: false)
        created.isFloatingPanel = true
        created.level = .statusBar
        created.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .stationary, .ignoresCycle]
        created.ignoresMouseEvents = true
        created.hidesOnDeactivate = false
        created.hasShadow = false
        created.isOpaque = false
        created.backgroundColor = .clear
        created.isReleasedWhenClosed = false
        let hosting = NSHostingView(rootView: OsdView(state: state))
        hosting.autoresizingMask = [.width, .height]
        created.contentView = hosting
        panel = created
        hostingView = hosting
        return created
    }

    /// Schedules one main-queue action after `delay` and returns a closure that cancels it.
    private static let schedule: OsdSchedule = { delay, action in
        let item = DispatchWorkItem { action() }
        DispatchQueue.main.asyncAfter(deadline: .now() + delay, execute: item)
        return { item.cancel() }
    }
}

/// The floating indicator window. It never becomes key or main, so it takes no focus and ignores the mouse.
final class OsdPanel: NSPanel {
    override var canBecomeKey: Bool { false }
    override var canBecomeMain: Bool { false }
}

/// The screen number of an `NSScreen`, which is its display ID.
private func displayNumber(of screen: NSScreen) -> UInt32? {
    (screen.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber)?.uint32Value
}

/// The observable state of the panel. The controller writes it on the main thread.
private final class OsdPanelState: ObservableObject {
    @Published var content = OsdContent(monitorID: "", monitorName: "", kind: .brightness,
                                        value: 0, displayID: nil)
    @Published var title = ""
    @Published var reduceTransparency = false
}

/// The indicator's content: the monitor, the value and the segment bar. It is hidden from accessibility,
/// because the announcement speaks for it.
private struct OsdView: View {
    @ObservedObject var state: OsdPanelState

    var body: some View {
        let content = state.content
        VStack(alignment: .leading, spacing: 12) {
            HStack(spacing: 10) {
                Image(systemName: symbol(for: content))
                    .font(.system(size: 14))
                    .frame(width: 30, height: 30)
                    .background(Circle().fill(Color.primary.opacity(0.12)))
                VStack(alignment: .leading, spacing: 1) {
                    Text(state.title)
                        .font(.system(size: 13, weight: .semibold))
                        .lineLimit(1)
                    Text(content.monitorName)
                        .font(.system(size: 11))
                        .foregroundStyle(.secondary)
                        .lineLimit(1)
                }
                Spacer(minLength: 8)
                Text("\(Int(content.value.rounded()))%")
                    .font(.system(size: 13))
                    .monospacedDigit()
            }
            OsdSegmentBar(fractions: OsdSegments.fill(percent: content.value, muted: content.isMuted))
        }
        .padding(.top, 14)
        .padding(.horizontal, 16)
        .padding(.bottom, 16)
        .frame(width: OsdPlacement.width)
        .background(OsdBackground(reduceTransparency: state.reduceTransparency))
        .accessibilityHidden(true)
    }

    /// The brightness symbol, or the volume symbol with a slash while muted.
    private func symbol(for content: OsdContent) -> String {
        if content.kind == .brightness { return "sun.max" }
        return content.isMuted ? "speaker.slash" : "speaker.wave.2"
    }
}

/// Sixteen capsule segments, each a track with its fill drawn at the segment's fraction.
private struct OsdSegmentBar: View {
    let fractions: [Double]

    var body: some View {
        HStack(spacing: 3) {
            ForEach(fractions.indices, id: \.self) { index in
                OsdSegment(fraction: fractions[index])
            }
        }
        .frame(height: 6)
    }
}

/// One segment: a capsule track with a capsule fill that covers `fraction` of its width.
private struct OsdSegment: View {
    let fraction: Double

    var body: some View {
        GeometryReader { proxy in
            let clamped = min(max(fraction, 0), 1)
            ZStack(alignment: .leading) {
                Capsule()
                    .fill(Color.primary.opacity(0.2))
                Capsule()
                    .fill(Color.primary)
                    .frame(width: proxy.size.width * CGFloat(clamped))
            }
        }
        .frame(height: 6)
    }
}

/// The panel's surface: an opaque window color under Reduce Transparency, Liquid Glass on macOS 26 and later,
/// and an HUD visual effect view before that. All three are clipped to the same 18 pt continuous corner.
private struct OsdBackground: View {
    let reduceTransparency: Bool

    var body: some View {
        let shape = RoundedRectangle(cornerRadius: 18, style: .continuous)
        if reduceTransparency {
            shape.fill(Color(nsColor: .windowBackgroundColor))
        } else {
            material(in: shape)
        }
    }

    @ViewBuilder
    private func material(in shape: RoundedRectangle) -> some View {
        // The CI runner may ship an SDK older than macOS 26, where glassEffect does not exist, so the
        // Liquid Glass branch is compiled only with Swift 6.2 (Xcode 26). #available still picks it at run time.
        #if compiler(>=6.2)
        if #available(macOS 26.0, *) {
            Color.clear.glassEffect(.regular, in: shape)
        } else {
            OsdVisualEffect().clipShape(shape)
        }
        #else
        OsdVisualEffect().clipShape(shape)
        #endif
    }
}

/// The macOS 14 and 15 material: an HUD window visual effect view that blends with what is behind the window.
private struct OsdVisualEffect: NSViewRepresentable {
    func makeNSView(context: Context) -> NSVisualEffectView {
        let view = NSVisualEffectView()
        view.material = .hudWindow
        view.blendingMode = .behindWindow
        view.state = .active
        return view
    }

    func updateNSView(_ view: NSVisualEffectView, context: Context) {}
}

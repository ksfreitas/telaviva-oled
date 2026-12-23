import SwiftUI
import AppKit

/// About page: app identity and copyright, the update check and switch, and the third-party notices and project site.
/// The page's own check runs when it opens or when Check for updates is pressed; `AutoUpdateScheduler` schedules the automatic background check separately, and this page only shows its result and the switch.
struct AboutView: View {
    static let projectURL = URL(string: "https://github.com/ksfreitas/telaviva-oled")!
    static let productName = "TelaViva OLED"

    let installedVersion: String
    let locale: String
    @ObservedObject var checker: UpdateChecker
    /// The automatic check's schedule; the switch below reads and writes its preference.
    let autoUpdate: AutoUpdateScheduler
    /// Mirrors the saved preference while the page is open.
    @State private var autoCheck = true
    /// Presents the third-party notices sheet.
    @State private var showNotices = false

    /// Reads the stored preference up front, so the switch does not show ON for a first frame when it is OFF.
    init(installedVersion: String, locale: String, checker: UpdateChecker, autoUpdate: AutoUpdateScheduler) {
        self.installedVersion = installedVersion
        self.locale = locale
        _checker = ObservedObject(wrappedValue: checker)
        self.autoUpdate = autoUpdate
        _autoCheck = State(initialValue: autoUpdate.isEnabled)
    }

    var body: some View {
        Form {
            Section {
                VStack(spacing: 6) {
                    Image(nsImage: NSApplication.shared.applicationIconImage)
                        .resizable()
                        .frame(width: 96, height: 96)
                        .shadow(color: .black.opacity(0.35), radius: 8, y: 4)
                        .accessibilityHidden(true)
                    Text(AboutView.productName)
                        .font(.system(size: 22, weight: .bold))
                    Text(string("about.versionLicense").replacingOccurrences(of: "{0}", with: installedVersion))
                        .font(.callout)
                        .foregroundStyle(.secondary)
                        .monospacedDigit()
                    Text(string("about.copyright"))
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
                .frame(maxWidth: .infinity)
                .padding(.vertical, 8)
            }
            Section(string("about.update.title")) {
                Toggle(string("about.update.auto"), isOn: $autoCheck)
                Text(string("about.update.autoHelp"))
                    .font(.caption)
                    .foregroundStyle(.secondary)
                HStack(alignment: .center, spacing: 12) {
                    statusBlock
                    Spacer(minLength: 0)
                    HStack(spacing: 8) {
                        Button(string("about.update.checkNow")) {
                            checker.checkNow()
                        }
                        .disabled(checker.state == .checking)
                        if let url = releaseURL {
                            Button(string("about.update.openRelease")) {
                                _ = NSWorkspace.shared.open(url)
                            }
                            .buttonStyle(.borderedProminent)
                        }
                    }
                }
            }
            Section(string("about.project.title")) {
                HStack(spacing: 12) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(string("about.site.title"))
                            .font(.system(size: 13))
                        Text(AboutView.projectDisplay)
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }
                    Spacer(minLength: 0)
                    Button(string("about.site.open")) {
                        _ = NSWorkspace.shared.open(AboutView.projectURL)
                    }
                }
            }
            Section(string("about.licenses.title")) {
                HStack(spacing: 12) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(string("about.thirdParty.title"))
                            .font(.system(size: 13))
                        Text(string("about.thirdParty.detail"))
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }
                    Spacer(minLength: 0)
                    Button(string("about.thirdParty.licenses")) {
                        showNotices = true
                    }
                    .accessibilityHint(string("about.thirdParty.hint"))
                }
            }
        }
        .formStyle(.grouped)
        .onAppear {
            checker.checkIfNeeded()
            autoCheck = autoUpdate.isEnabled
        }
        .onChange(of: autoCheck) { _, new in autoUpdate.isEnabled = new }
        .sheet(isPresented: $showNotices) {
            ThirdPartyNoticesSheet(locale: locale)
        }
    }

    private func string(_ key: String) -> String {
        AppText.string(key, locale: locale)
    }

    /// Release URL offered only when an update is available.
    private var releaseURL: URL? {
        if case .updateAvailable(_, let url) = checker.state {
            return url
        }
        return nil
    }

    /// The project address without its scheme, for display (github.com/owner/repo).
    private static var projectDisplay: String {
        (AboutView.projectURL.host ?? "") + AboutView.projectURL.path
    }

    /// Time of the last settled check in the app locale, relative to today where that reads naturally; nil before any settled check.
    private var formattedLastChecked: String? {
        guard let date = checker.lastCheckedAt else { return nil }
        let formatter = DateFormatter()
        formatter.doesRelativeDateFormatting = true
        formatter.dateStyle = .medium
        formatter.timeStyle = .short
        formatter.locale = Locale(identifier: AppText.resolvedLanguage(locale))
        return formatter.string(from: date)
    }

    /// Status dot and text for the current update state; a nil kind shows the spinner instead of a dot.
    private var statusLine: (kind: StatusKind?, text: String) {
        switch checker.state {
        case .idle, .checking:
            return (nil, string("about.update.checking"))
        case .upToDate:
            return (.ok, string("about.update.upToDate"))
        case .updateAvailable(let remote, _):
            let text = string("about.update.available").replacingOccurrences(of: "{version}", with: remote)
            return (.ok, text)
        case .noRelease:
            return (.neutral, string("about.update.noRelease"))
        case .rateLimited:
            return (.warning, string("about.update.rateLimited"))
        case .failed:
            return (.error, string("about.update.failed"))
        }
    }

    /// The status line, plus the last-checked line once a check has settled.
    private var statusBlock: some View {
        let line = statusLine
        return VStack(alignment: .leading, spacing: 2) {
            if let kind = line.kind {
                StatusLabel(kind: kind, text: line.text)
            } else {
                HStack(spacing: 8) {
                    ProgressView()
                        .controlSize(.small)
                    Text(line.text)
                }
                .accessibilityElement(children: .combine)
            }
            if let date = formattedLastChecked {
                Text(string("about.update.lastChecked").replacingOccurrences(of: "{0}", with: date))
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
        }
    }
}

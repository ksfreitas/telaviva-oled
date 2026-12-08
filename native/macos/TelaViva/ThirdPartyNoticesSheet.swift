import SwiftUI
import AppKit

/// The sheet with the license notices of the components inside the app, opened from the About page.
/// The notices are read off the main thread when the sheet appears; the text is read-only and searchable.
struct ThirdPartyNoticesSheet: View {
    let locale: String
    @Environment(\.dismiss) private var dismiss
    /// Nil while the notices load; an empty string when the bundle has none.
    @State private var text: String?

    var body: some View {
        VStack(spacing: 12) {
            Text(string("about.thirdParty.title"))
                .font(.system(size: 13, weight: .bold))
                .accessibilityAddTraits(.isHeader)
                .frame(maxWidth: .infinity, alignment: .leading)
            Text(string("about.thirdParty.intro"))
                .font(.system(size: 11))
                .foregroundStyle(.secondary)
                .frame(maxWidth: .infinity, alignment: .leading)
            noticesBox
            HStack {
                Spacer()
                Button(string("about.thirdParty.close")) { dismiss() }
                    .keyboardShortcut(.defaultAction)
            }
        }
        .padding(20)
        .frame(width: 600, height: 460)
        .task {
            text = await Task.detached(priority: .userInitiated) { ThirdPartyNotices.load() }.value
        }
    }

    /// The box holding the notices: a spinner while loading, a note when the bundle has none, otherwise the text.
    private var noticesBox: some View {
        Group {
            if let text {
                if text.isEmpty {
                    Text(string("about.thirdParty.missing"))
                        .font(.system(size: 11))
                        .foregroundStyle(.secondary)
                        .multilineTextAlignment(.center)
                        .padding(10)
                } else {
                    NoticesTextView(text: text)
                }
            } else {
                VStack(spacing: 8) {
                    ProgressView()
                        .controlSize(.small)
                    Text(string("about.thirdParty.loading"))
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(.quaternary.opacity(0.5), in: boxShape)
        .clipShape(boxShape)
        .accessibilityLabel(string("about.thirdParty.title"))
    }

    private var boxShape: RoundedRectangle {
        RoundedRectangle(cornerRadius: 8, style: .continuous)
    }

    /// Same lookup as AboutView, so the sheet uses the language of the page.
    private func string(_ key: String) -> String {
        AppText.string(key, locale: locale)
    }
}

/// A read-only, selectable text view with the find bar, inside a scroll view, for the notices.
private struct NoticesTextView: NSViewRepresentable {
    let text: String

    func makeNSView(context: Context) -> NSScrollView {
        // scrollableTextView() sets up the text view's size and width tracking inside the scroll view; the settings below refine it.
        let scrollView = NSTextView.scrollableTextView()
        scrollView.hasVerticalScroller = true
        scrollView.drawsBackground = false
        scrollView.borderType = .noBorder
        if let textView = scrollView.documentView as? NSTextView {
            textView.isEditable = false
            textView.isSelectable = true
            textView.usesFindBar = true
            textView.isIncrementalSearchingEnabled = true
            textView.font = NSFont.monospacedSystemFont(ofSize: 11, weight: .regular)
            textView.textColor = .labelColor
            textView.drawsBackground = false
            textView.textContainerInset = NSSize(width: 10, height: 10)
            textView.autoresizingMask = [.width]
            textView.textContainer?.widthTracksTextView = true
            textView.isVerticallyResizable = true
            textView.string = text
        }
        return scrollView
    }

    func updateNSView(_ scrollView: NSScrollView, context: Context) {
        // Set the text only when it changed, so the selection and the scroll position survive view updates.
        guard let textView = scrollView.documentView as? NSTextView, textView.string != text else { return }
        textView.string = text
    }
}

import Foundation

// Third-party notices for the About page: the app's own license and the license texts that build-app.sh bundles.
// Kept free of SwiftUI, Theme and StatusKind so the standalone tests can compile it with swiftc.

/// Reads the license texts that build-app.sh bundles into Contents/Resources.
enum ThirdPartyNotices {
    /// Folder inside Contents/Resources that build-app.sh fills with the notices.
    static let folderName = "ThirdPartyLicenses"
    /// Subfolders of ThirdPartyLicenses/licenses that do not ship for macOS and are left out of the text.
    static let excludedFolders: Set<String> = ["windows"]

    /// The notices of the bundle as one text, or "" when the bundle has none. Reads files; call it off the main thread.
    static func load(bundle: Bundle = .main) -> String {
        guard let resourceURL = bundle.resourceURL else { return "" }
        return combinedText(resourcesFolder: resourceURL)
    }

    /// Same, from a Resources folder (used by tests).
    ///
    /// The sections, in order: the app's own `LICENSE`; the regular files directly inside `ThirdPartyLicenses`,
    /// sorted by name; then the files under `ThirdPartyLicenses/licenses`, the top of that folder first and the
    /// rest by path. Each section is a header line, the file text with trailing whitespace trimmed, and two
    /// newlines. Hidden, non-UTF-8 and blank files are skipped. Errors are ignored, so this never throws.
    static func combinedText(resourcesFolder: URL) -> String {
        var sections: [String] = []

        let ownLicense = resourcesFolder.appendingPathComponent("LICENSE")
        if isRegularFile(ownLicense), let section = makeSection(path: "LICENSE", file: ownLicense) {
            sections.append(section)
        }

        let folder = resourcesFolder.appendingPathComponent(folderName, isDirectory: true)
        for notice in collectNotices(in: folder) {
            let path = "\(folderName)/\(notice.relativePath)"
            if let section = makeSection(path: path, file: notice.url) {
                sections.append(section)
            }
        }
        return sections.joined()
    }

    /// A notice file and its path relative to ThirdPartyLicenses, for example `licenses/rust/crate-1/LICENSE-MIT`.
    private struct Notice {
        let url: URL
        /// The path split into components, used for the ordering and the excluded-folder check.
        let components: [String]
        let relativePath: String
    }

    /// The notice files in display order: top-level files, then files directly in licenses, then deeper files.
    /// Files under an excluded folder are left out.
    private static func collectNotices(in folder: URL) -> [Notice] {
        // Paths relative to the folder, so no URL prefix is compared. A folder reached through a symlink
        // (for example /var, which is /private/var) would otherwise yield URLs with a different prefix.
        guard let enumerator = FileManager.default.enumerator(atPath: folder.path) else { return [] }

        var notices: [Notice] = []
        for case let relativePath as String in enumerator {
            let components = relativePath.split(separator: "/").map(String.init)
            // Hidden files and folders are skipped, at any depth.
            guard !components.isEmpty, !components.contains(where: { $0.hasPrefix(".") }) else { continue }
            let url = folder.appendingPathComponent(relativePath)
            guard isRegularFile(url) else { continue }
            if components.count > 1 {
                guard components[0] == "licenses" else { continue }
                // The folders between licenses and the file, for example ["windows"] for licenses/windows/x.txt.
                let folders = components.dropFirst().dropLast()
                guard !folders.contains(where: { excludedFolders.contains($0) }) else { continue }
            }
            notices.append(Notice(url: url, components: components, relativePath: components.joined(separator: "/")))
        }
        return notices.sorted { sortKey($0) < sortKey($1) }
    }

    /// Groups the notices (top-level files, then licenses/ files, then deeper ones) and sorts each group by lowercased path.
    private static func sortKey(_ notice: Notice) -> (Int, String, String) {
        let group: Int
        switch notice.components.count {
        case 1: group = 0
        case 2: group = 1
        default: group = 2
        }
        return (group, notice.relativePath.lowercased(), notice.relativePath)
    }

    /// The section for one file, or nil when the file cannot be read, is not UTF-8 or has no text after trimming.
    private static func makeSection(path: String, file: URL) -> String? {
        guard let data = try? Data(contentsOf: file),
              let text = String(data: data, encoding: .utf8) else { return nil }
        let body = trimmingTrailingWhitespace(text)
        guard !body.isEmpty else { return nil }
        return "===== \(path) =====\n\(body)\n\n"
    }

    /// The text without the whitespace and newlines at its end. Leading whitespace is kept.
    private static func trimmingTrailingWhitespace(_ text: String) -> String {
        var end = text.endIndex
        while end > text.startIndex {
            let previous = text.index(before: end)
            guard text[previous].isWhitespace else { break }
            end = previous
        }
        return String(text[..<end])
    }

    /// True for a regular file. Errors count as false.
    private static func isRegularFile(_ url: URL) -> Bool {
        (try? url.resourceValues(forKeys: [.isRegularFileKey]))?.isRegularFile == true
    }
}

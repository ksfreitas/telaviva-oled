import Foundation

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else {
        FileHandle.standardError.write(Data("ThirdPartyNoticesTests: \(message)\n".utf8))
        exit(1)
    }
}

/// Creates an empty folder with a unique name in the temporary directory. The caller removes it with removeRoot.
private func makeRoot() -> URL {
    let root = FileManager.default.temporaryDirectory
        .appendingPathComponent("ThirdPartyNoticesTests-\(UUID().uuidString)", isDirectory: true)
    do {
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
    } catch {
        expect(false, "the temporary folder can be created")
    }
    return root
}

private func removeRoot(_ root: URL) {
    try? FileManager.default.removeItem(at: root)
}

/// Writes a file under the root, creating its folders first.
private func writeData(_ data: Data, _ path: String, in root: URL) {
    let url = root.appendingPathComponent(path)
    do {
        try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        try data.write(to: url)
    } catch {
        expect(false, "the test file \(path) can be written")
    }
}

private func writeText(_ text: String, _ path: String, in root: URL) {
    writeData(Data(text.utf8), path, in: root)
}

@main
private struct ThirdPartyNoticesTests {
    static func main() {
        sectionsFollowTheDocumentedOrder()
        headerTextIsExact()
        windowsFoldersAreExcludedAndNestedLicensesAreIncluded()
        hiddenAndNonUTF8FilesAreSkipped()
        emptyAndBlankFilesAreSkipped()
        trailingWhitespaceIsTrimmedAndSectionsAreTwoNewlinesApart()
        missingFolderKeepsOnlyTheOwnLicense()
        emptyResourcesFolderGivesAnEmptyText()
        bundleWithoutTheFolderGivesAnEmptyText()
        aResourcesFolderGivenThroughASymlinkIsRead()
        print("Third party notices tests passed")
    }

    /// LICENSE first, then the top-level files by name, then licenses/ (its top files, then subfolders by path).
    private static func sectionsFollowTheDocumentedOrder() {
        let root = makeRoot()
        writeText("MIT License\n", "LICENSE", in: root)
        writeText("zeta\n", "ThirdPartyLicenses/zeta.txt", in: root)
        writeText("alpha\n", "ThirdPartyLicenses/Alpha.txt", in: root)
        writeText("top b\n", "ThirdPartyLicenses/licenses/top-b.txt", in: root)
        writeText("top a\n", "ThirdPartyLicenses/licenses/Top-a.txt", in: root)
        writeText("rust crate\n", "ThirdPartyLicenses/licenses/rust/crate-1/LICENSE-MIT", in: root)
        writeText("go module\n", "ThirdPartyLicenses/licenses/go/mod.txt", in: root)

        let expected = [
            "===== LICENSE =====\nMIT License\n\n",
            "===== ThirdPartyLicenses/Alpha.txt =====\nalpha\n\n",
            "===== ThirdPartyLicenses/zeta.txt =====\nzeta\n\n",
            "===== ThirdPartyLicenses/licenses/Top-a.txt =====\ntop a\n\n",
            "===== ThirdPartyLicenses/licenses/top-b.txt =====\ntop b\n\n",
            "===== ThirdPartyLicenses/licenses/go/mod.txt =====\ngo module\n\n",
            "===== ThirdPartyLicenses/licenses/rust/crate-1/LICENSE-MIT =====\nrust crate\n\n",
        ].joined()
        expect(ThirdPartyNotices.combinedText(resourcesFolder: root) == expected,
               "the sections follow LICENSE, the top-level files, licenses/ top files, then subfolders by path")
        removeRoot(root)
    }

    private static func headerTextIsExact() {
        let root = makeRoot()
        writeText("MIT\n", "LICENSE", in: root)
        expect(ThirdPartyNotices.combinedText(resourcesFolder: root) == "===== LICENSE =====\nMIT\n\n",
               "the LICENSE header is '===== LICENSE =====' followed by the text and two newlines")
        removeRoot(root)
    }

    private static func windowsFoldersAreExcludedAndNestedLicensesAreIncluded() {
        let root = makeRoot()
        writeText("windows only\n", "ThirdPartyLicenses/licenses/windows/x.txt", in: root)
        writeText("nested windows\n", "ThirdPartyLicenses/licenses/rust/windows/y.txt", in: root)
        writeText("nested\n", "ThirdPartyLicenses/licenses/rust/crate-1/LICENSE-MIT", in: root)
        let expected = "===== ThirdPartyLicenses/licenses/rust/crate-1/LICENSE-MIT =====\nnested\n\n"
        expect(ThirdPartyNotices.combinedText(resourcesFolder: root) == expected,
               "files under a windows folder are excluded and licenses/rust/crate-1/LICENSE-MIT is included")
        removeRoot(root)
    }

    private static func hiddenAndNonUTF8FilesAreSkipped() {
        let root = makeRoot()
        writeText("hidden\n", "ThirdPartyLicenses/.DS_Store", in: root)
        writeData(Data([0xFF, 0xFE, 0x00, 0xC3, 0x28]), "ThirdPartyLicenses/broken.txt", in: root)
        writeText("ok\n", "ThirdPartyLicenses/ok.txt", in: root)
        expect(ThirdPartyNotices.combinedText(resourcesFolder: root) == "===== ThirdPartyLicenses/ok.txt =====\nok\n\n",
               ".DS_Store and a file that is not valid UTF-8 are skipped")
        removeRoot(root)
    }

    private static func emptyAndBlankFilesAreSkipped() {
        let root = makeRoot()
        writeText("", "ThirdPartyLicenses/empty.txt", in: root)
        writeText(" \n\t\n", "ThirdPartyLicenses/blank.txt", in: root)
        writeText("kept\n", "ThirdPartyLicenses/kept.txt", in: root)
        expect(ThirdPartyNotices.combinedText(resourcesFolder: root) == "===== ThirdPartyLicenses/kept.txt =====\nkept\n\n",
               "an empty file and a file with only whitespace are skipped")
        removeRoot(root)
    }

    private static func trailingWhitespaceIsTrimmedAndSectionsAreTwoNewlinesApart() {
        let root = makeRoot()
        writeText("MIT License  \n\n\t\n", "LICENSE", in: root)
        writeText("line one \n  line two\t\r\n\n", "ThirdPartyLicenses/a.txt", in: root)
        let expected = "===== LICENSE =====\nMIT License\n\n"
            + "===== ThirdPartyLicenses/a.txt =====\nline one \n  line two\n\n"
        expect(ThirdPartyNotices.combinedText(resourcesFolder: root) == expected,
               "trailing whitespace is trimmed and each section ends with exactly two newlines")
        removeRoot(root)
    }

    private static func missingFolderKeepsOnlyTheOwnLicense() {
        let root = makeRoot()
        writeText("MIT\n", "LICENSE", in: root)
        expect(ThirdPartyNotices.combinedText(resourcesFolder: root) == "===== LICENSE =====\nMIT\n\n",
               "without a ThirdPartyLicenses folder only the LICENSE section remains")
        removeRoot(root)
    }

    private static func emptyResourcesFolderGivesAnEmptyText() {
        let root = makeRoot()
        expect(ThirdPartyNotices.combinedText(resourcesFolder: root).isEmpty,
               "an empty resources folder gives an empty text")
        removeRoot(root)
    }

    private static func bundleWithoutTheFolderGivesAnEmptyText() {
        expect(ThirdPartyNotices.load(bundle: Bundle(for: NSObject.self)).isEmpty,
               "a bundle without the ThirdPartyLicenses folder gives an empty text")
    }

    /// Regression: a folder reached through a symlink (under /var, which is /private/var) must be read like the real one.
    private static func aResourcesFolderGivenThroughASymlinkIsRead() {
        let root = makeRoot()
        let real = root.appendingPathComponent("Resources", isDirectory: true)
        writeText("MIT\n", "Resources/LICENSE", in: root)
        writeText("alpha\n", "Resources/ThirdPartyLicenses/a.txt", in: root)
        writeText("rust\n", "Resources/ThirdPartyLicenses/licenses/rust/crate-1/LICENSE-MIT", in: root)
        let link = root.appendingPathComponent("Linked", isDirectory: true)
        do {
            try FileManager.default.createSymbolicLink(at: link, withDestinationURL: real)
        } catch {
            expect(false, "the symbolic link can be created")
        }
        let expected = [
            "===== LICENSE =====\nMIT\n\n",
            "===== ThirdPartyLicenses/a.txt =====\nalpha\n\n",
            "===== ThirdPartyLicenses/licenses/rust/crate-1/LICENSE-MIT =====\nrust\n\n",
        ].joined()
        expect(ThirdPartyNotices.combinedText(resourcesFolder: real) == expected,
               "the real resources folder gives the expected text")
        expect(ThirdPartyNotices.combinedText(resourcesFolder: link) == expected,
               "a resources folder reached through a symlink gives the same text as the real folder")
        removeRoot(root)
    }
}

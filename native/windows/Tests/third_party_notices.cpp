#include "TestHarness.h"

#include "Platform/ThirdPartyNotices.h"

#include <windows.h>

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace fs = std::filesystem;
using telaviva::combinedText;
using telaviva::executableFolder;

namespace {

// A unique temporary folder under the system temp folder. It is removed, with everything in it, when
// the object goes out of scope, so each test cleans up even when a check fails.
class TempFolder {
public:
    TempFolder()
    {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = fs::temp_directory_path() /
                ("telaviva-notices-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(stamp));
        std::error_code ec;
        static_cast<void>(fs::create_directories(path_, ec));
    }

    ~TempFolder()
    {
        std::error_code ec;
        static_cast<void>(fs::remove_all(path_, ec));
    }

    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;

    const fs::path& path() const
    {
        return path_;
    }

private:
    fs::path path_;
};

// Writes bytes to a file, creating the folders above it first.
void writeFile(const fs::path& file, const std::string& bytes)
{
    std::error_code ec;
    static_cast<void>(fs::create_directories(file.parent_path(), ec));
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    CHECK(!out.fail());
}

// The TELAVIVA_TEST_FIXTURES folder, or an empty path when the variable is unset or empty.
fs::path fixturesFolder()
{
    wchar_t* value = nullptr;
    std::size_t length = 0;
    static_cast<void>(_wdupenv_s(&value, &length, L"TELAVIVA_TEST_FIXTURES"));
    fs::path folder;
    if (value != nullptr && value[0] != L'\0') {
        folder = value;
    }
    std::free(value);
    return folder;
}

// The repository root for a fixtures folder (native\windows\Tests\fixtures): four folders up.
fs::path repositoryRootFor(const fs::path& fixtures)
{
    fs::path root = fixtures;
    if (root.filename().empty()) {
        root = root.parent_path();  // Drop a trailing separator first.
    }
    for (int step = 0; step < 4; ++step) {
        root = root.parent_path();
    }
    return root;
}

// Creates a directory junction at link that points to target, with mklink /J (no special privilege needed).
// Returns false when the junction could not be created.
bool createJunction(const fs::path& link, const fs::path& target)
{
    // mklink is a cmd built-in. With /d /s /c the quotes around the two paths are kept as written.
    const std::wstring command =
        L"cmd /d /s /c \"mklink /J \"" + link.native() + L"\" \"" + target.native() + L"\" >nul 2>&1\"";
    const int status = _wsystem(command.c_str());
    std::error_code ec;
    return status == 0 && fs::is_directory(link, ec);
}

}  // namespace

// LICENSE is the first section, even though inference/a.txt sorts before it by name.
TEST(third_party_notices_license_comes_first)
{
    const TempFolder temp;
    const fs::path licenses = temp.path() / "licenses";
    writeFile(licenses / "LICENSE", "MIT License\n");
    writeFile(licenses / "README.md", "readme\n");
    writeFile(licenses / "z.txt", "zed\n");
    writeFile(licenses / "inference" / "a.txt", "inference\n");
    CHECK_EQ(combinedText(temp.path()), std::string(
        "===== licenses/LICENSE =====\nMIT License\n\n"
        "===== licenses/README.md =====\nreadme\n\n"
        "===== licenses/z.txt =====\nzed\n\n"
        "===== licenses/inference/a.txt =====\ninference\n\n"));
}

// LICENSE, the other direct files by name (case-insensitive), then the deeper files by lowercased path.
TEST(third_party_notices_documented_order)
{
    const TempFolder temp;
    const fs::path licenses = temp.path() / "licenses";
    writeFile(licenses / "LICENSE", "MIT License\n");
    writeFile(licenses / "zeta.txt", "zeta\n");
    writeFile(licenses / "Alpha.txt", "alpha\n");
    writeFile(licenses / "rust" / "crate-1" / "LICENSE-MIT", "rust crate\n");
    writeFile(licenses / "Zoo" / "z.txt", "zoo\n");
    writeFile(licenses / "go" / "mod.txt", "go module\n");
    CHECK_EQ(combinedText(temp.path()), std::string(
        "===== licenses/LICENSE =====\nMIT License\n\n"
        "===== licenses/Alpha.txt =====\nalpha\n\n"
        "===== licenses/zeta.txt =====\nzeta\n\n"
        "===== licenses/go/mod.txt =====\ngo module\n\n"
        "===== licenses/rust/crate-1/LICENSE-MIT =====\nrust crate\n\n"
        "===== licenses/Zoo/z.txt =====\nzoo\n\n"));
}

TEST(third_party_notices_header_is_exact)
{
    const TempFolder temp;
    writeFile(temp.path() / "licenses" / "LICENSE", "MIT\n");
    CHECK_EQ(combinedText(temp.path()), std::string("===== licenses/LICENSE =====\nMIT\n\n"));
}

// Hidden files and folders (by name and by attribute) and files that are not valid UTF-8 are skipped.
// Valid multi-byte UTF-8 is kept as it is.
TEST(third_party_notices_hidden_and_non_utf8_files_are_skipped)
{
    const TempFolder temp;
    const fs::path licenses = temp.path() / "licenses";
    writeFile(licenses / ".hidden.txt", "hidden\n");
    writeFile(licenses / ".git" / "config.txt", "folder\n");
    writeFile(licenses / "attribute-hidden.txt", "attribute\n");
    CHECK(SetFileAttributesW((licenses / "attribute-hidden.txt").c_str(), FILE_ATTRIBUTE_HIDDEN) != 0);
    writeFile(licenses / "latin1.txt", std::string{'c', 'a', 'f', '\xE9', '\n'});
    writeFile(licenses / "overlong.txt", std::string{'\xC0', '\xAF', '\n'});
    writeFile(licenses / "surrogate.txt", std::string{'\xED', '\xA0', '\x80', '\n'});
    writeFile(licenses / "truncated.txt", std::string{'\xE2', '\x82', '\n'});
    writeFile(licenses / "above-max.txt", std::string{'\xF4', '\x90', '\x80', '\x80', '\n'});
    writeFile(licenses / "ok.txt", "ok\n");
    writeFile(licenses / "unicode.txt", "\xC3\xA1\xE2\x82\xAC\xF0\x9F\x98\x80\n");
    CHECK_EQ(combinedText(temp.path()), std::string(
        "===== licenses/ok.txt =====\nok\n\n"
        "===== licenses/unicode.txt =====\n\xC3\xA1\xE2\x82\xAC\xF0\x9F\x98\x80\n\n"));
}

// Empty files, files with only whitespace, and files with only a byte order mark are skipped.
TEST(third_party_notices_empty_and_blank_files_are_skipped)
{
    const TempFolder temp;
    const fs::path licenses = temp.path() / "licenses";
    writeFile(licenses / "empty.txt", "");
    writeFile(licenses / "blank.txt", " \n\t\r\n");
    writeFile(licenses / "bom-only.txt", std::string{'\xEF', '\xBB', '\xBF', '\n'});
    writeFile(licenses / "kept.txt", "kept\n");
    CHECK_EQ(combinedText(temp.path()), std::string("===== licenses/kept.txt =====\nkept\n\n"));
}

// Trailing whitespace (ASCII and Unicode White_Space) is trimmed, leading whitespace is kept, a byte
// order mark is removed, and every section ends with exactly one blank line.
TEST(third_party_notices_trimming_and_section_spacing)
{
    const TempFolder temp;
    const fs::path licenses = temp.path() / "licenses";
    writeFile(licenses / "LICENSE", "MIT License  \n\n\t\n");
    writeFile(licenses / "a.txt", "  line one \n  line two\t\r\n\n");
    writeFile(licenses / "b.txt", "pad\xC2\xA0\xE3\x80\x80\n");
    writeFile(licenses / "c.txt", "x\xC2\xA0y\n");
    writeFile(licenses / "d.txt", std::string{'\xEF', '\xBB', '\xBF', 'b', 'o', 'm', '\n'});
    CHECK_EQ(combinedText(temp.path()), std::string(
        "===== licenses/LICENSE =====\nMIT License\n\n"
        "===== licenses/a.txt =====\n  line one \n  line two\n\n"
        "===== licenses/b.txt =====\npad\n\n"
        "===== licenses/c.txt =====\nx\xC2\xA0y\n\n"
        "===== licenses/d.txt =====\nbom\n\n"));
}

// Files in any depth below licenses are included, for example licenses/windows/ and nested crate folders.
TEST(third_party_notices_nested_licenses_are_included)
{
    const TempFolder temp;
    const fs::path licenses = temp.path() / "licenses";
    writeFile(licenses / "rust" / "crate-1" / "LICENSE-MIT", "nested\n");
    writeFile(licenses / "windows" / "x.txt", "windows\n");
    CHECK_EQ(combinedText(temp.path()), std::string(
        "===== licenses/rust/crate-1/LICENSE-MIT =====\nnested\n\n"
        "===== licenses/windows/x.txt =====\nwindows\n\n"));
}

// Without a licenses folder the text is empty, even when a LICENSE sits next to it.
TEST(third_party_notices_missing_folder_gives_empty_text)
{
    const TempFolder temp;
    writeFile(temp.path() / "LICENSE", "MIT\n");
    CHECK_EQ(combinedText(temp.path()), std::string());
    CHECK_EQ(combinedText(temp.path() / "missing"), std::string());
}

TEST(third_party_notices_empty_folder_gives_empty_text)
{
    const TempFolder temp;
    std::error_code ec;
    static_cast<void>(fs::create_directories(temp.path() / "licenses", ec));
    CHECK_EQ(combinedText(temp.path()), std::string());
}

// A root with a trailing separator gives the same headers, because the paths come from the walk.
TEST(third_party_notices_trailing_separator_gives_same_headers)
{
    const TempFolder temp;
    writeFile(temp.path() / "licenses" / "LICENSE", "MIT\n");
    writeFile(temp.path() / "licenses" / "x" / "y.txt", "y\n");
    const std::string expected = "===== licenses/LICENSE =====\nMIT\n\n===== licenses/x/y.txt =====\ny\n\n";
    CHECK_EQ(combinedText(temp.path()), expected);
    CHECK_EQ(combinedText(fs::path(temp.path().native() + L"\\")), expected);
    CHECK_EQ(combinedText(fs::path(temp.path().native() + L"/")), expected);
}

// A root reached through a junction gives the same headers as the real folder.
TEST(third_party_notices_junction_root_gives_same_headers)
{
    const TempFolder temp;
    const fs::path real = temp.path() / "real";
    const fs::path link = temp.path() / "link";
    writeFile(real / "licenses" / "LICENSE", "MIT\n");
    writeFile(real / "licenses" / "x" / "y.txt", "y\n");
    const std::string expected = "===== licenses/LICENSE =====\nMIT\n\n===== licenses/x/y.txt =====\ny\n\n";
    if (!createJunction(link, real)) {
        std::printf("SKIP: could not create a junction with mklink /J; the junction root case is not checked\n");
        return;
    }
    CHECK_EQ(combinedText(link), expected);
    CHECK_EQ(combinedText(real), expected);
    // Remove the junction itself first, so the cleanup never walks through it.
    std::error_code ec;
    static_cast<void>(fs::remove(link, ec));
}

// Top-level files sort by lowercased name, so apple.txt comes before Banana.txt although 'B' is before 'a'
// in ASCII.
TEST(third_party_notices_top_level_sort_ignores_case)
{
    const TempFolder temp;
    const fs::path licenses = temp.path() / "licenses";
    writeFile(licenses / "Banana.txt", "banana\n");
    writeFile(licenses / "apple.txt", "apple\n");
    CHECK_EQ(combinedText(temp.path()), std::string(
        "===== licenses/apple.txt =====\napple\n\n"
        "===== licenses/Banana.txt =====\nbanana\n\n"));
}

// Overlong three- and four-byte sequences are not valid UTF-8 and are skipped. The shortest valid
// sequence of each length (U+0800 and U+10000) is kept.
TEST(third_party_notices_overlong_three_and_four_byte_utf8_is_skipped)
{
    const TempFolder temp;
    const fs::path licenses = temp.path() / "licenses";
    writeFile(licenses / "overlong-3a.txt", std::string{'\xE0', '\x80', '\x80', '\n'});
    writeFile(licenses / "overlong-3b.txt", std::string{'\xE0', '\x9F', '\xBF', '\n'});
    writeFile(licenses / "overlong-4a.txt", std::string{'\xF0', '\x80', '\x80', '\x80', '\n'});
    writeFile(licenses / "overlong-4b.txt", std::string{'\xF0', '\x8F', '\xBF', '\xBF', '\n'});
    writeFile(licenses / "minimal-3.txt", std::string{'\xE0', '\xA0', '\x80', '\n'});
    writeFile(licenses / "minimal-4.txt", std::string{'\xF0', '\x90', '\x80', '\x80', '\n'});
    CHECK_EQ(combinedText(temp.path()), std::string(
        "===== licenses/minimal-3.txt =====\n\xE0\xA0\x80\n\n"
        "===== licenses/minimal-4.txt =====\n\xF0\x90\x80\x80\n\n"));
}

// Trailing Unicode White_Space characters are trimmed: em space, line separator, next line, Ogham space,
// narrow no-break space and medium mathematical space. A zero width space is not White_Space, so it is kept.
TEST(third_party_notices_trailing_unicode_spaces_are_trimmed)
{
    const TempFolder temp;
    const fs::path licenses = temp.path() / "licenses";
    writeFile(licenses / "spaces.txt",
              std::string("a\xE2\x80\x83\xE2\x80\xA8\xC2\x85\xE1\x9A\x80\xE2\x80\xAF\xE2\x81\x9F \n"));
    writeFile(licenses / "zwsp.txt", std::string("b\xE2\x80\x8B\n"));
    CHECK_EQ(combinedText(temp.path()), std::string(
        "===== licenses/spaces.txt =====\na\n\n"
        "===== licenses/zwsp.txt =====\nb\xE2\x80\x8B\n\n"));
}

// Files larger than 4 MiB are skipped; a file of exactly 4 MiB is kept. The text is large, so the checks
// compare sizes and positions instead of printing the whole string on a failure.
TEST(third_party_notices_size_cap_skips_files_over_4_mib)
{
    const TempFolder temp;
    const fs::path licenses = temp.path() / "licenses";
    const std::size_t limit = std::size_t{4} * 1024 * 1024;
    const std::string licenseSection = "===== licenses/LICENSE =====\nMIT\n\n";
    const std::string atLimitHeader = "===== licenses/at-limit.txt =====\n";
    writeFile(licenses / "LICENSE", "MIT\n");
    writeFile(licenses / "at-limit.txt", std::string(limit, 'a'));
    writeFile(licenses / "over-limit.txt", std::string(limit + 1, 'b'));
    const std::string text = combinedText(temp.path());
    CHECK_EQ(text.size(), licenseSection.size() + atLimitHeader.size() + limit + 2);
    CHECK(text.find(atLimitHeader) != std::string::npos);
    CHECK(text.find("over-limit") == std::string::npos);
}

// A file symlink inside licenses is not followed, so the text of its target outside the folder is not shown.
// Creating a symlink needs Developer Mode or the symlink privilege; when it is not allowed the check is skipped.
TEST(third_party_notices_file_symlink_is_skipped)
{
    const TempFolder temp;
    const fs::path licenses = temp.path() / "licenses";
    writeFile(temp.path() / "outside.txt", "outside secret\n");
    writeFile(licenses / "kept.txt", "kept\n");
    std::error_code ec;
    fs::create_symlink(temp.path() / "outside.txt", licenses / "linked.txt", ec);
    if (ec) {
        std::printf("SKIP: could not create a file symlink (%s); the file symlink case is not checked\n",
                    ec.message().c_str());
        return;
    }
    CHECK_EQ(combinedText(temp.path()), std::string("===== licenses/kept.txt =====\nkept\n\n"));
}

// A junction inside licenses is not entered, so the notices of the folder it points to are not shown.
TEST(third_party_notices_junction_inside_licenses_is_not_entered)
{
    const TempFolder temp;
    const fs::path licenses = temp.path() / "licenses";
    writeFile(temp.path() / "outside" / "secret.txt", "outside secret\n");
    writeFile(licenses / "kept.txt", "kept\n");
    if (!createJunction(licenses / "linked", temp.path() / "outside")) {
        std::printf("SKIP: could not create a junction with mklink /J; "
                    "the junction inside licenses case is not checked\n");
        return;
    }
    const std::string text = combinedText(temp.path());
    // Remove the junction before the check, so the cleanup never walks through it.
    std::error_code ec;
    static_cast<void>(fs::remove(licenses / "linked", ec));
    CHECK_EQ(text, std::string("===== licenses/kept.txt =====\nkept\n\n"));
}

// The real-tree checks on a temporary copy of the same layout, so they run without TELAVIVA_TEST_FIXTURES.
TEST(third_party_notices_layout_copy_has_dependencies_before_windows)
{
    const TempFolder temp;
    const fs::path licenses = temp.path() / "licenses";
    writeFile(licenses / "README.md", "readme\n");
    writeFile(licenses / "DEPENDENCIES.md", "dependencies\n");
    writeFile(licenses / "windows" / "ONNXRUNTIME-LICENSE", "onnx\n");
    CHECK_EQ(combinedText(temp.path()), std::string(
        "===== licenses/DEPENDENCIES.md =====\ndependencies\n\n"
        "===== licenses/README.md =====\nreadme\n\n"
        "===== licenses/windows/ONNXRUNTIME-LICENSE =====\nonnx\n\n"));
}

// The real licenses tree of the repository. The LICENSE section is not checked here: the repository
// has no licenses\LICENSE, because build-app.ps1 copies the root LICENSE into the package only.
TEST(third_party_notices_real_tree)
{
    const fs::path fixtures = fixturesFolder();
    if (fixtures.empty()) {
        std::printf("SKIP: TELAVIVA_TEST_FIXTURES is not set; the real licenses tree is not checked\n");
        return;
    }
    const fs::path root = repositoryRootFor(fixtures);
    std::error_code ec;
    CHECK(fs::is_directory(root / "licenses", ec));
    const std::string text = combinedText(root);
    const std::size_t dependencies = text.find("===== licenses/DEPENDENCIES.md =====\n");
    const std::size_t windows = text.find("===== licenses/windows/");
    CHECK(dependencies != std::string::npos);
    CHECK(windows != std::string::npos);
    // DEPENDENCIES.md is a direct file of licenses, so it comes before the files in subfolders.
    CHECK(dependencies < windows);
    CHECK(text.find("===== licenses/windows/ONNXRUNTIME-LICENSE =====\n") != std::string::npos);
}

TEST(third_party_notices_executable_folder_is_found)
{
    CHECK(!executableFolder().empty());
}

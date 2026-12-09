#include "ThirdPartyNotices.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace telaviva {

namespace {

// Subfolders of licenses that are left out of the text, at any depth. Empty on Windows: the windows
// folder holds the Windows notices, so nothing is excluded. Kept as a constant so the rule is visible.
constexpr std::array<std::string_view, 0> kExcludedFolders{};

// Largest notice file that is read. Bigger files are skipped, so one stray large file cannot fill memory.
constexpr std::uintmax_t kMaxNoticeBytes = std::uintmax_t{4} * 1024 * 1024;

// One notice file, ready for the output.
struct Notice {
    // Path relative to the licenses folder with forward slashes, for example "rust/serde/LICENSE-MIT".
    std::string relativePath;
    // The relative path with ASCII letters lowercased; the sort key inside a group.
    std::string sortKey;
    // 0 for licenses/LICENSE, 1 for the other files directly in licenses/, 2 for files in subfolders.
    int group = 0;
    // The file text: valid UTF-8, without byte order mark and trailing whitespace. Never empty.
    std::string body;
};

// The byte at index as a non-negative int.
int byteAt(const std::string& bytes, std::size_t index)
{
    return static_cast<int>(static_cast<unsigned char>(bytes[index]));
}

// True when the bytes are well-formed UTF-8 (RFC 3629): no overlong forms, no surrogates and nothing
// above U+10FFFF. The code page is never guessed.
bool isValidUtf8(const std::string& bytes)
{
    const std::size_t size = bytes.size();
    std::size_t index = 0;
    while (index < size) {
        const int lead = byteAt(bytes, index);
        if (lead < 0x80) {
            ++index;
            continue;
        }
        // The length of the sequence, and the allowed range of its second byte.
        std::size_t length = 0;
        int secondMin = 0x80;
        int secondMax = 0xBF;
        if (lead >= 0xC2 && lead <= 0xDF) {
            length = 2;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            length = 3;
            if (lead == 0xE0) {
                secondMin = 0xA0;  // Rejects overlong forms.
            } else if (lead == 0xED) {
                secondMax = 0x9F;  // Rejects UTF-16 surrogates.
            }
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            length = 4;
            if (lead == 0xF0) {
                secondMin = 0x90;  // Rejects overlong forms.
            } else if (lead == 0xF4) {
                secondMax = 0x8F;  // Rejects code points above U+10FFFF.
            }
        } else {
            return false;
        }
        if (length > size - index) {
            return false;
        }
        for (std::size_t offset = 1; offset < length; ++offset) {
            const int next = byteAt(bytes, index + offset);
            const int low = offset == 1 ? secondMin : 0x80;
            const int high = offset == 1 ? secondMax : 0xBF;
            if (next < low || next > high) {
                return false;
            }
        }
        index += length;
    }
    return true;
}

// The code points of Unicode's White_Space property, the set that Swift's Character.isWhitespace uses.
bool isWhitespaceCodePoint(std::uint32_t codePoint)
{
    if (codePoint == 0x20 || (codePoint >= 0x09 && codePoint <= 0x0D)) {
        return true;
    }
    if (codePoint == 0x85 || codePoint == 0xA0 || codePoint == 0x1680) {
        return true;
    }
    if (codePoint >= 0x2000 && codePoint <= 0x200A) {
        return true;
    }
    return codePoint == 0x2028 || codePoint == 0x2029 || codePoint == 0x202F || codePoint == 0x205F ||
           codePoint == 0x3000;
}

// The index of the first byte of the character that ends at end (exclusive). The text is valid
// UTF-8, so a character has at most four bytes and its lead byte is at most three bytes back.
std::size_t startOfLastCharacter(const std::string& text, std::size_t end)
{
    std::size_t start = end - 1;
    std::size_t stepsBack = 0;
    while (stepsBack < 3 && start > 0 && (byteAt(text, start) & 0xC0) == 0x80) {
        --start;
        ++stepsBack;
    }
    return start;
}

// The code point of the valid UTF-8 character in [start, end).
std::uint32_t codePointOf(const std::string& text, std::size_t start, std::size_t end)
{
    const std::size_t length = end - start;
    const int lead = byteAt(text, start);
    if (length == 1) {
        return static_cast<std::uint32_t>(lead);
    }
    // The lead byte keeps 5, 4 or 3 payload bits for two, three or four byte characters.
    const int leadMask = length == 2 ? 0x1F : (length == 3 ? 0x0F : 0x07);
    std::uint32_t codePoint = static_cast<std::uint32_t>(lead & leadMask);
    for (std::size_t index = start + 1; index < end; ++index) {
        codePoint = (codePoint << 6) | static_cast<std::uint32_t>(byteAt(text, index) & 0x3F);
    }
    return codePoint;
}

// Removes trailing whitespace characters. Leading whitespace is kept, as in ThirdPartyNotices.swift.
void trimTrailingWhitespace(std::string& text)
{
    std::size_t end = text.size();
    while (end > 0) {
        const std::size_t start = startOfLastCharacter(text, end);
        if (!isWhitespaceCodePoint(codePointOf(text, start, end))) {
            break;
        }
        end = start;
    }
    text.resize(end);
}

// Removes a leading UTF-8 byte order mark, so it does not show as a stray character.
void stripByteOrderMark(std::string& text)
{
    if (text.size() >= 3 && byteAt(text, 0) == 0xEF && byteAt(text, 1) == 0xBB && byteAt(text, 2) == 0xBF) {
        text.erase(0, 3);
    }
}

// The string with ASCII letters lowercased. Other bytes are unchanged.
std::string asciiLowercase(std::string text)
{
    for (char& letter : text) {
        if (letter >= 'A' && letter <= 'Z') {
            letter = static_cast<char>(letter - 'A' + 'a');
        }
    }
    return text;
}

// The path as UTF-8. generic_u8string uses forward slashes, so the result is ready for a header.
std::string utf8Of(const std::filesystem::path& value)
{
    const auto text = value.generic_u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

// Reads a whole file as bytes. Returns false when it cannot be opened or read.
bool readFile(const std::filesystem::path& file, std::string& bytes)
{
    std::ifstream input(file, std::ios::binary);
    if (!input) {
        return false;
    }
    bytes.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    return !input.bad();
}

// The attributes of the entry itself. GetFileAttributesW does not follow a reparse point, so a symlink
// or junction is reported as itself. Returns INVALID_FILE_ATTRIBUTES on failure.
DWORD attributesOf(const std::filesystem::path& entry)
{
    return GetFileAttributesW(entry.c_str());
}

// True for a name that starts with a dot, or an entry with the hidden attribute.
bool isHidden(const std::string& name, DWORD attributes)
{
    return (!name.empty() && name.front() == '.') || (attributes & FILE_ATTRIBUTE_HIDDEN) != 0;
}

// True for a folder name listed in kExcludedFolders.
bool isExcludedFolder(const std::string& name)
{
    for (const std::string_view excluded : kExcludedFolders) {
        if (excluded == std::string_view(name)) {
            return true;
        }
    }
    return false;
}

// 0 for licenses/LICENSE, 1 for the other files directly in licenses/, 2 for files in subfolders.
int groupOf(const std::string& relativePath)
{
    if (relativePath == "LICENSE") {
        return 0;
    }
    return relativePath.find('/') == std::string::npos ? 1 : 2;
}

// Display order: by group, then by lowercased path, then by the exact path as a tie-break.
bool noticeOrder(const Notice& left, const Notice& right)
{
    if (left.group != right.group) {
        return left.group < right.group;
    }
    if (left.sortKey != right.sortKey) {
        return left.sortKey < right.sortKey;
    }
    return left.relativePath < right.relativePath;
}

// Fills notice from one file under licenses. Returns false when the file is skipped: larger than
// kMaxNoticeBytes, unreadable, not valid UTF-8, or empty or blank after the byte order mark and trailing
// whitespace are removed.
bool readNotice(const std::filesystem::path& file, const std::filesystem::path& licensesFolder, Notice& notice)
{
    // Relative to the walk's licenses folder, so no prefix is ever cut off a string.
    const std::string relativePath = utf8Of(file.lexically_relative(licensesFolder));
    if (relativePath.empty()) {
        return false;
    }
    // The size is checked before the read, so an oversized file is never loaded into memory.
    std::error_code sizeEc;
    const std::uintmax_t size = std::filesystem::file_size(file, sizeEc);
    if (sizeEc || size > kMaxNoticeBytes) {
        return false;
    }
    std::string bytes;
    if (!readFile(file, bytes) || !isValidUtf8(bytes)) {
        return false;
    }
    stripByteOrderMark(bytes);
    trimTrailingWhitespace(bytes);
    if (bytes.empty()) {
        return false;
    }
    notice.relativePath = relativePath;
    notice.sortKey = asciiLowercase(relativePath);
    notice.group = groupOf(relativePath);
    notice.body = std::move(bytes);
    return true;
}

// Walks the licenses folder and returns its notice files, unsorted. The folder is not resolved, so a
// root reached through a junction or a symlink gives the same paths as the real folder. Hidden folders,
// excluded folders and reparse points (symlinks and junctions) are not entered, and reparse point files
// are not read.
std::vector<Notice> collectNotices(const std::filesystem::path& licensesFolder)
{
    std::vector<Notice> notices;
    std::error_code ec;
    std::filesystem::recursive_directory_iterator walk(
        licensesFolder, std::filesystem::directory_options::skip_permission_denied, ec);
    if (ec) {
        return notices;
    }
    const std::filesystem::recursive_directory_iterator end;
    while (walk != end) {
        const std::filesystem::directory_entry& item = *walk;
        const std::filesystem::path& entry = item.path();
        const std::string name = utf8Of(entry.filename());
        const DWORD attributes = attributesOf(entry);
        const bool known = attributes != INVALID_FILE_ATTRIBUTES;
        const bool directory = known && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        const bool hidden = known && isHidden(name, attributes);
        const bool reparsePoint = known && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        // An entry whose attributes cannot be read is skipped with its subtree.
        const bool skipSubtree = !known || (directory && (hidden || reparsePoint || isExcludedFolder(name)));
        if (skipSubtree) {
            walk.disable_recursion_pending();
        }
        std::error_code typeEc;
        // A reparse point is never read, even when it is a file: a symlink to a file outside licenses would leak it.
        const bool regularFile =
            known && !hidden && !directory && !reparsePoint && item.is_regular_file(typeEc) && !typeEc;
        Notice notice;
        if (regularFile && readNotice(entry, licensesFolder, notice)) {
            notices.push_back(std::move(notice));
        }
        std::error_code stepEc;
        walk.increment(stepEc);
        if (stepEc) {
            break;
        }
    }
    return notices;
}

}  // namespace

std::string combinedText(const std::filesystem::path& root)
{
    if (root.empty()) {
        return {};
    }
    const std::filesystem::path licensesFolder = root / "licenses";
    std::error_code ec;
    if (!std::filesystem::is_directory(licensesFolder, ec)) {
        return {};
    }
    std::vector<Notice> notices = collectNotices(licensesFolder);
    std::sort(notices.begin(), notices.end(), noticeOrder);

    std::string text;
    for (const Notice& notice : notices) {
        text += "===== licenses/";
        text += notice.relativePath;
        text += " =====\n";
        text += notice.body;
        text += "\n\n";
    }
    return text;
}

std::filesystem::path executableFolder()
{
    // Start at MAX_PATH and double the buffer until the whole module path fits.
    constexpr std::size_t kMaxBufferLength = 65536;
    std::wstring buffer(static_cast<std::size_t>(MAX_PATH), L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return {};
        }
        // A result shorter than the buffer is complete; a result that fills it may have been truncated.
        if (static_cast<std::size_t>(length) < buffer.size()) {
            buffer.resize(static_cast<std::size_t>(length));
            return std::filesystem::path(buffer).parent_path();
        }
        if (buffer.size() >= kMaxBufferLength) {
            return {};
        }
        buffer.resize(buffer.size() * 2);
    }
}

std::string loadNotices()
{
    // combinedText returns "" for an empty path, so an unknown executable folder gives no text.
    // Any exception (for example bad_alloc) gives no text either, so the About page never fails on it.
    try {
        return combinedText(executableFolder());
    } catch (...) {
        return {};
    }
}

}  // namespace telaviva

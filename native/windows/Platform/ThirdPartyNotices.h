#pragma once
#include <filesystem>
#include <string>

namespace telaviva {

// Third-party notices for the Windows About page. The notices are the license texts that
// build-app.ps1 copies into the licenses folder next to TelaViva.exe.
// Everything here reads files: call it off the UI thread.

// The notices in the licenses folder of root, as one UTF-8 text. root is the folder that contains
// "licenses" (normally the executable folder). Returns "" when there is no licenses folder.
//
// Sections, in order: licenses/LICENSE first; then the other regular files directly in licenses/,
// sorted by name; then the files in subfolders, sorted by lowercased relative path. Each section is
// the header "===== <path with forward slashes> =====", a newline, the text with trailing whitespace
// removed, and a blank line. Hidden files and folders, reparse points (symlinks and junctions, which
// are neither followed nor read), files larger than 4 MiB, files that are not valid UTF-8, and empty
// or blank files are skipped. A leading UTF-8 byte order mark is removed. The sort uses ASCII case
// folding. File errors are skipped, not thrown.
std::string combinedText(const std::filesystem::path& root);

// The folder that contains the running executable, or an empty path when it cannot be found.
std::filesystem::path executableFolder();

// combinedText(executableFolder()), or "" when the executable folder is unknown or reading throws.
// Blocking file I/O: call it off the UI thread.
std::string loadNotices();

}  // namespace telaviva

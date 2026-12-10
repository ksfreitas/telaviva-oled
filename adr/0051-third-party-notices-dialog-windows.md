# ADR-0051: Third-party notices dialog on Windows

**Status:** Accepted
**Date:** 2026-12-08
**Feature:** third-party-notices-sheet-windows
**Spec:** [Archived spec](../specs/archived/third-party-notices-sheet-windows/spec.md)

## Context

On macOS the About page has a "Third-party components" row with a "Licenses…" button. The button used to reveal the notices folder in Finder, which looked empty; it now opens a sheet inside the app with the notice text. The Windows About page had no such row, so a user could not reach the licenses from the app. The licenses do ship with the Windows package: the build copies the `licenses\` folder next to `TelaViva.exe`, and the installer copies it to `%LOCALAPPDATA%\Programs\TelaVivaOLED\licenses\`. This is a new feature on Windows, not a fix. The owner scoped the macOS change to macOS only, which AGENTS.md allows; the Windows part was done on 2026-12-08 with equivalent behavior.

## Decision

- **Row and dialog.** The Windows About page has a "Third-party components" row, placed before the "Project" row, with a "Licenses…" button. The button opens a `ContentDialog` (`TelaViva/ThirdPartyNoticesDialog.xaml`), because WinUI 3 has no sheet and no find bar and the dialog is the equivalent control. The dialog is 600 DIPs wide, with a notices box of fixed height 200 DIPs (the dialog height follows its content), the title "Third-party components", an intro line, and Close as the default button.
- **Text.** A UI-free builder in `Platform/ThirdPartyNotices` (`combinedText(root)`, where `root` is the folder that holds `licenses\`) follows the macOS rules:
  - Order: `licenses/LICENSE` first; then the other files directly in `licenses\`, sorted by name; then the deeper files, sorted by lowercased relative path.
  - Each file becomes a section headed `===== <relative path, forward slashes> =====`, followed by its text with trailing whitespace trimmed; two newlines separate sections.
  - Hidden files, files that are not valid UTF-8, and empty or blank files are skipped. A UTF-8 byte order mark is stripped.
  - No folder is excluded; the excluded-folder list is an empty constant, so the rule is visible and testable.
  - A missing `licenses\` folder gives an empty text.
- **Loading.** `load()` finds the real `licenses\` folder and calls the builder. It runs on a background thread and posts the result back to the UI thread through the dispatcher, as `AboutPage` does. While loading, the dialog shows a small `ProgressRing` and "Loading…"; with empty text it shows "The notices files are not in this build."; otherwise it shows the text.
- **Text box and find.** The text is in a read-only, selectable `RichEditBox` in Consolas at about 11 pt, with no spell check and a vertical scroll bar. A find row above the box has a text field and Previous and Next buttons; Ctrl+F focuses it, and the search uses `ITextRange.FindText`.
- **Accessibility.** The text box is named by the dialog title, Close is reachable by keyboard, and Esc closes the dialog.
- **Strings.** The `about.thirdParty.*` keys and the find strings are in both `Resources.resw` files (en-US and pt-BR). The detail line names the components of the Windows build, taken from `licenses\DEPENDENCIES.md` and `licenses\windows\`.
- **Colors and sizes** come from the Windows column of [docs/styleguide.md](../docs/styleguide.md) and the existing theme resources, not from literal values.
- **Language change.** The row is rebuilt in `RefreshStrings`, and the dialog reads its strings when it opens, so the button keeps working after a language change.

No new dependency, no network use, and no change to the Rust core, `include/telaviva_core.h`, `api.md` or the settings schema. The notices are read from files the package already contains.

## Alternatives Considered

- **A virtualized `ListView` with one section per item, instead of `RichEditBox`.** Kept only as the fallback. The default is `RichEditBox`, provided its first open and its memory are measured on a real machine before it is accepted; in the fallback, selection works only within one section.
- **Shipping the dialog without the find row.** Not the default. The find row keeps the behavior equivalent to macOS; a smaller first version would leave the find item for later.
- **Leaving `YUNET-LICENSE` out of the Windows build.** Not decided here. The default includes everything in `licenses\`, including `RETINAFACE-LICENSE` and `YUNET-LICENSE`; excluding a file is a packaging decision, not part of the dialog.
- **Revealing the folder, as macOS did before its sheet.** Not chosen. The Windows part is meant to match macOS, which replaced the folder reveal with the in-app sheet.

## Consequences

- A user can read the notices from the app, without finding the folder on disk.
- The text follows the same header and trim rules as the macOS text, so the two read alike. The header paths differ because the packages differ: `ThirdPartyLicenses/...` on macOS and `licenses/...` on Windows.
- `Tests/third_party_notices.cpp` has 13 tests, and the `strings_keys.cpp` parity test passes. The Release build of the Windows solution and `tests.exe` pass. The real-tree case expects `licenses/DEPENDENCIES.md` first, not `licenses/LICENSE`, because the repository's `licenses\` folder has no `LICENSE`; the package copy adds it.
- Hand check on Windows 11 (the About page and the dialog in both themes and both languages, keyboard only, Narrator, an unzipped package, an installed copy, and a folder with no `licenses\`): Closed by the owner on 2026-12-08; the check was not run by the assistant.
- The spec asks that the first-open time and memory of the `RichEditBox` be measured on a real machine before it is accepted; no such measurement is recorded in the spec.

## Non-Obvious Constraints

- `Platform/` is UI-free. The builder and its tests include nothing from `Microsoft.UI`. `Platform.vcxproj` and `Tests.vcxproj` pick up new `*.cpp` and `*.h` files by wildcard; the dialog files are listed in `TelaViva.vcxproj`, as `CalibrationDialog` is.
- The builder walks the folder with `std::filesystem` and takes each relative path from the walk; it never cuts a prefix off an absolute path. A trailing separator on `root`, or a `root` reached through a junction, must give the same headers. The junction test is skipped with a visible message when the process cannot create one.
- Windows has no excluded folder. `DDC-LICENSE` and `SELFTEST-FRAME-LICENSE.txt` are macOS-only and are not copied by the Windows build, so the macOS exclusion of `windows/` has no Windows counterpart.
- Blocking file I/O never runs on the UI thread.
- `strings_keys.cpp` checks that both locales have the same keys and that no string uses "Mac" wording.

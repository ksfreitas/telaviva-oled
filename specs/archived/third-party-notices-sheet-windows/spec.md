# Chore: Third-party notices dialog on Windows (done on macOS and Windows; Windows hand check closed by the owner on 2026-12-08, not run by the assistant)

## Chore Description

On macOS, the About page has a "Third-party components" row with a **Licenses…** button. It used to reveal the notices folder in Finder, which opened the parent folder with the notices folder only highlighted, so it looked empty. It now opens a sheet inside the app with the text of the license notices (macOS work, uncommitted at the time of writing; see `CHANGELOG.md` 0.1.6 "Fixed").

Windows has **no** such row today. The Windows About page (`native/windows/TelaViva/AboutPage.xaml.cpp`) shows the version, a "Project" link, the credits and the update card, and nothing opens a licenses folder or shows any notice. The licenses do ship: `build-app.ps1` copies the repository `licenses\` tree and `LICENSE` into `licenses\` next to `TelaViva.exe`, and the installer copies it to `%LOCALAPPDATA%\Programs\TelaVivaOLED\licenses\`. A user cannot reach them from the app. So on Windows this is a new feature, not a fix.

The owner scoped the macOS change to macOS (AGENTS.md allows this when the owner scopes a task to one platform) and left Windows for later. This plan records what macOS does so that Windows gets equivalent behavior. The Windows tasks below were done on 2026-12-08; only the hand check (1.7) is closed (see Implementation Status). Closed by the owner on 2026-12-08; the check was not run by the assistant.

What the macOS implementation does (the reference; read these files first):

- `native/macos/TelaViva/ThirdPartyNotices.swift` (111 lines, SwiftUI-free): builds one text from the notice files.
  - Order: the app `LICENSE` first; then the files at the top of the notices folder, sorted by name; then the top files of `licenses/`; then the deeper files, sorted by the lowercased relative path.
  - Each file becomes a section: `===== <path relative to the resources folder> =====`, a newline, the text with trailing whitespace trimmed (leading whitespace kept), and a blank line.
  - It skips hidden files, files that are not valid UTF-8 and empty or blank files. It excludes the `windows/` folder (the macOS build copies it by accident of copying all of `licenses/`).
  - It walks with `FileManager.enumerator(atPath:)` and relative components, never URL prefix arithmetic. A URL-based walk returned `/private/var/...` paths for a `/var/...` base and cut the headers wrong; the same would break an app reached through a symlink.
  - A missing folder keeps only the `LICENSE`; an empty folder gives an empty text; the caller shows "missing" for an empty text.
- `native/macos/TelaViva/ThirdPartyNoticesSheet.swift` (107 lines): the sheet. 600 x 460 pt; title 13 pt bold; an 11 pt secondary intro; a rounded box (radius 8, quaternary fill) with the text; a Close button as the default button.
  - The text loads off the main thread when the sheet appears. While loading it shows a small spinner and "Loading…"; with no notices it shows "The notices files are not in this build."; otherwise a read-only, selectable, monospaced 11 pt text with the find bar.
- `AboutView.swift`: the "Licenses…" button opens the sheet; accessibility hint `about.thirdParty.hint`.
- `Localization.swift`: `about.thirdParty.title`, `.detail`, `.licenses`, `.intro`, `.hint`, `.close`, `.missing`, `.loading` in en-US and pt-BR (the last five were added with the sheet).
- Tests: `native/macos/Tests/ThirdPartyNoticesTests.swift` (176 lines, 10 cases: documented order, exact header, excluded `windows/` and nested licenses, hidden and non-UTF-8 files, empty and blank files, trimming and section spacing, missing folder, empty folder, bundle without the folder, resources folder reached through a symlink) and `tools/tests/test-third-party-notices.sh`, run by `.github/workflows/macos.yml`.
- Docs: `docs/styleguide.md` (About anatomy, the copy rule for "Licenses…", the "Notices sheet" row of the platform mapping table, whose Windows column was filled in on 2026-12-08), `docs/user-guide.md:35`, `CHANGELOG.md` 0.1.6 "Fixed", `ARCHITECTURE.md`, ADR 0046.

What differs on Windows (found by reading the repository, not assumed):

- **Where the files are.** There is no `ThirdPartyLicenses` folder. The notices are in `licenses\` next to the executable: `licenses\LICENSE`, `licenses\README.md`, `licenses\DEPENDENCIES.md`, `licenses\inference\` (ONNX Runtime notices, `PROVENANCE.md`, `RETINAFACE-LICENSE` for the model the Windows package ships, and `YUNET-LICENSE`, which still ships because the whole tree is copied and YuNet stays in the code as the benchmark baseline), `licenses\rust\` (39 crate folders) and `licenses\windows\` (ONNX Runtime and DirectML notices, Windows App SDK license and notice). `build-app.ps1:199-204` copies the tree with no exclusions and `Install-TelaVivaOLED.ps1:60-75` copies it recursively.
- **Nothing to exclude.** On macOS the excluded folder is `windows/`. On Windows the `windows\` folder is exactly what belongs there, and the source `licenses/` has no macOS-only folder. `DDC-LICENSE` and `SELFTEST-FRAME-LICENSE.txt` are macOS-only and are not copied by the Windows build.
- **Different layout, same text.** The header path is relative to the folder that holds `licenses\`, with forward slashes, so a section is `===== licenses/rust/serde/LICENSE-MIT =====` on Windows. Order: `licenses/LICENSE` first, then the other files directly in `licenses\` by name, then the deeper files by lowercased relative path.
- **UI.** WinUI 3 has no sheet and no find bar. The equivalent is a `ContentDialog`, as `CalibrationDialog.xaml` and the dialog in `GeneralPage.xaml.cpp:413` already are, with a read-only text control and a small find row of our own.

## Relevant Files

- `native/macos/TelaViva/ThirdPartyNotices.swift`, `ThirdPartyNoticesSheet.swift`, `AboutView.swift`, `Localization.swift`, `native/macos/Tests/ThirdPartyNoticesTests.swift`, `tools/tests/test-third-party-notices.sh`: the macOS reference, described above. Read only.
- `native/windows/TelaViva/AboutPage.xaml.cpp` (rows built in `RefreshStrings`, now lines ~161-213; the "Project" row, now the project site row at 212-213, is the model for a new row), `AboutPage.xaml.h`, `AboutPage.xaml`: add the "Third-party components" row with the "Licenses…" button.
- `native/windows/TelaViva/CalibrationDialog.xaml` and `.xaml.cpp`, `GeneralPage.xaml.cpp:413-421`: how this app builds and shows a `ContentDialog` (`XamlRoot`, close button text, `ShowAsync`).
- `native/windows/TelaViva/Host/Strings.h`, `Strings.cpp`, `Strings/en-US/Resources.resw`, `Strings/pt-BR/Resources.resw`: string keys (dotted, flat, `about.<area>.<item>`; a missing key shows as `[key]`). `native/windows/Tests/strings_keys.cpp`: locale key parity and the no-"Mac"-wording check.
- `native/windows/Platform/Platform.vcxproj` (wildcard `*.cpp` and `*.h`, `TreatWarningAsError`, no `Microsoft.UI` includes) and `native/windows/Tests/Tests.vcxproj` (wildcard `*.cpp`): a new file in either folder is picked up without editing the project.
- `native/windows/Platform/AppPaths.h` and `.cpp`: **read first.** `AppPaths` has a `defaultRoot()`; confirm whether it is the data root and not the install folder, and how the other Platform code finds the executable folder (`GetModuleFileNameW`), before choosing how to find `licenses\`. Do not invent a location.
- `native/windows/Tests/update_checker.cpp` and `keep_awake.cpp`, `TestHarness.h`, `TestMain.cpp`: how a UI-free test is written with the custom harness (`TEST(name)`, `CHECK`, `CHECK_EQ`; `tests.exe <substring>` runs a subset, `--list` lists).
- `packaging/windows/build-app.ps1`, `Install-TelaVivaOLED.ps1`, `README.md`: confirm the `licenses\` layout the dialog reads (no change expected).
- `docs/styleguide.md` (About anatomy line ~132, copy rule ~138, "Notices sheet" row ~194 (its Windows column was filled in on 2026-12-08); read the Windows tokens before choosing brushes and sizes), `docs/user-guide.md:35`, `CHANGELOG.md`, `ARCHITECTURE.md`, `adr/0046-visual-language-and-styleguide.md`: documentation, updated on 2026-12-08 with the Windows part.
- `.github/workflows/windows.yml` (lines 193-216 build and run `tests.exe`): no change expected; the new test file is built and run by the existing steps.

### New Files

- `native/windows/Platform/ThirdPartyNotices.h` and `.cpp`: UI-free, `telaviva` namespace like the other Platform files. A pure function from a notices root folder to the combined UTF-8 text, plus a thin `load()` that finds the real `licenses\` folder.
- `native/windows/TelaViva/ThirdPartyNoticesDialog.xaml`, `.xaml.h`, `.xaml.cpp`: the `ContentDialog`, modeled on `CalibrationDialog.*` (add them to `TelaViva.vcxproj` the way that dialog is listed).
- `native/windows/Tests/third_party_notices.cpp`: the cases below.

## Step by Step Tasks

### 1. Read before writing

- Read the macOS reference files listed above, `AppPaths.*`, `CalibrationDialog.*`, `AboutPage.xaml.cpp` and `docs/styleguide.md` (Windows tokens). Confirm where `licenses\` is at run time, both for the zip layout and for the installed layout, and for a debug build run from `native\windows\build\x64\...` (it may have no `licenses\` folder; the dialog must show "missing" then, not fail).

### 2. Pure text builder (`Platform/ThirdPartyNotices.{h,cpp}`)

- `combinedText(root)` where `root` is the folder that contains `licenses\`: the same rules as `ThirdPartyNotices.swift`, with the Windows layout above. Order: `licenses/LICENSE`; the other files directly in `licenses/` sorted by name; then the deeper files sorted by lowercased relative path.
- Header `===== <relative path, forward slashes> =====`, text with trailing whitespace trimmed, then two newlines between sections. Same bytes as macOS for the same file, so the two outputs read alike, except that Windows also strips a UTF-8 byte order mark (Clarification 4).
- Skip hidden files (name starting with `.` or the `FILE_ATTRIBUTE_HIDDEN` attribute), files that are not valid UTF-8 (validate; do not guess a code page), and empty or blank files. Excluded folders: none (make it a constant list, empty, so the rule is visible and testable).
- Walk with `std::filesystem` and compute each relative path from the walk, never by cutting a string prefix off an absolute path. A trailing separator on `root`, or `root` given through a junction or a symlink, must give the same headers.
- A missing `licenses\` folder gives an empty string, because `LICENSE` is inside that folder too; the dialog then shows the missing text.
- `load()` finds the folder as decided in task 1 and calls the builder. It does blocking file I/O, so the caller runs it off the UI thread.

### 3. Dialog (`ThirdPartyNoticesDialog.*`)

- A `ContentDialog` 600 DIPs wide (`MinWidth` and `MaxWidth` 600 in `ThirdPartyNoticesDialog.xaml`); the notices box has a fixed height of 200 DIPs and the dialog height follows its content. Title "Third-party components" as the dialog title; an intro line in the secondary text brush; a bordered box with the text; a Close button as the default button (`CloseButtonText`, `DefaultButton(Close)`).
- Load the text on a background thread when the dialog opens and post it back to the UI thread with the dispatcher pattern `AboutPage` already uses. While loading: a `ProgressRing` (small) and "Loading…". Empty text: "The notices files are not in this build." Otherwise: the text.
- Text control: read-only and selectable, monospaced (Consolas), about 11 pt, no spell check, with a vertical scroll bar. See Clarification Needed 1 for the control (about 745 KB of text on macOS; the Windows tree is similar).
- Find: a find row above the box (a text field plus Previous and Next, and Ctrl+F focuses it), because the macOS text view has the find bar and the rule is equivalent behavior. Default engine: `RichEditBox` and `ITextRange.FindText`.
- Colors, radius and spacing come from the Windows column of `docs/styleguide.md` and the existing theme resources, not from literal values.
- Accessibility: the box has an `AutomationProperties.Name` of the title; the Close button is reachable by keyboard; Esc closes. Check with Narrator by hand.

### 4. About page row

- In `AboutPage::RefreshStrings`, add the row "Third-party components" (`about.thirdParty.title`) with its detail (`about.thirdParty.detail`) and a "Licenses…" button (`about.thirdParty.licenses`), built with `MakeSettingRow` like the "Project" row. Place it in the same order as macOS: the "About" section has "Third-party components" then "Project". The button opens the dialog with `XamlRoot` set (see `GeneralPage.xaml.cpp:413-421`).
- `AutomationProperties` name on the button and `HelpText` from `about.thirdParty.hint`.
- The button keeps working after a language change: the row is rebuilt in `RefreshStrings`, and the dialog takes its strings from `Str` when it opens.

### 5. Strings

- Add to both `Resources.resw` files: `about.thirdParty.title`, `.detail`, `.licenses`, `.intro`, `.hint`, `.close`, `.missing`, `.loading`, and the find strings (`.find`, `.findNext`, `.findPrevious`, `.noMatch`). Use the macOS wording for the shared ones (en-US "Third-party components", "Licenses…", "Close", "Loading…", "The notices files are not in this build."; pt-BR "Componentes de terceiros", "Licenças…", "Fechar", "Carregando…", "Os arquivos de avisos não estão nesta versão."; copy the intro and hint from `Localization.swift`).
- `about.thirdParty.detail` lists the components of the Windows build (macOS lists its own); take the names from `licenses\DEPENDENCIES.md` and `licenses\windows\`, not from the macOS string.
- The `strings_keys.cpp` parity test must still pass; no "Mac" wording.

### 6. Tests (`Tests/third_party_notices.cpp`)

- The same cases as `ThirdPartyNoticesTests.swift`, adapted: documented order; exact header; hidden files and files that are not UTF-8 skipped; empty and blank files skipped; trimming and section spacing; nested licenses included; missing folder keeps only `LICENSE`; empty folder gives empty text; a root with a trailing separator and a root reached through a junction give the same headers (create the junction in the test, and skip the case with a visible message when the process may not create one).
- Use a temporary folder created and removed by the test. UI-free: do not include anything from `Microsoft.UI`.
- Add a case that runs the builder on the real `licenses\` tree of the repository (the path from `TELAVIVA_TEST_FIXTURES`'s sibling or the repo root, as other tests locate files) and checks that it starts with the `LICENSE` header and contains the ONNX Runtime and `windows/` notices.

### 7. Documentation

- `docs/styleguide.md`: About anatomy; fill the Windows column of the "Notices sheet" row (a `ContentDialog`, size, find row, Close default); keep the copy-table row.
- `docs/user-guide.md:35`: the Windows sentence lists the About items; add Licenses… and say that it opens a window inside the app.
- `CHANGELOG.md`: an "Added" bullet for Windows in the version that ships it. Change the 0.1.6 "Fixed" bullet's "Windows is unchanged" wording only if Windows ships in the same version.
- `ARCHITECTURE.md` and `adr/0046-visual-language-and-styleguide.md`: remove the "macOS only for now" wording about this sheet.

### 8. Run the Validation Commands

Run everything below on a Windows 11 x64 machine, then open the built app and check the About page by hand (light and dark theme, en-US and pt-BR, keyboard only, Narrator).

## Validation Commands

Run in `native\windows` or from the repository root on Windows (not buildable on this Mac; the earlier Windows work was written the same way and marked as not built or run here):

- `pwsh scripts/build-windows.ps1` (the one-command build), or `msbuild native\windows\TelaViva.sln /restore /p:Configuration=Release /p:Platform=x64`.
- `native\windows\build\x64\Release\tests.exe third_party_notices` for the new cases, then `tests.exe` with no arguments for the whole suite (set `TELAVIVA_TEST_FIXTURES` and add `native\windows\build\rust` to `PATH`, as `.github/workflows/windows.yml` does).
- `cargo test --workspace --all-targets --locked`, to show nothing outside the shell changed.
- `pwsh packaging/windows/build-app.ps1`, then open the built app from the output folder and from the unzipped package: **Licenses…** shows the notices, starting with `===== licenses/LICENSE =====`, and the Rust and ONNX Runtime sections follow. Run it from a folder with no `licenses\` and check that the "missing" text shows.
- `grep -rn "about.thirdParty" native/windows/TelaViva/Strings` shows the same keys in both `Resources.resw` files.

## Clarification Needed

1. **Text control.** A `RichEditBox` (read-only) handles a large text better than a `TextBox` and supports `ITextRange.FindText`, so it is the default. If it is too slow or too heavy for about 750 KB on the owner's hardware, the fallback is a virtualized `ListView` with one section per item (selection then works within one section). Default: `RichEditBox`; measure the first open and the memory on a real machine before accepting it. Closed by the owner on 2026-12-08; the check was not run by the assistant.
2. **Find.** WinUI has no find bar, so Windows needs its own find row (task 3). Default: include it, because the rule is equivalent behavior. If the owner prefers a smaller first version, ship the dialog without it and keep the item open.
3. **What to include.** Default: everything in `licenses\`, with no exclusions. That includes `RETINAFACE-LICENSE`, for the RetinaFace model the Windows package ships, and `YUNET-LICENSE`, which still ships although YuNet is only the benchmark baseline. Alternative: leave `YUNET-LICENSE` out in the Windows build script. This is a packaging decision, not part of the dialog.
4. **Byte order mark.** Default: strip a UTF-8 BOM from a notice file so it does not show as a stray character; macOS has no such case in the current files, so this is a guard, not a measured need.
5. **Version.** Default: ship it with the Windows release that follows 0.1.6, as an "Added" bullet, not under "Fixed".

## Implementation Status

- [x] macOS: the sheet, the loader, tests and documentation are done in the working tree (uncommitted when this plan was written).
- [x] 1. Windows: closed. The Windows work was done on 2026-12-08 (items 1.1 to 1.6); only the hand check (1.7) was left and is closed. Closed by the owner on 2026-12-08; the check was not run by the assistant. Checks:
  - [x] 1.1 `Platform/ThirdPartyNotices.{h,cpp}`: the builder and `load()`, following the rules in task 2. Done 2026-12-08 on Windows: a UTF-8 BOM is stripped; no folder is excluded, so the whole `licenses\` tree is read (Clarification 3 and 4).
  - [x] 1.2 `TelaViva/ThirdPartyNoticesDialog.{xaml,xaml.h,xaml.cpp}`, added to `TelaViva.vcxproj`: the dialog of task 3 with loading, missing and text states, and the find row. Done 2026-12-08 on Windows: the dialog is in `TelaViva.vcxproj`; the text control is `RichEditBox` and the find row is included (Clarification 1 and 2).
  - [x] 1.3 `AboutPage.xaml.cpp`: the "Third-party components" row with "Licenses…" and its accessibility name and hint. Done 2026-12-08 on Windows: the row is on the About page, with the name and hint on the button; the button opens the dialog.
  - [x] 1.4 Both `Resources.resw` files: the `about.thirdParty.*` keys and the find strings; `strings_keys.cpp` still passes. Done 2026-12-08 on Windows: the keys and find strings are in both files; `tests.exe` passes, including `strings_keys.cpp`.
  - [x] 1.5 `Tests/third_party_notices.cpp` with the cases of task 6. Done 2026-12-08 on Windows: 13 tests; `tests.exe` passes. The real-tree case expects `licenses/DEPENDENCIES.md` first, not `licenses/LICENSE`, because the repository's `licenses\` folder has no `LICENSE` (the package copy adds it).
  - [x] 1.6 Documentation of task 7: `docs/styleguide.md` (Windows column of "Notices sheet"), `docs/user-guide.md`, `CHANGELOG.md`, `ARCHITECTURE.md`, ADR 0046. Done 2026-12-08 on Windows: the documentation of task 7.
  - [x] 1.7 Hand check on Windows 11: the About page and the dialog in both themes and both languages, keyboard only, Narrator, an unzipped package and an installed copy, and a folder with no `licenses\`. Not run: the Release build of the Windows solution and `tests.exe` pass, but no visual, Narrator or installed-package check was run. Closed by the owner on 2026-12-08; the check was not run by the assistant.

## Notes

- No new dependency, no network use, no change to the Rust core, `include/telaviva_core.h`, `api.md` or the settings schema. The notices are read from files already in the package. AGENTS.md: the app's only network request stays the update check.
- The macOS and Windows texts read alike on purpose (same header and trim rules), but the paths in the headers differ because the packages differ: `ThirdPartyLicenses/...` and `LICENSE` on macOS, `licenses/...` on Windows.
- Blocking file I/O never runs on the UI thread on either platform: the macOS sheet uses a detached task; Windows uses a background thread and the dispatcher.
- The macOS git state when this was written: the notices files are untracked and `CHANGELOG.md` already carries the macOS "Fixed" bullet.

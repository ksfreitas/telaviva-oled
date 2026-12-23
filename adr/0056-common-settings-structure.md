# ADR 0056: One Settings structure on macOS and Windows

- Status: Accepted; hardware check pending
- Date: 2026-12-23
- Feature: detection confidence setting and Settings parity (`specs/detection-sensitivity-and-settings-parity/`)

## Context

The two shells were written at different times. Settings had five pages on Windows and six on macOS, the same row could be on different pages, and the same setting could have a different control, name or explanation. The window minimum, the popup content and the icon menu also differed. No check compared the two interfaces, so each change could add a difference.

## Decision

- **Pages.** Both shells have General, Protection, Keyboard, Automatic brightness, Advanced and About, with the same sections in the same order. The camera rows are on Advanced, and the protection sections are on Protection. The structure follows macOS.
- **Window.** The default size is 1100 x 800 and the minimum is 760 x 560. On macOS both are limited to the usable area of the screen. This replaces the 900 x 720 default of [ADR 0047](0047-resizable-macos-settings-window.md) and the 640 x 480 minimum of [ADR 0050](0050-windows-layout-from-design-board.md).
- **Controls, popup and icon menu.** The same setting uses the same kind of control. The popup shows the same information and actions in the same order, and the icon has a menu with Settings, About and Quit on both.
- **Texts.** A row that exists on both has the same text. Differences stay only for texts that name a platform, its hardware or the system's own wording.
- **Look.** Each shell keeps its native appearance, sidebar width and controls. Only macOS shows keyboard shortcuts in the popup footer.
- **Check.** `crates/telaviva-core/tests/ui_parity.rs` reads the macOS string catalog and navigation and both Windows resource files and navigation. It fails on a different page order, on a shared text that differs without being in its allowed list, and on an allowed entry that no longer differs. It runs with `cargo test`, so both CI workflows run it.

## Alternatives

- Keep each shell's structure and only document the differences. Rejected: the owner asked for one structure, and a document does not stop new differences.
- Follow the Windows structure. Rejected: it has fewer pages and a long General page.
- One string catalog for both shells. Not chosen: it changes how both builds load texts, for a problem that a test solves.
- A shared user interface toolkit. Rejected by [ADR 0001](0001-native-shell-and-rust-core.md).

## Consequences

- A change to a shared text must change both platforms, or add a line with the reason to the allowed list.
- The test reads source files, so a change in how the pages or texts are declared can require a change in the test.
- Windows users find the protection settings on a new page. Setting keys do not change, so nothing is migrated.
- The visual details that the test cannot see (spacing, control kind, popup content) stay a manual check, recorded in `docs/styleguide.md`.

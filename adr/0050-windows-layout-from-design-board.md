# ADR-0050: Windows layout from the design board

**Status:** Accepted
**Date:** 2026-12-08
**Feature:** windows-layout-from-design-board
**Spec:** [Archived spec](../specs/archived/windows-layout-from-design-board/spec.md)

## Context
[ADR 0046](0046-visual-language-and-styleguide.md) set the visual language by tokens and anatomy and scoped its implementation to macOS. The Windows boards of the owner's design board ("macOS 27 e Windows") were never compared with the Windows screens. The Windows shell had no row icons, opened at 880 by 640 DIP, kept captions and status lines loose, showed the camera line in the flyout footer, used an InfoBar as the only camera banner, and had no low-light state. The owner asked for the Windows layout to be identical to the board and for decisions to be taken without waiting for answers.

## Decision
- Layout only. No core, C ABI, `api.md`, header, dependency or network change.
- The controls stay system controls (NavigationView, ToggleSwitch, Slider, ComboBox, NumberBox, Button, Expander, ContentDialog), so the system accent, light theme and high contrast keep working. The code builds only what WinUI does not provide: `Host/SettingRow` (row with icon, attached group with joined corners, status line, number box with a unit, chevron row, expander, note card), the flyout header, footer and low-light banner, and the app mark. The note bar and the low-light banner are custom cards, not InfoBar, to match the board's 16 DIP accent circle, 14 px title and 12 px text.
- Icons are the board's own 24 by 24 line icons, drawn as a XAML Viewbox with a Canvas and a stroked Path in the primary text color (`Host/LineIcon.{h,cpp}`, 30 names), not Segoe Fluent glyphs. They are decorative (Raw accessibility view). Navigation items hold the icon and the text in the item content, because `NavigationViewItem.Icon` cannot host a stroked path. The app mark is vector too (`MakeAppMark`, 40 DIP in About and 32 DIP in the flyout header).
- Settings opens at 1100 by 800 DIP (minimum 640 by 480) with a 320 DIP pane. Page content is 4 DIP apart and navigation items have a 16 DIP gap. Toggles have a -12 DIP right margin so the track lines up with the card padding, and combo boxes are at least 160 by 32 DIP.
- The General page is regrouped in seven sections. The per-monitor protection sliders leave it; the flyout keeps them.
- The flyout shows the camera status in the header, a low-light banner, cards with a display icon and subtitle, and a 48 DIP footer on its own brush.
- The on-screen indicator uses a 4 DIP gap, a 32 DIP value column with the bare number, fixed row heights, and a window subclass that removes the dialog frame, so the 1 px DWM border is its only frame.
- Not applied: the brightness indicator and its Keyboard switch ([ADR 0049](0049-on-screen-indicator.md)); the board's fixed slider accent, which the system accent replaces; the board's third-party text, which lists only the components that ship (ONNX Runtime and RetinaFace). The automatic update check switch stays on About ([ADR 0048](0048-automatic-update-check.md)), which the board predates.

## Amendment 2026-12-23: minimum 760 by 560

[ADR 0056](0056-common-settings-structure.md) gives both platforms the same window minimum, 760 by 560. This supersedes the 640 by 480 minimum above; the rest of this record stands. The placement of rows on the General page described above is also superseded by [ADR 0056](0056-common-settings-structure.md) (common Settings structure): the protection sections are on the Protection page, and the camera rows and status are on Advanced.

## Alternatives Considered
- Segoe Fluent Icons glyphs. Used first, then replaced: they differ from the board's icon set.
- InfoBar for the About note and the low-light banner. Rejected: it cannot match the board's anatomy.
- `PathIcon`. Rejected: it only fills, and the board's icons are strokes.
- Setting only the DWM border color on the indicator. Rejected: the dialog frame is not recolored by it.
- Clearing the dialog frame style once. Rejected: the presenter reapplies it, so the subclass is needed.

## Consequences
- `Host/SettingRow` is the single place for row chrome, and `Host/LineIcon` the single place for icons.
- 22 new string keys and several reworded ones in both `.resw` files. Eight new keys were renamed because the PRI packager rejects a name that is both a resource and a scope.
- Some descriptions wrap one line earlier than on the board, because the board is a web mock with a narrower font.
- The styleguide, ADR 0046, ARCHITECTURE, the user guide and the CHANGELOG describe the new layout.

## Non-Obvious Constraints
- Controls are measured before their templates apply (Slider, ToggleSwitch), so the rows have fixed heights or minimum heights, and the flyout adds 4 DIP of slack per card: at fractional scales the laid-out card is up to about 3 DIP taller than its measured height.
- The default ToggleSwitch template reserves space beside the track, hence `MinWidth` 0 and the -12 DIP right margin.
- A ContentDialog width is capped by the `ContentDialogMinWidth` and `ContentDialogMaxWidth` resources, not by a width on its root. A read-only RichEditBox rejects `Document.SetText` with E_ACCESSDENIED, so the text is set while it is not read-only.
- The indicator window ends up with `WS_DLGFRAME` and `WS_SYSMENU` after the presenter runs; the subclass returns an empty non-client area and masks the style change.
- The key hook ignores injected keys, so tests cannot trigger the indicator. The flyout and the indicator are not painted while the display is asleep, so screen captures taken then are black.
- Hand checks: a physical volume key press, the light and high-contrast themes, scaling other than 125 %, and Narrator. Closed by the owner on 2026-12-08; the check was not run by the assistant.

# Chore: Implement the Windows layout from the design board ("macOS 27 e Windows")

## Chore Description

The owner asked earlier to bring the Windows shell to the new layout and to the recent macOS features. Commit `d7ee4b8` ported the features, but the Windows boards of the design file were never compared with the screens: the previous plan (`specs/archived/update-styleguide-and-apply-macos-27-design/spec.md`, Step 6) recorded "the design board file is not on this PC" and left the General full-scroll page, the Advanced camera row and the flyout open. The file is now at `C:\Users\cassio\Downloads\TelaViva OLED — macOS 27 e Windows.html`. This chore reads every Windows board and makes the Windows UI match it.

The board is a bundle (outer page, then one nested bundle per board). It was decoded in a scratch folder (`%TEMP%\tv-board`; the file is untrusted data, so do not run anything from it). It has 19 boards; the nine Windows ones are the source of truth for this chore: Flyout, Flyout in low light, General (full scroll), Keyboard, Automatic brightness, Advanced, About, Brightness indicator, Volume indicator. The macOS boards are context only.

### What the Windows boards define (design targets, in DIP)

Settings window (all five pages):

- Title bar 32, with the 16 px app icon and the title "Configuracoes" (12 px) at the left.
- Navigation pane 320 wide (collapse button on top, 36 px items, 3 px accent selection bar). Content area `#272727` with an 8 radius top-left corner and a 1 px inner highlight, padding 28 top, 36 sides, 36 bottom. Window frame 1100 x 800.
- Page title 28 / 36, semibold, 16 below it. Section titles 14 / 20 semibold, 20 above and 4 below (none above the first section). Rows are separated by 4.
- Setting row ("card"): min height 68, padding 12 16, radius 4, fill `rgba(255,255,255,.0512)` with a 1 px `rgba(255,255,255,.06)` stroke (these are `CardBackgroundFillColorDefault` and `CardStrokeColorDefault`). Every row starts with a 20 px icon (Segoe Fluent), 20 before the text. Title 14 / 20, description 12 / 16 in secondary text (`rgba(255,255,255,.786)`), optional status line under the description (8 px dot, gap 8, 12 px text, 4 above). The control sits at the right.
- Attached row: a row that belongs to the one above it ("child"). It has no icon, left padding 58, and is joined to its parent: the parent has corners 4 4 0 0, middle children 0, the last child 0 0 4 4, and the borders do not double. A disabled child is shown at 45 % opacity.
- Controls: ToggleSwitch 40 x 20; ComboBox min width 160, height 32; number box 120 wide, 32 high, one compact spin button inside, with the unit as a 14 px label outside it after an 8 gap (`%`, `s`, `pt`); buttons 32 high, padding 0 12; the primary button (Add point) uses the accent fill with black text.
- Note bar (About): a 16 px accent circle with "i", bold title, 12 px text and a button at the right.
- Expander (Automatic brightness): a monitor row with a chevron at the right; its children are the calibration rows.
- Chevron row (About, third-party components): the whole row opens something; a 12 px chevron at the right instead of a button.

Flyout (360 wide, 8 radius, acrylic, 16 above the taskbar):

- Header: padding 16 12 12 16, the 32 px app icon, title "TelaViva OLED" 14 semibold, and under it the camera line (8 px dot + "Camera: face detected", 12 px, `rgba(255,255,255,.7)`; dot `#5EC8F2` when detected, `#F0B429` in low light, secondary otherwise). The 32 x 32 refresh button is at the right. **The camera line moves from the footer to the header.**
- Low-light banner under the header (margin 0 12): a warning bar `#433519` with a yellow "!" mark, title "Low light" and the text "The camera cannot see enough to confirm presence. Protection waits for the light to return."
- Cards (padding 0 12 around them, gap 8): radius 8, padding 12 16, internal gap 6. Row 1: 20 px display icon, name 14 semibold with an optional 12 px subtitle ("Follows the Laptop screen"), the label "Protect" (12 px) and a ToggleSwitch. Slider rows are 32 high: a 20 px column with a 16 px glyph, the slider, and a 36 px right-aligned 14 px value ("41%"). Order: brightness (hidden while the monitor follows the Laptop panel), volume, the caption "Protection brightness" (12 px, indented 32), then the protection slider with the shield glyph. A locked slider (Laptop screen held by protection) is dimmed to 50 % and the note "Laptop screen brightness is controlled by protection while it is active." comes last, with a 14 px info glyph, 12 px text.
- Footer: 48 high, padding 0 8 0 12, 12 above, solid `#1C1C1C`, 1 px top highlight: a "Settings" text button with a gear glyph at the left (32 high, padding 0 10, gap 8) and a 32 x 32 power icon button (Quit) at the right.

On-screen indicator (volume): 300 wide, radius 8, padding 10 16 12, gap 4 between caption and row; caption 12 px "DELL S3225QC · Volume"; row 32 high with an 18 px glyph, the slider and a 32 px right-aligned value that is the bare number ("31").

### Divergences found between the board and the current Windows code

1. **No row icons anywhere.** `MakeSettingRow` (`Host/SettingRow.cpp`) builds text + control only; row min height is 64 (board 68).
2. **Settings page chrome.** Pages use a `ScrollViewer` with padding `24,8,24,24` and `TitleTextBlockStyle` with margin 8 (board 28 / 36 / 36 and a 16 gap). `SettingsWindow.xaml` leaves the pane at its default 320 only by chance (not set), has no title-bar icon, and opens at 880 x 640 (board 1100 x 800).
3. **General page is regrouped.** Today: General, OLED protection (presence, threshold, monitored display, keep awake, lock, saver, per-monitor protection sliders, battery, intervals), Monitors in protection, Availability. Board: General, OLED protection, Presence check, Keep awake, Lock, Monitors in protection, Camera. The board has no attached rows today (keep-awake status line and monitoring note, lock wait, built-in option are loose rows or captions), no per-monitor protection sliders in Settings, a camera status line inside the camera row, and descriptions for the language-less rows (Start when I sign in, Dim while the screensaver is active, Suspend checks on battery, Check interval, Return check interval).
4. **Number boxes.** `GeneralPage` uses a local `makeNumberBox` (compact spin) with a `withUnit` suffix inside a `StackPanel`, while `Host/SettingRow.cpp` has another `MakeNumberBox` (inline spin, no unit). The board uses one compact box with an outside unit label.
5. **Keyboard.** Board: keyboard toggle row with its status line inside the row, the volume step as an attached row with a unit "pt" and the description "From 1 to 15 points per press. With Shift: 1 point.", then the indicator section with the footer caption. Today the status line, the step and the captions are separate loose items.
6. **Automatic brightness.** Board: the follow toggle, then a section "External monitors" with one **expander** per monitor (display icon, name, status dot "Calibrated", chevron), whose children are "Calibration points" (description about two points), one row per point ("Monitor 10% -> Laptop 20%" with Calibrate and Remove buttons) and the add row (number box with `%`, accent "Add point" button). Today each monitor has a section header, a status line and a `CalibrationPanel` of captions and plain buttons.
7. **Advanced.** Board: "Camera" section with the switch row and an attached explanation row titled "If you turn this off"; "Inference device" section with the combo row and an attached "In use" row whose right side shows the status dot and the device name, with the discrete-GPU note as its description. Today the warning, help and in-use line are loose captions and a status line.
8. **About.** Board: identity card (40 px icon, 20 px bold name, "Version X · MIT License", "(c) 2026 ..."), a note bar "Keep TelaViva visible" with the button "Open taskbar settings" (opens `ms-settings:taskbar`, a local OS page, no network), section Updates (the status row with an icon, "Last checked" as description and the Check button), section Project (Project site, Open), section Licenses (Third-party components, a chevron row that opens the notices dialog). Today the page has the identity block, the Updates section with the automatic switch and a status line card, and an "About" section with two button rows.
9. **Flyout.** Everything under "Flyout" above is different today: header is the title and a refresh button only; the camera line is in the footer; footer is two icon buttons on the page background; `CameraInfoBar` is the only camera banner (no low-light state); cards have the name and a status caption at the top, a "Protect this monitor" label, a `FollowedRow` instead of a subtitle, the note below the brightness row, no display icons, `RootGrid` padding 12 around everything.
10. **Indicator.** `OsdWindow.cpp` uses a body gap of 8 (board 4); the value column is 36 wide (board 32); confirm the value text is the bare number.
11. **Windows-only board item the app cannot do yet.** The Keyboard board has a "Show when brightness changes" switch and a brightness indicator board. ADR 0049 records that Windows has no brightness indicator (the shell cannot tell a follow change from adaptive brightness, protection or a restore without a core `reason` tag). Doing it needs a core change and a macOS change too, outside a layout chore.

### Decisions (taken without asking, as instructed)

- **Layout only.** No new setting, no core, C ABI, `api.md`, header or dependency change, and no network use. Brightness indicator for Windows stays out (item 11): the Keyboard page gets no brightness switch, and no brightness indicator is built. Record it in the styleguide, ADR 0046 and `CHANGELOG.md` as a board item not applied, with the ADR 0049 reason.
- **Controls stay system controls.** NavigationView, ToggleSwitch, Slider, ComboBox, NumberBox, Button, InfoBar and Expander keep their Fluent templates, so the system accent color, the high-contrast theme and the light theme keep working. Only the pieces WinUI does not provide are built in code: the row with its icon, the attached-row group, the status dot, the number box with a unit, the flyout header and footer chrome. The board's fixed `#4CC2FF` is the dark-theme system accent; use the system accent resources, except the status dot colors (`#5EC8F2` positive, `#F0B429` low light) which are tokens.
- **Per-monitor protection sliders leave the General page.** The board's General page has none, and the flyout card already has the same slider (`ProtectionPanel`, same rule `showProtectionBrightnessRow`). Remove `targetsPanel_`, `TargetRow`, `addTargetRow`, `updateTargets` and the target part of `monitorSignature` from `GeneralPage`; keep `ProtectionRules` (the flyout uses it). Mention it in the CHANGELOG.
- **Auto-update switch stays** as the first row of the About "Updates" section (ADR 0048), which the board predates.
- **About texts.** The board's third-party line lists "YuNet and RetinaFace"; the Windows package ships RetinaFace only (code review T026/T009), so the row keeps "ONNX Runtime and RetinaFace model".
- **Texts come from the board** (pt-BR exact, en-US translated, same keys where the meaning is the same; keys are not renamed). A key whose wording changes keeps its name and changes in both `.resw` files. New keys are listed in Step 2.
- **Window size.** Default 1100 x 800 DIP, clamped to the work area (the code already clamps); minimum stays 640 x 480.
- **Icons** are Segoe Fluent Icons glyphs, decorative (`AccessibilityView=Raw`). The implementer verifies each glyph renders (a wrong code point shows a box) and substitutes the nearest glyph if not. Proposed set: language `E775`, launch `E7E8`, presence `E7B3` or `E727`, screensaver `E7F4`, threshold `E706`, monitored display `E7F4`, battery `E83F`, check interval `E916`, return interval `E777`, keep awake `E7E8`, lock `E72E`, shield `E83D`, camera `E722`, laptop `E7F8`, monitor `E7F4`, keyboard `E765`, volume `E767`, mute `E74F`, indicator `E7B3`, follow `E706`, inference `E950`, info `E946`, link `E71B`, update `E895`, chevron `E76C`, gear `E713`, power `E7E8`, refresh `E72C`.

## Relevant Files

Windows shell (all under `native/windows/TelaViva/` unless noted):

- `Host/SettingRow.h`, `Host/SettingRow.cpp`: the single place for row chrome. Gains the icon, the attached group, the status-in-row, the unit number box, the chevron row, the expander and the note bar helpers (Step 1).
- `SettingsWindow.xaml`, `SettingsWindow.xaml.cpp`: pane width, title-bar icon, default size (880 x 640 constants at `:39-42`).
- `GeneralPage.xaml`, `GeneralPage.xaml.cpp`, `GeneralPage.xaml.h`: regroup into seven sections, attached rows, icons, unit boxes, remove the per-monitor protection sliders, camera status inside the camera row.
- `KeyboardPage.xaml`, `KeyboardPage.xaml.cpp`: attached step row, status inside the row, the indicator section.
- `AutomaticBrightnessPage.xaml`, `AutomaticBrightnessPage.xaml.cpp`, `.h`: expander per monitor, calibration rows, add row. `CalibrationDialog.xaml*` is untouched.
- `AdvancedPage.xaml`, `AdvancedPage.xaml.cpp`: attached rows, "In use" row.
- `AboutPage.xaml`, `AboutPage.xaml.cpp`, `.h`: identity card, note bar, Updates, Project, Licenses chevron row.
- `PopupWindow.xaml`, `PopupWindow.xaml.cpp`, `.h`: header (icon, title, camera line, refresh), low-light banner, footer (Settings text button, power button), zero root padding, `kRootPadding` and measuring.
- `MonitorCard.xaml`, `MonitorCard.xaml.cpp`, `.h`: card chrome, display icon, subtitle, "Protect" label, slider row columns, note at the end with info glyph.
- `App.xaml`: theme dictionary entry for the flyout footer brush (dark `#1C1C1C`, light `#F3F3F3`, high contrast system window).
- `Host/FlyoutState.h`, `Host/AppController.cpp` (`buildCard` :409, `buildBuiltinCard` :478, `buildFlyoutState` :509): card `subtitle`, low-light notice, header camera text.
- `Host/OsdWindow.cpp`, `Host/OsdController.cpp`: body gap 4, value column 32, bare number.
- `Strings/en-US/Resources.resw`, `Strings/pt-BR/Resources.resw`: new and reworded keys.
- `Platform/PopupLayout.h`, `Tests/popup_layout.cpp`: footer 48 and header metrics, test expectations.
- `Tests/strings_keys.cpp`: already checks that every literal key exists in both locales; it must stay green with the new keys.

Documentation: `docs/styleguide.md` (Windows column of Platform mapping, Windows measurements for the rows, popup and Settings anatomy, indicator; window size line for Windows; the cells that held a placeholder), `adr/0046-visual-language-and-styleguide.md` (consequences), `ARCHITECTURE.md` (open list at about :497 and the Windows About/General text), `docs/user-guide.md` (Windows page descriptions that change), `CHANGELOG.md` (Unreleased, Changed), `specs/archived/update-styleguide-and-apply-macos-27-design/spec.md` (mark the Windows items done or deviated).

Not touched: `crates/`, `api.md`, `include/`, `native/macos/`, `TrayMenuWindow.*` (no board for the right-click menu), `Platform/*` other than `PopupLayout.h`.

### New Files

None. The helpers go into `Host/SettingRow.{h,cpp}`, so `TelaViva.vcxproj` needs no change. If a new file is added anyway, add it to the vcxproj in the same step.

## Step by Step Tasks

### 1. Row chrome helpers in `Host/SettingRow`

- Extend `MakeSettingRow` with an overload that takes the icon glyph first: `MakeSettingRow(glyph, header, description, control, extra = nullptr)`. `extra` is an element (status line) placed under the description inside the text column. Min height 68, padding 12 16, radius 4, 20 px icon column (`FontIcon` size 16 inside a 20 px box, Raw), gap 20, title `BodyTextBlockStyle`, description caption in `TextFillColorSecondaryBrush`. Keep the old signature working until every page moved, then delete it.
- `MakeChildRow(header, description, control, extra)`: no icon, left padding 58, same card fill and stroke.
- `MakeSettingGroup(parent, {children})`: a vertical `StackPanel` with spacing -1 (or 0 with the shared border drawn once), corner radii 4,4,0,0 / 0 / 0,0,4,4 applied to the rows' `Border`s, and a single-row group falling back to radius 4. A disabled child (`IsEnabled(false)`) is dimmed to 45 %. Automation: the group is a plain container; each row keeps its own name.
- `MakeChevronRow(glyph, header, description, onInvoke)`: a row that is one `Button` (subtle style, full width) with a 12 px chevron (`E76C`) at the right; keyboard activation and Narrator name = header.
- `MakeSettingExpander(glyph, header, extra, children)`: a WinUI `Expander` with the row layout in its header (icon, title, status line) and the children rows as content, stretched, `IsExpanded(true)`.
- `MakeNoteBar(title, text, buttonText, onClick)`: an informational `InfoBar` (not closable, open) with an action button.
- `MakeNumberBox(minimum, maximum, value, smallChange, unit)` replaces both number-box helpers: compact spin placement, `InvalidInputOverwritten`, width 120 (height 32), and returns a small struct or pair `{box, element}` where `element` is the box plus the unit label (14 px, gap 8) to hand to the row. Keep `LargeChange` as the callers set it today (`GeneralPage` 10 x step, keyboard 5). Remove `makeNumberBox` and `withUnit` from `GeneralPage.xaml.cpp` and `withUnit` from `KeyboardPage.xaml.cpp`.
- `MakeSectionHeader(text, first)`: margin top 0 when `first`, else 20, bottom 4, still heading level 2. `MakeCaption` margin 4 top for the footer captions.
- `MakeStatusLine`: unchanged API; add a 12 px text variant for use inside rows (`MakeStatusLine(kind, text, compact)`), keeping one automation element named by its text.
- Page frame helper `MakePageFrame` is not needed: set the padding on each page's `ScrollViewer` (`36,28,36,36` as `Thickness` 36 left/right, 28 top, 36 bottom), the title style `TitleTextBlockStyle` (28, semibold) with margin `0,0,0,16`, and `RowsPanel` spacing 4. The same edit in all five page XAML files.

### 2. Strings (both `.resw` files, same change)

New keys (en-US / pt-BR): `presenceCheck.title` "Presence check" / "Verificacao de presenca"; `keepAwake.title` "Keep awake" / "Manter ativo"; `lock.title` "Lock" / "Bloqueio"; `launchHelp` "TelaViva opens in the tray when you sign in to Windows." / "O TelaViva abre na bandeja quando voce entra no Windows."; `saverHelp` "Dims the protected screens while the screensaver is active." / "Escurece as telas protegidas enquanto o protetor de tela estiver ativo."; `batteryHelp` "Pauses the camera while the laptop is not plugged in." / "Pausa a camera enquanto o notebook estiver fora da tomada."; `checkHelp` "Time between checks while someone is in front of the screen." / "Tempo entre verificacoes enquanto alguem esta diante da tela."; `returnHelp` "Time between checks while the screen is dimmed, to restore brightness quickly." / "Tempo entre verificacoes enquanto a tela esta escurecida, para restaurar o brilho rapido."; `keepAwake.monitoringTitle` "Presence monitoring" / "Monitoramento de presenca"; `protection.monitor.subtitle` "External monitor · DDC/CI" / "Monitor externo · DDC/CI"; `inference.inUseTitle` "In use" / "Em uso"; `alwaysOnCameraWarningTitle` "If you turn this off" / "Se desligar esta opcao"; `about.versionLicense` "Version {0} · MIT License" / "Versao {0} · Licenca MIT"; `about.trayHint.title` "Keep TelaViva visible" / "Mantenha o TelaViva visivel"; `about.trayHint.body` "Windows 11 can hide new icons in the hidden icons menu. Turn TelaViva on under Other system tray icons." / "O Windows 11 pode esconder icones novos no menu de icones ocultos. Ative o TelaViva em Outros icones da bandeja do sistema."; `about.trayHint.open` "Open taskbar settings" / "Abrir configuracoes da barra de tarefas"; `about.project.title` "Project" / "Projeto"; `about.licenses.title` "Licenses" / "Licencas"; `flyout.protect` "Protect" / "Proteger"; `flyout.followsLaptop` "Follows the Laptop screen" / "Segue a tela do notebook"; `flyout.lowLight.title` "Low light" / "Pouca iluminacao"; `flyout.lowLight.text` "The camera cannot see enough to confirm presence. Protection waits for the light to return." / "A camera nao enxerga o suficiente para confirmar presenca. A protecao espera a luz voltar."; `flyout.protectionBrightness` reuses `protectionBrightness` (check that its text is "Protection brightness" / "Brilho na protecao", else reword).

Write the pt-BR text with real accents (the lines above drop them only to keep this plan ASCII); source files are ASCII per the code review, so check how the existing pt-BR `.resw` stores them (UTF-8 in the XML is fine) and follow it.

Reworded keys (keep the name, change both files): `hardwareKeys.step.help` "From 1 to 15 points per press. With Shift: 1 point." / "De 1 a 15 pontos por toque. Com Shift: 1 ponto."; `osd.footer` "Appears in the center, above the taskbar, on the adjusted monitor. The Laptop screen keeps the Windows indicator." / "Aparece no centro, acima da barra de tarefas, no monitor ajustado. A tela do notebook continua com o indicador do Windows."; `alwaysOnCameraWarning` "Some cameras start having detection problems and "low light" events, because the camera is opened only for each check." / "Algumas cameras passam a ter problemas de deteccao e eventos de "pouca iluminacao", porque a camera e aberta so a cada verificacao."; `builtin.protection.toggle.help` "Dims the Laptop screen while protection is active." / "Escurece a tela do notebook enquanto a protecao estiver ativa."; `builtin.protection.option.title` "Turn off Windows automatic brightness during protection" / "Desativar o brilho automatico do Windows durante a protecao"; `builtin.protection.option.help` keeps the setting name in quotes: "Turns off "Change brightness automatically when lighting changes" while the Laptop screen is dimmed and turns it back on afterwards." / "Desliga "Alterar o brilho automaticamente quando a iluminacao for alterada" enquanto escurece a tela do notebook e religa depois."; `protection.monitors.help` appends " Support depends on the monitor, cable, dock, hub, adapter and connection path." / " O suporte depende do monitor, cabo, dock, hub, adaptador e caminho de conexao."; `about.copyright` becomes "(c) 2026 Cassio de Freitas e Silva" without the license (the license moved to `about.versionLicense`); `cameraHelp` en-US/pt-BR to the board text "Only requested when a validated local detector exists and protection is on." / "So e solicitada quando houver um detector local validado e a protecao estiver ativa."; the calibration point and button texts (`calibration.recalibrate`, `calibration.remove`, the point format) to the board's "Calibrate", "Remove" and "Monitor 10% -> Laptop 20%" (use the arrow character the board uses, U+2192) if they differ.

Remove keys that no page uses after the move (`about.section.title` if unused, `availability`, `displayHelp` only if `strings_keys.cpp` and a grep show no use). Do not remove a key a test or the macOS side shares.

### 3. Settings window frame

- `SettingsWindow.xaml`: `NavigationView OpenPaneLength="320"`; keep `PaneDisplayMode="Left"` and the collapse button; set the `TitleBar` icon (`IconSource` = `ImageIconSource` of `Assets/AppIcon256.png`, 16 DIP).
- `SettingsWindow.xaml.cpp`: `kDefaultWidthDip = 1100`, `kDefaultHeightDip = 800`; keep the minimum and the work-area clamp.
- Page XAML (`GeneralPage`, `KeyboardPage`, `AutomaticBrightnessPage`, `AdvancedPage`, `AboutPage`): scroll padding, title margin and `RowsPanel` spacing as in Step 1.

### 4. General page

Rebuild `RefreshStrings()` with these sections, in this order (icons per the proposed set; every control and handler is moved as it is, only its place and row helper change):

1. **General** (first section, no top margin): Language (combo, no description); Start when I sign in (`launchHelp`, switch).
2. **OLED protection** (`protection.title`): the camera `InfoBar` first when open; "Dim when no face is detected" (`presenceHelp`, switch); "Dim while the screensaver is active" (`saverHelp`, switch).
3. **Presence check** (`presenceCheck.title`): threshold (`presenceMinBrightnessHelp`, number box 1..90, unit `%`, disabled while presence protection is off); monitored display (combo); suspend on battery (`batteryHelp`); check interval (`checkHelp`, 5..300, unit `s`); return interval (`returnHelp`, 0.25..5, unit `s`, keep `intervalFormatter`).
4. **Keep awake** (`keepAwake.title`): the switch row with `keepAwake.help` and the keep-awake status line inside it (the `keepAwakeStatus_` update paths keep working: it is the same element passed as `extra`); attached row "Presence monitoring" (`keepAwake.monitoringTitle` + `keepAwake.monitoring`).
5. **Lock** (`lock.title`): the switch row with `lock.help`; attached row "Wait before locking" with the number box 1..60, unit `s`, no visible description (set the old `lock.delayHelp` as the box's `AutomationProperties.HelpText`); the box is disabled while the switch is off (dimmed to 45 %).
6. **Monitors in protection** (`protection.monitors.title`): one row per monitor (display icon, name, subtitle `protection.monitor.subtitle`, switch); the Laptop screen row (`builtin.name`, `builtin.protection.toggle.help`, switch) with the attached row for the Windows automatic-brightness option; then the caption `protection.monitors.help`; `protection.monitors.none` as the empty caption. Remove the per-monitor protection sliders (decision above) with their members and the target part of `monitorSignature`.
7. **Camera** (`camera`): the camera combo row (description `cameraHelp`) with the camera status line inside the row (dot + the status text, first letter capitalized, without the "Camera: " prefix; the warning `InfoBar` keeps the full line). Fold `displayHelp` into the camera combo's `HelpText` if no other caption already says it; drop the loose captions.

Check: `onPoll`, `updateCameraStatus`, `updateKeepAwakeStatus`, `fillMonitoredBox`, `syncMonitoredDisplay` and the language-change rebuild still find their elements; the first-focus on the language box stays.

### 5. Keyboard page

Sections "Keyboard controls" (`hardwareKeys.title`): the routing switch row with `hardwareKeys.help` and the keys status line inside it; attached row "Volume key step" (`hardwareKeys.step.help`, number box 1..15, unit `pt`, `LargeChange` 5, disabled with the switch); "On-screen indicator" (`osd.title`): only the volume row (`osd.volume.toggle`, `osd.volume.help`), disabled with the routing switch, then the caption `osd.footer`. No brightness row (decision).

### 6. Automatic brightness page

Follow row (`ambient.toggle`, `ambient.help`, switch, icon `E706`). Section "External monitors": per monitor a `MakeSettingExpander` (display icon, name, status line `ambient.status.*` inside the header) with children: "Calibration points" row (description `calibration.minPoints` text from the board: "At least two points are needed to finish the calibration."), one attached row per point (text "Monitor N% -> Laptop M%" with tabular digits, buttons Calibrate and Remove, behavior and `CalibrationDialog` unchanged), and the add row (number box 1..100, unit `%`, accent "Add point" button, `AccentButtonStyle`). Keep `EndCalibration`, `SetHost`, the poll and the rebuild signature as they are; the expanded state must survive a rebuild (keep a set of expanded monitor ids).

### 7. Advanced page

Section "Camera": the keep-camera-on switch row (`alwaysOnCameraHelp`); attached row titled `alwaysOnCameraWarningTitle` with `alwaysOnCameraWarning` as description. Section "Inference device": the combo row (`inference.title`, `inference.help`); attached row `inference.inUseTitle` with `inference.discreteHelp` as description and, at the right, the status dot + the device label (`inUseLine_` becomes this right-side status; neutral kind with `inference.notDecided` text while undecided). `noticeBar_` (the failure notice) stays at the end of the page.

### 8. About page

Identity card (40 px icon, name 20 / 28 bold, version line from `about.versionLicense` with the core version, then `about.copyright`); `MakeNoteBar` with `about.trayHint.*` whose button runs `LaunchUriAsync(ms-settings:taskbar)`; section Updates: the automatic-check switch row first (unchanged), then the status row (update icon, title = the status text, description = `about.update.lastChecked`, Check now and Open release buttons at the right; the `statusLine_` machinery in `AboutPage.xaml.cpp` keeps its states, only its presentation moves to the row); section Project (`about.project.title`): Project site row (link icon, `projectDisplay()`, Open button); section Licenses (`about.licenses.title`): `MakeChevronRow` "Third-party components" opening the existing notices dialog (accessibility name and help text from `about.thirdParty.*`).

### 9. Flyout

- `PopupWindow.xaml`: `RootGrid` padding 0; header grid (32 px `Image` of `Assets/AppIcon256.png`, title, camera line with the 8 px dot, 32 x 32 refresh button, margin 16 12 12 16); the low-light/attention `InfoBar` with margin `12,0`; the card scroll area with margin `0,0` and card margin `12,0`; footer row 48 high with the new theme brush, margin-top 12, `ControlStrokeColorDefaultBrush` 1 px top border: left `Button` (subtle, gear glyph + text `flyout.button.settings`), right 32 x 32 icon button (power `E7E8`, `flyout.button.quit` as name and tooltip). Remove `CameraStatusText` from the footer and add it to the header; `FooterPanel` becomes the new footer.
- `PopupWindow.xaml.cpp`: `kRootPadding` = 0 (and the measure width = 360); header text and dot from `FlyoutState` (`cameraText`, `presence`: detected `#5EC8F2`, low light `#F0B429`, other `TextFillColorSecondaryBrush`); low light shows the `InfoBar` with `flyout.lowLight.title` / `flyout.lowLight.text` (severity Warning), other attention states keep the current generic text; keep `Relayout`, the layout key (add the low-light flag) and the `computePopupHeight` call with the new header, footer and notice measures.
- `MonitorCard.xaml(.cpp)`: radius 8, padding 12 16, stack spacing 6; top row = 20 px icon (`E7F4` monitor or the laptop glyph when `isBuiltin`), name (semibold) with the optional subtitle line, `flyout.protect` label, the switch; replace `StatusText` and `FollowedRow` by the subtitle; slider rows: 20 px glyph column, slider, 36 px value (12 px gap); caption `protectionBrightness` indented 32 above the shield slider; the notice moves to the end of the card with a 14 px info glyph (`E946`); a disabled slider is the stock disabled look (about 50 %). Keep `hookBusy`, `FlagScope`, the hold-off, `applySlider`, the failed text, the automation names and help text, and `LayoutSignature` (add the subtitle and the notice position to it).
- `Host/FlyoutState.h`, `Host/AppController.cpp`: add `std::wstring subtitle` to `MonitorCardState`: `flyout.followsLaptop` when `followed`, else the status text when it is not the ready status, else empty; the built-in card has none. `FlyoutState` gets `cameraLowLight` (true when `presenceFor` is `LowLight`) for the banner; `cameraNotice` keeps its attention rule.
- `Platform/PopupLayout.h`: `footerHeight` 48, `headerHeight` and `outerPadding` per the measured values; `Tests/popup_layout.cpp` follows (the measured `computePopupHeight` rule and the three-card limit are unchanged).

### 10. On-screen indicator

`Host/OsdWindow.cpp`: body spacing 4, value column `MinWidth` 32, glyph 18; `OsdController`/`OsdWindow::apply`: the value text is the bare number without `%` (check the current text first; keep the percent in the spoken announcement `osd.announce.volume`). `Tests/osd_*.cpp` follow if they assert the value text.

### 11. Documentation and records

- `docs/styleguide.md`: Windows measurements table (the tokens in "What the Windows boards define"), Windows column rows implemented, Windows window size 1100 x 800 (min 640 x 480), the footer brush, the note that the brightness indicator and its Keyboard switch are not applied on Windows (ADR 0049).
- `adr/0046-visual-language-and-styleguide.md` consequences, `ARCHITECTURE.md` (open list and the Windows Settings/flyout text), `docs/user-guide.md` (Windows page and flyout descriptions), `CHANGELOG.md` (Unreleased > Changed: Windows layout follows the board; General regrouped; per-monitor protection sliders only in the flyout; indicator spacing), `specs/archived/update-styleguide-and-apply-macos-27-design/spec.md` (tick the Windows items that are now done; record the brightness indicator and the unverified visual checks).

### 12. Run the Validation Commands

Run every command below, fix failures, then record in the CHANGELOG/ADR what was and was not checked by eye (the visual comparison with the board, Narrator, 100/150/200 % scaling, light and high contrast stay pending unless actually run). Closed by the owner on 2026-12-08; the check was not run by the assistant.

## Validation Commands

- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-windows.ps1` : Release build of the Windows shell, the native tests (`tests.exe`, including `strings_keys`, `popup_layout` and the osd tests) and the zip; expect 0 errors and no new warnings.
- `cargo fmt --all -- --check` and `cargo test --workspace --all-targets --locked -- --skip bundled_runtime_executes_pinned_model_on_cpu` : the Rust side is unchanged and stays green.
- `git diff --stat -- crates api.md include native/macos` : must print nothing (no core, ABI, API or macOS change).
- `Select-String -Path native\windows\TelaViva\*.cpp -Pattern 'withUnit|makeNumberBox\('` : no matches (the unit number box lives only in `SettingRow`).
- `Select-String -Path native\windows\TelaViva\GeneralPage.xaml.cpp -Pattern 'targetsPanel_|addTargetRow|TargetRow'` : no matches (per-monitor sliders removed).
- `Select-String -Path native\windows\TelaViva\Strings\en-US\Resources.resw -Pattern 'flyout.protect|flyout.lowLight.title|presenceCheck.title|about.trayHint.open'` and the same on `pt-BR` : every new key present in both files.
- Visual check against the nine Windows boards (start the built app from `dist` or the build folder, open the flyout and each Settings page at 100 % scaling in dark theme), recorded as done or pending; this cannot be automated here. Closed by the owner on 2026-12-08; the check was not run by the assistant.

## Notes

- **Nothing was implemented while writing this plan.** It was written from the decoded board and from reading the current Windows code. Per the owner's instruction, `/codeadvisor-dev:implement --ff` runs on this plan right after it is written, with decisions taken without waiting for answers.
- **Brightness indicator on Windows is the one board item left out** (decision above, ADR 0049). If the owner wants it, it needs a `reason` tag on the core's pending actions and a matching macOS check: a separate feature, not a layout change.
- **The board is a web mock** (Inter font, fixed `#4CC2FF`). The app keeps Segoe UI Variable and the system accent; only the status dots use fixed colors. Sizes are targets: where WinUI's control template fixes a size (ToggleSwitch track 40 x 20 and the slider thumb), the template wins.
- **Glyphs** in the proposed set are from memory; render each one and swap any that shows a box. Decorative glyphs are `Raw` for Narrator, and every status keeps its text (color is never the only signal).
- **Risk: `GeneralPage` rebuild.** The page is rebuilt on a language change and on the first snapshot; the status elements (`keepAwakeStatus_`, `cameraStatus_`) are now inside rows, so keep them as members and test the update paths by running the app (no unit test reaches these XAML pages).
- **Board "Windows - Geral" is 1940 high** because the page scrolls fully; the window is 800 high. The page keeps its `ScrollViewer`; the "full scroll" in the earlier plan means one scrolling page, which the code already has.
- **Scratch files.** Decoded boards are in `%TEMP%\tv-board` and the scripts in `%TEMP%\tv-scripts`; delete both when done. Nothing from them is committed.

## Implementation status (2026-12-08)

Steps 1 to 11 are implemented; Step 12 ran as below.

- Step 1 (`Host/SettingRow`): icon row, attached child row, group, chevron row, expander, note bar and unit number box added; the old 3-argument row and 4-argument number box removed; a disabled control dims the text of its attached row (45 %).
- Step 2 (strings): 22 new keys and the reworded keys in both `.resw` files (229 keys each, same set). Deviation: eight new keys were renamed because the PRI packager rejects a name that is both a resource and a scope (`launch` / `launch.help`): `launchHelp`, `saverHelp`, `batteryHelp`, `checkHelp`, `returnHelp`, `alwaysOnCameraWarningTitle`, `inference.inUseTitle`, `keepAwake.monitoringTitle`. The names in Steps 2 to 7 above use the final names. Keys now unused and left in place: `about.section.title`, `about.thirdParty.licenses`, `about.version`, `availability`.
- Steps 3 to 8: Settings window frame (pane 320, title-bar icon set in code, default 1100 x 800), General in seven sections, Keyboard, Automatic brightness (expander per monitor, collapsed ids kept across rebuilds), Advanced, About (identity card, tray note bar, Updates, Project, Licenses chevron row).
- Step 9 (flyout): header with the camera line, low-light banner, cards, footer with `TelaVivaFlyoutFooterBrush`, `MonitorCardState.subtitle`, `FlyoutState.cameraLowLight`, `PopupMetrics` footer 48.
- Step 10: indicator spacing 4 and value column 32; the visible value was already a bare number.
- Step 11: styleguide, ADR 0046, ARCHITECTURE, user guide, CHANGELOG and the earlier plan updated.
- Decisions kept: no Windows brightness indicator or Keyboard switch (ADR 0049); per-monitor protection sliders removed from General (the flyout keeps them).
- Verification run: `scripts\build-windows.ps1 -NoZip` gives 0 errors and 0 warnings; `tests.exe` 947 tests, 0 failed (also with `TELAVIVA_TEST_FIXTURES` set, so the key-existence test ran); `git diff --stat -- crates api.md include native/macos` is empty.
- Not done, pending by hand: the visual comparison with the nine boards, glyph rendering (E7F8, E83F, E916, E777, E7B3 are unverified), Narrator, 100/150/200 % scaling, light and high-contrast themes. The app was not launched here because it writes settings and opens the camera and DDC. Closed by the owner on 2026-12-08; the check was not run by the assistant.

## Follow-up (2026-12-08)

- Windows icons now match the design board's line icons (stroked vector paths, `Host/LineIcon.{h,cpp}`) instead of Segoe Fluent Icons glyphs.
- Fixed: opening **Third-party components** in About crashed the app when the notices were present, because the read-only text box rejected the text.
- Fixed: the on-screen volume indicator was cut off; its row height is now fixed.
- The app mark is vector (`MakeAppMark`, `Host/LineIcon.{h,cpp}`): 40 DIP in the About identity card and 32 DIP in the flyout header. The PNG is no longer loaded there.
- Page content is 4 DIP apart (board `gap: 4px`); navigation items have a 16 DIP gap between the icon and the text.
- Toggles in setting rows and in the flyout protection row have a -12 DIP right margin, so the track lines up with the card padding; combo boxes in setting rows are at least 160 x 32 DIP.
- The note bar (`MakeNoteBar`) is a card with a 16 DIP accent circle, a 14 px semibold title, 12 px text and the action button, not an InfoBar.
- The About licenses row uses a down chevron (`chevron-down`). "Check now" reads "Check for updates" (pt-BR "Verificar atualizações").
- The flyout low-light notice is a custom banner (`CameraBanner`: caution background, 16 DIP warning line icon, 14 px semibold title, 12 px message), not an InfoBar.
- The Advanced "In use" row shows only the device name next to its status dot.
- Known and kept differences from the board: the automatic update check switch stays on About (ADR 0048); the third-party description lists only ONNX Runtime and RetinaFace; there is no brightness indicator (ADR 0049).
- Fixed: the on-screen volume indicator had a bright 2 px dialog frame (window style WS_DLGFRAME reapplied by the presenter); removed with a window subclass. Checked on the running app by showing the indicator and reading the edge pixels (dark 1 px border, then the acrylic). Also checked: the flyout with a monitor card.

Verified by running the app: the five Settings pages, the dialog and the flyout without monitor cards (compared with renders of the board), and the flyout with a monitor card. The on-screen indicator was shown by a temporary trigger, which is removed; a physical key press is still unchecked. Not verified: light and high-contrast themes, other scaling factors and Narrator. Closed by the owner on 2026-12-08; the check was not run by the assistant.

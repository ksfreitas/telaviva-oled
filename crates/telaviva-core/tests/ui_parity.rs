//! UI parity test between the macOS and Windows shells.
//!
//! The user-visible texts and the Settings page order must match on both platforms, except for the
//! differences listed in `ALLOWED`. Keys that carry the same meaning under another name are listed in
//! `ALIASES`, and keys that exist on one platform only are listed in `MACOS_ONLY` or `WINDOWS_ONLY`.
//! The sources are read as text and parsed with plain string operations, so no extra dependency is
//! needed. Each failure line names the text or page to fix.

use std::collections::BTreeMap;
use std::fs;
use std::path::{Path, PathBuf};

const MACOS_LOCALIZATION: &str = include_str!("../../../native/macos/TelaViva/Localization.swift");
const MACOS_SETTINGS_NAVIGATION: &str =
    include_str!("../../../native/macos/TelaViva/SettingsNavigation.swift");
const WINDOWS_RESW_EN_US: &str =
    include_str!("../../../native/windows/TelaViva/Strings/en-US/Resources.resw");
const WINDOWS_RESW_PT_BR: &str =
    include_str!("../../../native/windows/TelaViva/Strings/pt-BR/Resources.resw");
const WINDOWS_SETTINGS_WINDOW: &str =
    include_str!("../../../native/windows/TelaViva/SettingsWindow.xaml");

const LANGUAGES: [&str; 2] = ["en-US", "pt-BR"];

/// Text of one language, by key.
type Texts = BTreeMap<String, String>;

/// Texts that carry the same meaning under different names: (macOS key, Windows key).
const ALIASES: &[(&str, &str)] = &[
    ("absence.section", "absence.title"),
    ("absence.action.lock", "absence.actionLock"),
    ("absence.action.screensaver", "absence.actionScreensaver"),
    ("monitored.title", "monitoredDisplay"),
    ("monitored.automatic", "monitoredDisplayAutomatic"),
    ("monitored.help", "monitoredDisplayHelp"),
    ("popup.followsBuiltIn", "flyout.followsLaptop"),
    (
        "presenceMinBrightness.forDisplay",
        "presenceMinBrightnessForDisplay",
    ),
    ("protection.section.presence", "presenceCheck.title"),
    ("protection.section.oled", "protection.title"),
    ("protection.section.keepAwake", "keepAwake.title"),
    ("settings.tab.about", "about.section.title"),
    ("brightness", "flyout.brightness"),
    ("volume", "flyout.volume"),
    ("refresh", "flyout.refresh"),
    ("controlFailed", "flyout.failed"),
    ("coreUnavailable", "flyout.coreunavailable"),
    ("popup.protect", "flyout.protect"),
    ("popup.lowLight.title", "flyout.lowLight.title"),
    ("popup.lowLight.text", "flyout.lowLight.text"),
    ("popup.footer.settings", "flyout.button.settings"),
    ("popup.footer.quit", "flyout.button.quit"),
    ("tray.menu.quit", "quit"),
    ("statusItem.presence.detected", "tray.tooltip.detected"),
    ("statusItem.presence.absent", "tray.tooltip.absent"),
    ("statusItem.presence.dark", "tray.tooltip.lowlight"),
    (
        "statusItem.presence.sensorDetected",
        "tray.tooltip.sensorDetected",
    ),
    (
        "statusItem.presence.sensorAbsent",
        "tray.tooltip.sensorAbsent",
    ),
    ("hardwareKeys.stepHelp", "hardwareKeys.step.help"),
];

/// Keys whose texts may differ between the platforms, by macOS key, each with the reason.
const ALLOWED: &[(&str, &str)] = &[
    (
        "absence.help",
        "Names the system: Apple's lock function on macOS, a blank screen fallback on Windows.",
    ),
    (
        "absence.helpAnySource",
        "Names the system: Apple's lock function on macOS, a blank screen fallback on Windows.",
    ),
    (
        "ambient.unavailable.apiUnavailable",
        "Names the operating system's brightness interface: macOS or Windows.",
    ),
    (
        "builtin.notice.autoBrightnessUnknown",
        "Windows names its own 'Change brightness automatically' setting; macOS does not.",
    ),
    (
        "builtin.protection.option.help",
        "Names each system's own automatic brightness setting, with its exact label.",
    ),
    (
        "builtin.protection.option.title",
        "macOS says 'the system's automatic brightness'; Windows names its own setting.",
    ),
    (
        "hardwareKeys.status.listenerUnavailable",
        "Names the operating system that keeps handling the keys: macOS or Windows.",
    ),
    (
        "keepAwake.help",
        "Names each system's policies; Windows also lists sleep actions, macOS does not.",
    ),
    (
        "keepAwake.helpAnySource",
        "Names each system's policies; Windows also lists sleep actions, macOS does not.",
    ),
    (
        "osd.footer",
        "Windows places the indicator above the taskbar and names the Laptop screen.",
    ),
    (
        "ambient.source.help",
        "Says MacBook screen on macOS and Laptop screen on Windows.",
    ),
    (
        "ambient.source.laptop",
        "The option names the MacBook screen on macOS and the Laptop screen on Windows.",
    ),
    (
        "flyout.sensorFallbackLaptop",
        "Names the MacBook screen on macOS and the laptop screen on Windows.",
    ),
    (
        "ambient.unavailable.brightnessNotAdjustable",
        "Says 'This Mac' on macOS and 'This PC' with 'built-in laptop display' on Windows.",
    ),
    (
        "ambient.unavailable.displayOffline",
        "Windows says built-in laptop display and lists the lid as a state, not an example.",
    ),
    (
        "ambient.unavailable.noBuiltInDisplay",
        "macOS says This Mac and built-in display; Windows says This PC and laptop display.",
    ),
    (
        "ambient.unavailable.unknown",
        "Names the MacBook brightness on macOS and the Laptop brightness on Windows.",
    ),
    (
        "builtin.name",
        "The built-in screen is the MacBook screen on macOS and the Laptop screen on Windows.",
    ),
    (
        "builtin.notice.restoreFailed",
        "Screen name: the Laptop screen on Windows, the screen on macOS.",
    ),
    (
        "builtin.protection.toggle.help",
        "Screen name: the Laptop screen on Windows, this screen on macOS.",
    ),
    (
        "builtin.slider.disabledWhileProtected",
        "Screen name: the Laptop screen on Windows, the screen on macOS.",
    ),
    (
        "calibration.help",
        "macOS names the MacBook screen and says click; Windows says Laptop and select.",
    ),
    (
        "calibration.notice.autoNotChanged",
        "Turn-off failure: macOS says Automatic and MacBook, Windows says Adaptive and Laptop.",
    ),
    (
        "calibration.notice.autoUnknown",
        "Check failure: macOS says Automatic and MacBook, Windows says Adaptive and Laptop.",
    ),
    (
        "calibration.notice.builtInUnavailable",
        "Names the MacBook screen and its lid on macOS, the Laptop screen and lid on Windows.",
    ),
    (
        "calibration.notice.builtInUnreadable",
        "Read failure: MacBook brightness on macOS, Laptop brightness on Windows.",
    ),
    (
        "calibration.notice.builtInWriteFailed",
        "Write failure: MacBook brightness on macOS, Laptop brightness on Windows.",
    ),
    (
        "calibration.notice.protectionActive",
        "Screen name: the Laptop screen on Windows, the built-in screen on macOS.",
    ),
    (
        "calibration.notice.recoveryFailed",
        "Recovery failure names MacBook and automatic on macOS; Laptop and adaptive on Windows.",
    ),
    (
        "calibration.point.row",
        "The second value names the MacBook on macOS and the Laptop on Windows.",
    ),
    (
        "calibration.slider",
        "Label names the MacBook brightness on macOS and the Laptop brightness on Windows.",
    ),
    (
        "monitored.automatic",
        "macOS names the fallback 'this Mac' in the label; Windows shows only 'Automatic'.",
    ),
    (
        "popup.followsBuiltIn",
        "Flyout label names the MacBook screen on macOS and the Laptop screen on Windows.",
    ),
    (
        "builtin.notice.autoBrightnessNotChanged",
        "macOS warns it may brighten the screen again; Windows names its own setting instead.",
    ),
    (
        "hardwareKeys.help",
        "Only macOS routes brightness keys, so only its text describes them.",
    ),
    (
        "hardwareKeys.toggle",
        "Only macOS routes brightness keys; Windows routes volume and mute keys only.",
    ),
    (
        "inference.discreteHelp",
        "macOS describes CoreML preferences; Windows says discrete graphics is never automatic.",
    ),
    (
        "inference.help",
        "macOS automatic uses CoreML; Windows automatic uses integrated graphics, then the CPU.",
    ),
    (
        "launch",
        "Each system's own login wording: 'Launch at login' vs 'Start when I sign in'.",
    ),
    ("launchHelp", "Names the menu bar and macOS; Windows names the tray and Windows."),
    (
        "batteryHelp",
        "Names the MacBook on macOS; Windows says laptop (en-US) and notebook (pt-BR).",
    ),
    (
        "tray.menu.settings",
        "macOS system wording: pt-BR 'Ajustes' is the system name; Windows says 'Configurações'.",
    ),
    (
        "tray.menu.quit",
        "macOS system wording: pt-BR 'Encerrar o TelaViva' is the system quit command; Windows says 'Sair'.",
    ),
    (
        "hardwareKeys.stepHelp",
        "The step range is the same; macOS keeps the Shift note in hardwareKeys.help, Windows repeats it here.",
    ),
    (
        "popup.footer.settings",
        "Names the app in the macOS footer ('TelaViva Settings…'); the Windows flyout says 'Settings'.",
    ),
    (
        "popup.footer.quit",
        "Names the app in the macOS footer ('Quit TelaViva'); the Windows flyout says 'Quit'.",
    ),
];

/// macOS keys with no Windows counterpart, grouped by reason. `only_keys_are_really_missing` fails
/// when a listed key is no longer missing on the other side, so the list cannot go stale.
const MACOS_ONLY: &[&str] = &[
    // Permissions: macOS asks for Accessibility, Input Monitoring and activity events, and reports
    // each grant; Windows needs no such grant.
    "hardwareKeys.requestPermission",
    "hardwareKeys.accessibility",
    "hardwareKeys.inputMonitoring",
    "hardwareKeys.granted",
    "hardwareKeys.notGranted",
    "hardwareKeys.requestInputMonitoring",
    "hardwareKeys.status.inputMonitoringRequired",
    "hardwareKeys.status.permissionRequired",
    "hardwareKeys.status.permissionRevoked",
    "hardwareKeys.openSettings",
    "hardwareKeys.permissionsHelp",
    "settings.permissions.title",
    "keepAwake.requestPermission",
    "keepAwake.openPrivacy",
    "keepAwake.status.permission",
    // Brightness keys: macOS routes the brightness keys to the external monitor; Windows routes
    // only the volume and mute keys, so it has no brightness step or indicator.
    "hardwareKeys.brightnessStep",
    "osd.brightness.toggle",
    "osd.brightness.help",
    "osd.label.brightness",
    "osd.announce.brightness",
    // CoreML device choices: the Neural Engine and GPU preferences exist only on macOS, and the
    // missing-device label names the CoreML id, which Windows does not use.
    "inference.autoCoreML",
    "inference.ane",
    "inference.gpu",
    "inference.missingWithId",
    // Local network permission: macOS asks before the app reaches a server on the local network, and
    // names that refusal. Windows has no such prompt, so it shows the unreachable sentence for the same failure.
    "sensors.error.localNetworkDenied",
    // Unused on macOS (strings_keys.cpp already lists it as dropped); delete it with the next
    // dictionary cleanup, then remove it from this list.
    "presenceUnavailable",
];

/// Windows keys with no macOS counterpart, grouped by reason. Checked the same way as `MACOS_ONLY`.
const WINDOWS_ONLY: &[&str] = &[
    // Flyout states for a monitor that macOS does not name: a ready DDC link and the reasons
    // brightness or volume is unavailable.
    "flyout.status.ready",
    "flyout.reason.brightness_unavailable",
    "flyout.reason.volume_unavailable",
    // Infrared sensor: a Windows camera option; the macOS build has no infrared path.
    "infrared.toggle",
    "infrared.help",
    "infraredStatus.ready",
    "infraredStatus.active",
    "infraredStatus.unusable",
    "infraredStatus.permission",
    "infraredStatus.busy",
    "infraredStatus.unsupported",
    "infraredStatus.error",
    "cameraSensor.infrared",
    // Tray hint: Windows 11 can hide new tray icons; macOS has no hidden icon menu.
    "about.trayHint.title",
    "about.trayHint.body",
    "about.trayHint.open",
    // Notices find bar: the Windows notices window searches its text; macOS has no find bar.
    "about.thirdParty.find",
    "about.thirdParty.findPrevious",
    "about.thirdParty.findNext",
    "about.thirdParty.noMatch",
    "about.thirdParty.findPlaceholder",
    // Windows-only behavior text: the simulated-input policy, the delay range hint (macOS gives the
    // range in absence.help) and the notice for a monitor whose brightness could not be restored.
    "keepAwake.status.policy",
    "absence.delayHelp",
    "calibration.notice.monitorRecoveryGaveUp",
    // Headings and captions: macOS shows the same content without a key of its own.
    "settings.title",
    "keepAwake.monitoringTitle",
    "alwaysOnCameraWarningTitle",
    "osd.caption",
    "inference.inUseTitle",
    // Version label: Windows shows the version as its own label; macOS folds it into
    // about.versionLicense. Unused on Windows too, so it is a candidate for deletion.
    "about.version",
];

#[test]
fn shared_texts_match() {
    let macos = parse_macos_texts(MACOS_LOCALIZATION);
    let windows = windows_texts();
    let mut failures = Vec::new();

    for lang in LANGUAGES {
        let mac_texts = &macos[lang];
        let win_texts = &windows[lang];

        for (key, mac_text) in mac_texts {
            if is_alias(key) || is_macos_only(key) {
                continue;
            }
            let Some(win_text) = win_texts.get(key) else {
                failures.push(format!(
                    "{lang} {key}: no Windows key with this name; add an ALIASES entry, or a MACOS_ONLY entry if only macOS has it"
                ));
                continue;
            };
            if mac_text != win_text && !is_allowed(key) {
                failures.push(format!(
                    "{lang} {key}: macOS={mac_text:?} | Windows={win_text:?}"
                ));
            }
        }

        for &(mac_key, win_key) in ALIASES {
            let mac_text = mac_texts.get(mac_key);
            let win_text = win_texts.get(win_key);
            if mac_text.is_none()
                || win_text.is_none()
                || (mac_text != win_text && !is_allowed(mac_key))
            {
                failures.push(format!(
                    "{lang} {mac_key}: macOS={} | Windows={}",
                    shown(mac_text),
                    shown(win_text)
                ));
            }
        }

        for win_key in win_texts.keys() {
            if mac_texts.contains_key(win_key)
                || is_windows_alias_target(win_key)
                || is_windows_only(win_key)
            {
                continue;
            }
            failures.push(format!(
                "{lang} {win_key}: no macOS key with this name; add an ALIASES entry, or a WINDOWS_ONLY entry if only Windows has it"
            ));
        }
    }

    let report = failures.join("\n");
    assert!(
        failures.is_empty(),
        "macOS and Windows keys differ, are missing or have no counterpart ({} lines). Fix the text, \
         add an ALLOWED entry with a reason for a real platform difference, or list the key in \
         ALIASES, MACOS_ONLY or WINDOWS_ONLY:\n{report}",
        failures.len()
    );
}

#[test]
fn allowed_entries_are_still_different() {
    let macos = parse_macos_texts(MACOS_LOCALIZATION);
    let windows = windows_texts();
    let mut problems = Vec::new();

    for &(key, _) in ALLOWED {
        let win_key = windows_key(key);
        let mut any_difference = false;
        for lang in LANGUAGES {
            match (macos[lang].get(key), windows[lang].get(win_key)) {
                (Some(mac_text), Some(win_text)) => any_difference |= mac_text != win_text,
                (mac_text, win_text) => problems.push(format!(
                    "{lang} {key}: key missing (macOS={} | Windows={})",
                    shown(mac_text),
                    shown(win_text)
                )),
            }
        }
        if !any_difference {
            problems.push(format!(
                "{key}: texts are equal in every language; remove it from ALLOWED"
            ));
        }
    }

    let report = problems.join("\n");
    assert!(
        problems.is_empty(),
        "ALLOWED entries are stale or name keys that are missing:\n{report}"
    );
}

#[test]
fn only_keys_are_really_missing() {
    let macos = parse_macos_texts(MACOS_LOCALIZATION);
    let windows = windows_texts();
    let mut problems = Vec::new();

    for &key in MACOS_ONLY {
        if is_alias(key) {
            problems.push(format!("{key}: listed in MACOS_ONLY and in ALIASES"));
        }
        for lang in LANGUAGES {
            if !macos[lang].contains_key(key) {
                problems.push(format!(
                    "{lang} {key}: not in macOS; remove it from MACOS_ONLY"
                ));
            }
            if windows[lang].contains_key(key) {
                problems.push(format!(
                    "{lang} {key}: Windows has this key; remove it from MACOS_ONLY, and add an ALIASES entry if it means the same"
                ));
            }
        }
    }

    for &key in WINDOWS_ONLY {
        if is_windows_alias_target(key) {
            problems.push(format!("{key}: listed in WINDOWS_ONLY and in ALIASES"));
        }
        for lang in LANGUAGES {
            if !windows[lang].contains_key(key) {
                problems.push(format!(
                    "{lang} {key}: not in Windows; remove it from WINDOWS_ONLY"
                ));
            }
            if macos[lang].contains_key(key) {
                problems.push(format!(
                    "{lang} {key}: macOS has this key; remove it from WINDOWS_ONLY, and add an ALIASES entry if it means the same"
                ));
            }
        }
    }

    let report = problems.join("\n");
    assert!(
        problems.is_empty(),
        "MACOS_ONLY or WINDOWS_ONLY entries are stale:\n{report}"
    );
}

#[test]
fn page_order_matches() {
    let macos = parse_macos_pages(MACOS_SETTINGS_NAVIGATION);
    let windows = parse_settings_window_pages(WINDOWS_SETTINGS_WINDOW);
    assert!(
        macos.len() >= 5,
        "expected at least 5 pages in macOS enum SettingsTab, found {}",
        macos.len()
    );
    assert!(
        windows.len() >= 5,
        "expected at least 5 NavigationViewItem pages in SettingsWindow.xaml, found {}",
        windows.len()
    );
    assert_eq!(
        macos, windows,
        "Settings page order differs: macOS SettingsTab (left) and Windows NavigationView (right)"
    );
}

/// The Home Assistant sensor screen strings, from the "Screen strings" table of
/// specs/archived/home-assistant-sensors/contracts.md: (key, en-US text, pt-BR text). Both
/// platforms must carry each key with exactly these texts. Until the shells have them, this
/// test fails.
const SCREEN_STRINGS: &[(&str, &str, &str)] = &[
    ("sensors.server.title", "Home Assistant", "Home Assistant"),
    (
        "sensors.server.toggle",
        "Connect to Home Assistant",
        "Conectar ao Home Assistant",
    ),
    ("sensors.address.label", "Address", "Endereço"),
    (
        "sensors.address.invalid",
        "Enter an address such as http://homeassistant.local:8123.",
        "Informe um endereço como http://homeassistant.local:8123.",
    ),
    (
        "sensors.address.insecure",
        "With http, the token crosses your network unencrypted.",
        "Com http, o token trafega pela rede sem criptografia.",
    ),
    ("sensors.token.label", "Access token", "Token de acesso"),
    (
        "sensors.token.help",
        "Create a long-lived access token in Home Assistant, in your profile under Security. A token can do everything its user can: use a non-administrator user made for this app.",
        "Crie um token de acesso de longa duração no Home Assistant, no seu perfil, em Segurança. O token pode tudo o que o usuário dele pode: use um usuário sem administração criado para este app.",
    ),
    (
        "sensors.token.saved",
        "Saved. Type to replace it.",
        "Salvo. Digite para substituir.",
    ),
    (
        "sensors.token.saveFailed",
        "The token could not be saved.",
        "Não foi possível salvar o token.",
    ),
    (
        "sensors.token.unreadable",
        "The saved token could not be read. Enter it again.",
        "Não foi possível ler o token salvo. Informe-o novamente.",
    ),
    (
        "sensors.error.unreachable",
        "The server did not answer. Check the address and port.",
        "O servidor não respondeu. Confira o endereço e a porta.",
    ),
    (
        "sensors.error.auth",
        "Home Assistant refused the token.",
        "O Home Assistant recusou o token.",
    ),
    (
        "sensors.error.tlsFailed",
        "The encrypted connection failed. Check that the address accepts https.",
        "A conexão criptografada falhou. Confira se o endereço aceita https.",
    ),
    (
        "sensors.error.subscribeDenied",
        "This user is not allowed to read the chosen entities.",
        "Este usuário não pode ler as entidades escolhidas.",
    ),
    (
        "sensors.add.search",
        "Search by name, value or ID",
        "Buscar por nome, valor ou ID",
    ),
    ("sensors.add.entities", "Sensors found", "Sensores encontrados"),
    ("sensors.add.showAll", "Show all", "Mostrar todos"),
    (
        "sensors.add.typeEntity",
        "Type an entity ID",
        "Digitar um ID de entidade",
    ),
    ("sensors.add.entityId.label", "Entity ID", "ID da entidade"),
    (
        "sensors.add.entityId.invalid",
        "Enter an ID such as sensor.office_illuminance.",
        "Informe um ID como sensor.office_illuminance.",
    ),
    ("sensors.add.listing", "Listing sensors…", "Listando sensores…"),
    ("sensors.add.empty", "No sensor found.", "Nenhum sensor encontrado."),
    (
        "sensors.add.truncated",
        "Only part of the list is shown. Type the entity ID to add one that is missing.",
        "Só parte da lista é mostrada. Digite o ID da entidade para adicionar o que faltar.",
    ),
];

/// Keys that the Home Assistant contract removes from both platforms: the MQTT password (now
/// `sensors.token.*`), the MQTT error `rejected`, the add-dialog fields for topics, values and
/// availability, and the TLS, user name and port settings.
const REMOVED_SCREEN_STRINGS: &[&str] = &[
    "sensors.password.label",
    "sensors.password.saved",
    "sensors.password.unreadable",
    "sensors.password.saveFailed",
    "sensors.error.rejected",
    "sensors.add.topics",
    "sensors.add.typeTopic",
    "sensors.add.topic",
    "sensors.add.field",
    "sensors.add.type",
    "sensors.add.present",
    "sensors.add.absent",
    "sensors.add.availability",
    "sensors.add.refused",
    "availability",
    "sensors.tls.toggle",
    "sensors.tls.notice",
    "sensors.user",
    "sensors.port",
    "sensors.invalid.port",
];

#[test]
fn screen_strings_follow_the_contract_table() {
    let macos = parse_macos_texts(MACOS_LOCALIZATION);
    let windows = windows_texts();
    let mut problems = Vec::new();

    for &(key, en_us, pt_br) in SCREEN_STRINGS {
        for (lang, expected) in [("en-US", en_us), ("pt-BR", pt_br)] {
            for (platform, found) in [
                ("macOS", macos[lang].get(key)),
                ("Windows", windows[lang].get(key)),
            ] {
                if found.map(String::as_str) != Some(expected) {
                    problems.push(format!(
                        "{platform} {lang} {key}: expected {expected:?}, found {}",
                        shown(found)
                    ));
                }
            }
        }
    }
    for &key in REMOVED_SCREEN_STRINGS {
        for lang in LANGUAGES {
            if macos[lang].contains_key(key) {
                problems.push(format!(
                    "macOS {lang} {key}: removed by the contract; delete it"
                ));
            }
            if windows[lang].contains_key(key) {
                problems.push(format!(
                    "Windows {lang} {key}: removed by the contract; delete it"
                ));
            }
        }
    }

    let report = problems.join("\n");
    assert!(
        problems.is_empty(),
        "screen strings differ from the Home Assistant contract table ({} lines):\n{report}",
        problems.len()
    );
}

/// A dialog sets its width limits through the template resources, `ContentDialogMinWidth` and
/// `ContentDialogMaxWidth`, never as `Width` or `MaxWidth` on its `ContentDialog` root. The root is
/// the whole overlay, so a limit there caps the overlay at the left edge and the dialog is not centered.
#[test]
fn content_dialog_roots_do_not_set_width() {
    let mut checked = 0;
    let mut problems = Vec::new();

    // Only the top level of the folder is read: `Generated Files` holds the build's git-ignored copies.
    for entry in fs::read_dir(windows_xaml_dir()).expect("readable Windows XAML folder") {
        let path = entry.expect("readable directory entry").path();
        if path.extension().and_then(|ext| ext.to_str()) != Some("xaml") {
            continue;
        }
        let source = fs::read_to_string(&path).expect("readable XAML file");
        let Some(tag) = content_dialog_root_tag(&source) else {
            continue;
        };
        checked += 1;
        for attribute in ["Width", "MaxWidth"] {
            if has_attribute(&tag, attribute) {
                problems.push(format!(
                    "{}: the ContentDialog root sets {attribute}; move the limit to ContentDialog.Resources as ContentDialogMinWidth or ContentDialogMaxWidth",
                    path.display()
                ));
            }
        }
    }

    assert!(
        checked >= 3,
        "expected at least 3 XAML files with a ContentDialog root, found {checked}"
    );
    let report = problems.join("\n");
    assert!(
        problems.is_empty(),
        "ContentDialog roots set Width or MaxWidth ({} lines):\n{report}",
        problems.len()
    );
}

/// The Windows shell's XAML folder, relative to this crate.
fn windows_xaml_dir() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native/windows/TelaViva")
}

/// The start tag of the root element, from `<ContentDialog` to the first `>`, or None when the root
/// is another element. Comments and the XML declaration are skipped first. `<ContentDialog.Resources>`
/// does not match, because a dot is not whitespace.
fn content_dialog_root_tag(source: &str) -> Option<String> {
    let source = strip_xml_comments(source);
    let mut rest = source.trim_start();
    while let Some(after) = rest.strip_prefix("<?") {
        rest = after.split_once("?>")?.1.trim_start();
    }
    let attributes = rest.strip_prefix("<ContentDialog")?;
    if !attributes.starts_with(char::is_whitespace) {
        return None;
    }
    let end = attributes.find('>')?;
    Some(format!("<ContentDialog{}", &attributes[..end]))
}

/// Whether the start tag sets the attribute `name`. The name must stand alone: `MinWidth` does not
/// match `Width`.
fn has_attribute(tag: &str, name: &str) -> bool {
    tag.match_indices(name).any(|(at, _)| {
        let preceded = tag[..at]
            .chars()
            .next_back()
            .is_some_and(char::is_whitespace);
        let followed = tag[at + name.len()..].trim_start().starts_with('=');
        preceded && followed
    })
}

fn windows_texts() -> BTreeMap<String, Texts> {
    BTreeMap::from([
        (String::from("en-US"), parse_resw(WINDOWS_RESW_EN_US)),
        (String::from("pt-BR"), parse_resw(WINDOWS_RESW_PT_BR)),
    ])
}

fn is_alias(macos_key: &str) -> bool {
    ALIASES.iter().any(|&(mac_key, _)| mac_key == macos_key)
}

fn is_allowed(macos_key: &str) -> bool {
    ALLOWED.iter().any(|&(allowed, _)| allowed == macos_key)
}

fn is_macos_only(macos_key: &str) -> bool {
    MACOS_ONLY.contains(&macos_key)
}

fn is_windows_only(windows_key: &str) -> bool {
    WINDOWS_ONLY.contains(&windows_key)
}

fn is_windows_alias_target(windows_key: &str) -> bool {
    ALIASES.iter().any(|&(_, win_key)| win_key == windows_key)
}

/// The Windows key that holds the same text as a macOS key: the alias target, or the same key.
fn windows_key(macos_key: &str) -> &str {
    ALIASES
        .iter()
        .find(|&&(mac_key, _)| mac_key == macos_key)
        .map_or(macos_key, |&(_, win_key)| win_key)
}

/// Quoted text for a failure line, or `<missing>` when the key is absent.
fn shown(text: Option<&String>) -> String {
    text.map_or_else(|| String::from("<missing>"), |value| format!("{value:?}"))
}

/// Reads the texts of both language arrays in `Localization.swift`. Only string literals inside an
/// array are collected, so code outside the dictionaries is never read. The first occurrence of a
/// key wins, as it does in `AppText.string`.
fn parse_macos_texts(source: &str) -> BTreeMap<String, Texts> {
    let end = source
        .find("static func resolvedLanguage")
        .unwrap_or(source.len());
    let chars: Vec<char> = source[..end].chars().collect();
    let mut languages: BTreeMap<String, Texts> = LANGUAGES
        .iter()
        .map(|lang| (lang.to_string(), Texts::new()))
        .collect();
    let mut current: Option<String> = None;
    let mut i = 0;
    while i < chars.len() {
        match chars[i] {
            ']' => {
                current = None;
                i += 1;
            }
            '"' => {
                let (key, after_key) = read_swift_string(&chars, i);
                i = after_key;
                let colon = skip_whitespace(&chars, i);
                if chars.get(colon) != Some(&':') {
                    continue;
                }
                let value_start = skip_whitespace(&chars, colon + 1);
                match chars.get(value_start).copied() {
                    Some('[') if languages.contains_key(&key) => {
                        current = Some(key);
                        i = value_start + 1;
                    }
                    Some('"') => {
                        let (value, after_value) = read_swift_string(&chars, value_start);
                        i = after_value;
                        if let Some(texts) =
                            current.as_ref().and_then(|lang| languages.get_mut(lang))
                        {
                            texts.entry(key).or_insert(value);
                        }
                    }
                    _ => {}
                }
            }
            _ => i += 1,
        }
    }
    languages
}

/// Reads the cases of `enum SettingsTab` from its first `case` line, which lists them in sidebar
/// order.
fn parse_macos_pages(source: &str) -> Vec<String> {
    let Some(start) = source.find("enum SettingsTab") else {
        return Vec::new();
    };
    let Some(cases) = source[start..]
        .lines()
        .find_map(|line| line.trim_start().strip_prefix("case "))
    else {
        return Vec::new();
    };
    cases
        .split(',')
        .map(|name| name.trim().to_string())
        .collect()
}

/// Reads the `x:Name` of each `NavigationViewItem` in document order, without the `Item` suffix and
/// in lower case.
fn parse_settings_window_pages(source: &str) -> Vec<String> {
    let source = strip_xml_comments(source);
    let mut pages = Vec::new();
    let mut rest = source.as_str();
    while let Some(start) = rest.find("<NavigationViewItem") {
        let element = &rest[start..];
        let Some(tag_end) = element.find('>') else {
            break;
        };
        if let Some(page) =
            xml_attribute(&element[..tag_end], "x:Name").and_then(|name| name.strip_suffix("Item"))
        {
            pages.push(page.to_ascii_lowercase());
        }
        rest = &element[tag_end..];
    }
    pages
}

/// Reads the text of every `<data name="KEY">` element that has a `<value>` child. XML comments are
/// skipped, so sample elements inside a comment are not read. The first occurrence of a name wins.
fn parse_resw(source: &str) -> Texts {
    let source = strip_xml_comments(source);
    let mut texts = Texts::new();
    let mut rest = source.as_str();
    while let Some(start) = rest.find("<data ") {
        let element = &rest[start..];
        let Some(tag_end) = element.find('>') else {
            break;
        };
        let body_and_rest = &element[tag_end + 1..];
        let Some(body_end) = body_and_rest.find("</data>") else {
            break;
        };
        let body = &body_and_rest[..body_end];
        if let (Some(name), Some(text)) = (
            xml_attribute(&element[..tag_end], "name"),
            element_value(body),
        ) {
            texts
                .entry(xml_unescape(name))
                .or_insert_with(|| xml_unescape(text));
        }
        rest = &body_and_rest[body_end..];
    }
    texts
}

/// Decodes the Swift string literal whose opening quote is at `chars[start]`. Returns the text and
/// the index just past the closing quote. Handles \" \\ \n \t and \u{XXXX}; any other escaped
/// character stands for itself.
fn read_swift_string(chars: &[char], start: usize) -> (String, usize) {
    let mut text = String::new();
    let mut i = start + 1;
    while let Some(&c) = chars.get(i) {
        i += 1;
        match c {
            '"' => break,
            '\\' => {
                let Some(&escaped) = chars.get(i) else {
                    break;
                };
                i += 1;
                match escaped {
                    'n' => text.push('\n'),
                    't' => text.push('\t'),
                    'u' => match unicode_escape(chars, i) {
                        Some((decoded, next)) => {
                            text.push(decoded);
                            i = next;
                        }
                        None => break,
                    },
                    other => text.push(other),
                }
            }
            other => text.push(other),
        }
    }
    (text, i)
}

/// Decodes the `{XXXX}` part of a `\u{XXXX}` escape whose opening brace is at `chars[open]`.
/// Returns the character and the index just past the closing brace.
fn unicode_escape(chars: &[char], open: usize) -> Option<(char, usize)> {
    if chars.get(open) != Some(&'{') {
        return None;
    }
    let close = open + chars.get(open..)?.iter().position(|&c| c == '}')?;
    let hex: String = chars[open + 1..close].iter().collect();
    let code = u32::from_str_radix(&hex, 16).ok()?;
    Some((char::from_u32(code)?, close + 1))
}

fn skip_whitespace(chars: &[char], mut i: usize) -> usize {
    while chars.get(i).is_some_and(|c| c.is_whitespace()) {
        i += 1;
    }
    i
}

/// Removes XML comments. An unterminated comment drops the rest of the document.
fn strip_xml_comments(source: &str) -> String {
    let mut out = String::with_capacity(source.len());
    let mut rest = source;
    while let Some(start) = rest.find("<!--") {
        out.push_str(&rest[..start]);
        let comment = &rest[start..];
        let Some(end) = comment.find("-->") else {
            return out;
        };
        rest = &comment[end + "-->".len()..];
    }
    out.push_str(rest);
    out
}

/// Returns the raw value of the attribute `name` in a start tag such as `<data name="KEY" ...>`.
fn xml_attribute<'a>(tag: &'a str, name: &str) -> Option<&'a str> {
    let pattern = format!(" {name}=\"");
    let start = tag.find(pattern.as_str())? + pattern.len();
    let value = &tag[start..];
    Some(&value[..value.find('"')?])
}

/// Returns the raw text of the `<value>` child of a `<data>` element body.
fn element_value(body: &str) -> Option<&str> {
    let open = "<value>";
    let start = body.find(open)? + open.len();
    let value = &body[start..];
    Some(&value[..value.find("</value>")?])
}

/// Decodes the XML entities and character references in `text`. Unknown entities are kept as written.
fn xml_unescape(text: &str) -> String {
    let mut out = String::with_capacity(text.len());
    let mut rest = text;
    while let Some(amp) = rest.find('&') {
        out.push_str(&rest[..amp]);
        let entity_text = &rest[amp + 1..];
        let Some(semicolon) = entity_text.find(';') else {
            out.push_str(&rest[amp..]);
            return out;
        };
        match xml_entity(&entity_text[..semicolon]) {
            Some(c) => out.push(c),
            None => out.push_str(&rest[amp..amp + semicolon + 2]),
        }
        rest = &entity_text[semicolon + 1..];
    }
    out.push_str(rest);
    out
}

fn xml_entity(entity: &str) -> Option<char> {
    match entity {
        "amp" => Some('&'),
        "lt" => Some('<'),
        "gt" => Some('>'),
        "quot" => Some('"'),
        "apos" => Some('\''),
        _ => numeric_entity(entity),
    }
}

fn numeric_entity(entity: &str) -> Option<char> {
    let code: u32 = if let Some(hex) = entity.strip_prefix("#x") {
        u32::from_str_radix(hex, 16).ok()?
    } else {
        entity.strip_prefix('#')?.parse().ok()?
    };
    char::from_u32(code)
}

#[test]
fn macos_texts_parser_reads_pairs_and_stops_at_the_dictionaries_end() {
    let source = r#"enum AppText {
    static let translations: [String: [String: String]] = [
        "en-US": ["app":"TelaViva OLED", "quote" : "say \"hi\"\n\tand \u{00E9}"],
        "pt-BR": [
            "app": "TelaViva OLED"
        ]
    ]

    static let keepAwakeTranslations: [String: [String: String]] = [
        "en-US": [
            "keepAwake.toggle": "Keep awake",
        ],
        "pt-BR": []
    ]

    static func resolvedLanguage(_ locale: String?) -> String {
        "en-US": ["ignored": "code after the dictionaries"]
    }
}"#;
    let texts = parse_macos_texts(source);
    assert_eq!(texts["en-US"].len(), 3);
    assert_eq!(texts["en-US"]["app"], "TelaViva OLED");
    assert_eq!(texts["en-US"]["quote"], "say \"hi\"\n\tand \u{e9}");
    assert_eq!(texts["pt-BR"]["app"], "TelaViva OLED");
    assert!(!texts.values().any(|lang| lang.contains_key("ignored")));
    assert_eq!(parse_macos_texts(&source.replace('\n', "\r\n")), texts);
}

#[test]
fn resw_parser_skips_comments_and_unescapes_values() {
    let source = r#"<?xml version="1.0" encoding="utf-8"?>
<root>
  <!-- <data name="sample" xml:space="preserve"><value>Sample</value></data> -->
  <data name="a.b" xml:space="preserve">
    <value>Fish &amp; chips &lt;3 &quot;ok&quot; &apos;x&apos; &#233; &#xE9;</value>
  </data>
</root>
"#;
    let texts = parse_resw(source);
    assert_eq!(texts.len(), 1);
    assert_eq!(texts["a.b"], "Fish & chips <3 \"ok\" 'x' \u{e9} \u{e9}");
    assert_eq!(parse_resw(&source.replace('\n', "\r\n")), texts);
}

#[test]
fn settings_window_parser_reads_nav_items_in_order() {
    let source = r#"<Grid>
  <NavigationView x:Name="Nav">
    <NavigationViewItem x:Name="GeneralItem" />
    <NavigationViewItem x:Name="AboutItem" />
  </NavigationView>
  <!-- <NavigationViewItem x:Name="HiddenItem" /> -->
</Grid>"#;
    assert_eq!(parse_settings_window_pages(source), ["general", "about"]);
}

#[test]
fn macos_pages_parser_reads_the_enum_case_line() {
    let source = r#"enum SettingsTab: String, CaseIterable, Hashable {
    case general, protection, keyboard

    var titleKey: String { "settings.tab.\(rawValue)" }

    var symbolName: String {
        switch self {
        case .general: return "gearshape.fill"
        }
    }
}"#;
    let expected = ["general", "protection", "keyboard"];
    assert_eq!(parse_macos_pages(source), expected);
    assert_eq!(parse_macos_pages(&source.replace('\n', "\r\n")), expected);
}

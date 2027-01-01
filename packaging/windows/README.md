# Windows release package

The Windows release is an unpackaged zip with a per-user installer. It does not
use MSIX, and neither the build nor the installer needs administrator rights.
Build output is `dist\TelaVivaOLED-<version>-win-x64.zip`.

## Build

### One command build

From the repository root, run:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-windows.ps1
```

The script checks the prerequisites, fetches the pinned ONNX Runtime on the first
run, builds the app, runs `tests.exe`, and prints the zip's SHA-256. It runs from
any directory. Options:

- `-Configuration Release|Debug` selects the build configuration (default `Release`).
- `-SkipTests` skips `tests.exe`.
- `-NoZip` writes `dist\TelaVivaOLED` only, without the zip.
- `-Help` prints the usage and exits.

After the tests, the script scans `dist\TelaVivaOLED\TelaViva.exe` and, unless `-NoZip` is given, the zip with Microsoft Defender's `MpCmdRun.exe` in detection-only mode (`-DisableRemediation`). A detection fails the build and nothing is removed, so the flagged output must not be installed or released. If `MpCmdRun.exe` is missing or the scan cannot run, the script prints `Defender scan skipped` and continues. It never changes Defender settings or adds exclusions.

Prerequisites:

- Windows 11 x64 with Windows PowerShell 5.1.
- Rust stable for `x86_64-pc-windows-msvc`, with `cargo` and `rustc` on PATH or in `%USERPROFILE%\.cargo\bin`.
- Visual Studio 2022 with the Desktop development with C++ workload, the Roslyn compiler (`Microsoft.VisualStudio.Component.Roslyn.Compiler`) and Windows 11 SDK 10.0.26100.
- The Windows App SDK C++ component `Microsoft.VisualStudio.ComponentGroup.WindowsAppSDK.Cpp`. Add it in the Visual Studio Installer; the script never installs components.

### Build steps

From the repository root, after the solution builds:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File packaging\windows\build-app.ps1
```

The script builds the Rust DLLs and the solution, assembles `dist\TelaVivaOLED`,
writes the zip next to it and prints the zip's SHA-256. Use `-NoZip` to stop
after the folder. The zip holds the same folder at its root, plus the installer,
the uninstaller, this README and `licenses\`.

## Install

1. Extract the zip to any folder, for example `Downloads\TelaVivaOLED`.
2. In that folder, run:

   ```powershell
   powershell -NoProfile -ExecutionPolicy Bypass -File .\Install-TelaVivaOLED.ps1
   ```

The app is installed to `%LOCALAPPDATA%\Programs\TelaVivaOLED`, and a Start menu
shortcut is created. The app is also listed in Settings > Apps. Run the installer
again to upgrade in place. Quit TelaViva OLED first, because the installer stops a
running copy from the install folder.

Options:

- `-InstallDir <path>` installs somewhere other than the default folder.
- `-NoStartMenu` skips the Start menu shortcut.
- `-LaunchAtLogin` also starts the app at sign-in. You can turn this on in the app instead.
- `-WhatIf` lists the changes without making them.

## Uninstall

Use Settings > Apps, or run `Uninstall-TelaVivaOLED.ps1` from the install folder.
It stops the app, removes the launch-at-sign-in entry, the Start menu shortcut,
the Settings > Apps entry and the install folder.

Your settings, calibration, logs and saved Home Assistant access tokens are kept. To delete them too, run:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File "$env:LOCALAPPDATA\Programs\TelaVivaOLED\Uninstall-TelaVivaOLED.ps1" -RemoveUserData
```

`-RemoveUserData` also deletes the `HKCU\Software\TelaVivaOLED` registry key, which holds the automatic update check settings, and the saved sensor credentials in Windows Credential Manager (the generic entries named `TelaVivaOLED/homeassistant/<address>`, and the credentials saved by an earlier version's sensor support). Interactive runs ask you to type `DELETE` before the folder, the key and the credentials are removed.

For scripts and CI, add `-Quiet`. It never prompts and does not pause at the end.
With `-Quiet -RemoveUserData` the data folder, the registry key and the saved credentials are deleted without the `DELETE`
question, so only pass that pair when you mean it. The exit code is `0` when every
step succeeded and `1` when one failed; the failed step is named on stderr. Add
`-WhatIf` to preview the changes without making them.

## Windows SmartScreen

Release builds are not code-signed yet, so Windows may show "Windows protected
your PC" when you first run `TelaViva.exe`. Choose **More info**, then **Run
anyway**. Only do this for a zip you downloaded from the project and checked
against the SHA-256 printed by the build.

## Where data lives

- App files: `%LOCALAPPDATA%\Programs\TelaVivaOLED` (installer default)
- Settings, calibration and logs: `%LOCALAPPDATA%\TelaVivaOLED`
- Automatic update check switch and time of the last attempt: the `AutoUpdateCheck` and `LastUpdateAttempt` values under `HKCU\Software\TelaVivaOLED`, not in `settings.json`
- Launch at sign-in: the `TelaVivaOLED` value under
  `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`
- Settings > Apps entry: `HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\TelaVivaOLED`
- Saved Home Assistant access tokens: generic Windows Credential Manager entries named `TelaVivaOLED/homeassistant/<address>`, one per Home Assistant address. They are not in `settings.json`.

## Pin the tray icon

On Windows 11, open Settings > Personalization > Taskbar > Other system tray
icons, then turn on TelaViva OLED. Windows hides new tray icons by default.

## Privacy

TelaViva OLED does not send telemetry. It has two network uses. The update check is an anonymous HTTPS
GET to the GitHub releases API, which looks for a newer version of the app. On Windows
it is made when the About page is open, when **Check now** is pressed and, automatically,
at launch if a check is due and then at most once every 6 hours while the app runs. The
automatic check is on by default and can be turned off with **Check for updates
automatically** in Settings > About. As with any request, GitHub sees your IP address.
Apart from the standard HTTPS headers, it sends nothing but the app version in the
`User-Agent` header, and it downloads nothing.

The Home Assistant sensor connection is optional and off by default. When you turn it on, the
app connects only to the one Home Assistant server you configure, over `wss://` (HTTPS) or
`ws://` (plain HTTP). It only reads the entities you choose and never calls a service or changes
anything in Home Assistant. A certificate that Windows does not trust is refused; the app never
ignores certificate errors. Without HTTPS, the access token and the sensor values cross the
network unencrypted. The access token is kept in the Windows Credential Manager, never in
`settings.json`.

Camera frames never leave the device; they are processed locally.

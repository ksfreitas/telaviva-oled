<p align="center">
  <img src="assets/branding/app-icon.svg" alt="TelaViva OLED icon" width="112">
</p>

<h1 align="center">TelaViva OLED</h1>

<p align="center">
  Control the brightness and volume of your external monitors from the menu bar or system tray,<br>
  and protect OLED panels by dimming them when nobody is in front of the screen.
</p>

<p align="center">
  <a href="https://github.com/ksfreitas/telaviva-oled/actions/workflows/macos.yml"><img alt="macOS checks" src="https://github.com/ksfreitas/telaviva-oled/actions/workflows/macos.yml/badge.svg"></a>
  <a href="https://github.com/ksfreitas/telaviva-oled/actions/workflows/windows.yml"><img alt="Windows checks" src="https://github.com/ksfreitas/telaviva-oled/actions/workflows/windows.yml/badge.svg"></a>
  <a href="LICENSE"><img alt="License: MIT" src="https://img.shields.io/badge/license-MIT-blue.svg"></a>
  <img alt="Platforms: macOS and Windows" src="https://img.shields.io/badge/platforms-macOS%20%7C%20Windows-lightgrey.svg">
</p>

## Highlights

- **Every external monitor in one place.** A brightness slider and a volume slider per monitor, sent over DDC/CI. Controls a monitor does not support are shown as unavailable instead of failing silently.
- **Presence protection (optional).** Local face detection dims a monitor when you step away and restores it when you come back. It detects any face: it never identifies anyone and needs no enrollment. Poor lighting pauses detection instead of being mistaken for absence. On Windows, a camera with an infrared sensor reads presence from that sensor, day and night, with color as the fallback.
- **Screensaver protection (optional).** Dim each monitor to a brightness you choose while the screensaver runs.
- **Keep awake while present (optional).** Keep presence monitoring active independently of brightness protection and request that automatic screensaver, locking and sleep wait while a face is detected. On macOS this uses system activity requests; on Windows it holds a system and display request and sends one zero-displacement mouse move per second. Those requests are released when the absence is confirmed, or when detection is unavailable. Manual lock and sleep take precedence.
- **Act after confirmed absence (optional; macOS and Windows).** After the display has been dimmed for absence, the session locks or the OS screensaver starts if nobody is detected again after a wait of 1 to 300 seconds and the camera image has enough light. With a sensor source, the sensor's confirmed absence replaces the camera check and the light rule. It never unlocks the session or wakes the computer. See the [user guide](docs/user-guide.md#lock-the-screen-after-confirmed-absence).
- **Battery aware.** Brightness protection pauses on battery by default. With Keep awake while present enabled, on macOS or Windows, the camera's battery and brightness gates are overridden while it is enabled.
- **Follow your laptop (optional).** On a MacBook or a Windows laptop, external monitors can follow the built-in panel's brightness, including its automatic brightness, through calibration points you manage.
- **Home Assistant sensors (optional).** A numeric sensor, such as a light sensor, can set external monitor brightness, and a yes-or-no sensor, such as an occupancy sensor, can report presence. Off by default, the app reads the states of the one Home Assistant server you configure and never calls a service. See the [user guide](docs/user-guide.md#home-assistant-sensors).
- **Protect the laptop screen.** The built-in screen of a MacBook or a Windows laptop dims like an external monitor when you step away or the screensaver starts, and is restored afterwards. An optional setting turns off the system's automatic brightness while the screen is protected. A **Monitored display** choice (Automatic by default, remembered by priority like the camera) decides when the camera runs, and the built-in camera is ignored while the lid is closed.
- **Hardware keys (optional).** Volume, mute and (on macOS) brightness keys can drive the external monitor. An on-screen indicator, like the system one, shows the new volume (and on macOS the new brightness) on the monitor that changed; each can be turned off. The Windows side is built.
- **Selectable inference device.** Automatic uses a validated integrated GPU on Windows or validated CoreML on Apple Silicon, with CPU fallback on both platforms. Neural Engine and GPU selections on macOS are preferences; CoreML may run unsupported operations on the CPU.
- **Private by design.** Everything runs on your device, with no telemetry and no stored camera images. See [Privacy](#privacy).
- **English and Portuguese.** The interface is available in English (US) and Portuguese (Brazil).

## Platform support

| | macOS | Windows |
| --- | --- | --- |
| Requirements | Apple Silicon, macOS 14 or later | Windows 11 x64 |
| Interface | SwiftUI and AppKit, menu bar | WinUI 3, system tray with a flyout |
| Distribution | Zip from GitHub Releases, ad-hoc signed and not notarized, or built locally | Per-user zip with an installer script, unsigned |
| Not supported yet | Intel Macs | Windows 10, ARM64 |
| Laptop follow | MacBook | Laptop (called Notebook in Portuguese) |
| Built-in screen protection | MacBook | Laptop (called Notebook in Portuguese) |

Both apps are native shells over one shared Rust core, with face detection through ONNX Runtime. Both use the RetinaFace MobileNet0.25 model (MIT code, ONNX export by Axelera) ([ADR 0042](adr/0042-occlusion-robust-face-detection.md)). The design is recorded in [`ARCHITECTURE.md`](ARCHITECTURE.md) and the [architecture decision records](adr/).

## Status

The current release is version 0.1.9, dated 2026-12-26, with these limits:

- DDC support depends on the monitor, the port, the cable, any adapter or dock, and the graphics hardware. It is not uniform.
- The Windows build is not code-signed, and the macOS app is ad-hoc signed and not notarized, so each system may warn the first time you open a downloaded copy.
- Setting brightness to zero does not guarantee that an OLED panel turns completely off, and it does not prevent all burn-in.

## Install

### Windows

The Windows release is a per-user zip. Neither building nor installing needs administrator rights.

1. Get `TelaVivaOLED-<version>-win-x64.zip` from the [GitHub Releases](https://github.com/ksfreitas/telaviva-oled/releases) page, or build it yourself with `scripts\build-windows.ps1` (see [Build from source](#build-from-source)). Check the zip against its SHA-256.
2. Extract the zip and run:

   ```powershell
   powershell -NoProfile -ExecutionPolicy Bypass -File .\Install-TelaVivaOLED.ps1
   ```

3. Start TelaViva OLED from the Start menu. Windows 11 may hide a new tray icon in the overflow area: open Settings > Personalization > Taskbar > Other system tray icons and turn it on.

The app installs to `%LOCALAPPDATA%\Programs\TelaVivaOLED`. Because the build is unsigned, SmartScreen may show "Windows protected your PC" the first time: choose **More info**, then **Run anyway**, and only for a zip you downloaded from this project and checked. To uninstall, use Settings > Apps, or run `Uninstall-TelaVivaOLED.ps1` from the install folder; your settings stay in `%LOCALAPPDATA%\TelaVivaOLED` unless you pass `-RemoveUserData`, which also deletes the `HKCU\Software\TelaVivaOLED` registry key and the saved Home Assistant access tokens in Windows Credential Manager. All options are in the [Windows packaging guide](packaging/windows/README.md).

### macOS

The macOS release is a zip of an ad-hoc signed app for Apple Silicon, macOS 14 or later.

1. Get `TelaVivaOLED-<version>-macos-arm64.zip` from the [GitHub Releases](https://github.com/ksfreitas/telaviva-oled/releases) page, or build the app yourself (see [Build from source](#build-from-source)). Check the zip against its SHA-256.
2. Extract the zip and move `TelaViva OLED.app` to your Applications folder.
3. Open it. The app is not notarized, so macOS blocks the first launch of a downloaded copy: open System Settings > Privacy & Security and choose **Open Anyway** for TelaViva OLED. Do this only for a zip you downloaded from this project and checked.

To run a local build instead:

```sh
open 'build/macos/TelaViva OLED.app'
```

Both the release and the local build are ad-hoc signed. Developer ID signing and notarization are not used. See the [macOS packaging guide](packaging/macos/README.md).

## Getting started

1. Open the app from the menu bar (macOS) or the tray icon (Windows). The icon shows presence: a filled dot when a face is detected, no dot when no face is detected or presence is off, suspended or unavailable, and a dot outline when light is insufficient. With the Sensor or Camera and sensor presence source, the icon follows the presence that the core reports, with the same dot rules but no outline.
2. Adjust brightness and volume for each detected external monitor. The popup fits one to three monitors and scrolls beyond that.
3. Open **Settings** to choose the language, the camera, the sampling intervals, battery behavior, launch at login and the keyboard steps.
4. Turn on **presence protection** and grant camera access. After a face, the monitor dims only when the first check without a face and the three checks that follow it, one second apart, all find nobody. A returning face restores it. See [How it works](docs/user-guide.md#how-it-works).
5. Optionally turn on **screensaver protection** and pick a **Protection brightness** for each monitor. Each monitor also has a switch that includes it in or excludes it from OLED protection.
6. Open **Settings > About** to see the version and whether a newer release exists. The app only informs you; it never downloads or installs an update.

The [user guide](docs/user-guide.md) covers presence timing, protection reasons, laptop screen protection and the monitored display, Laptop follow and calibration, keyboard routing, Windows specifics and limits.

## Privacy

- Everything runs locally and the app has no telemetry.
- Camera frames are processed in memory and are never stored, transmitted or logged. Device identifiers are not logged.
- Diagnostic logs show a monitor only as a short hashed id, never by its serial number, name or connection path.
- Presence means detecting any face. The app does not identify people or enroll faces.
- On Windows only, a camera's infrared sensor can be used for presence. It is processed locally, its frames stay in memory only, and nothing is stored or sent. The app never reads or uses Windows Hello templates or other biometric data. macOS does not use it.
- The app has two network uses. The update check is an anonymous HTTPS GET to the GitHub releases API (`ksfreitas/telaviva-oled`) that looks for a newer version. It is made when the About page is open, when **Check now** is pressed and, on macOS and Windows, automatically at launch if a check is due and then at most once every 6 hours while the app runs. The automatic check is on by default and can be turned off in **Settings > About**. As with any request, GitHub sees your IP address; the automatic check makes at most one request every 6 hours. The request sends nothing but the app version in the `User-Agent` header, and it downloads nothing.
- The second network use is the optional Home Assistant connection, off by default. When you turn it on, the app connects only to the one Home Assistant server you configure, by `http` or `https`. It only reads entity states over the WebSocket API and never calls a service. Over `http`, the access token and the sensor values cross your network unencrypted; use `https` to encrypt them. The access token is kept in the macOS Keychain or the Windows Credential Manager, never in `settings.json`, and it is sent only to that server. See [ADR 0061](adr/0061-home-assistant-sensors.md).

## Build from source

### macOS

Requirements: Apple Silicon, macOS 14 or later, Xcode command-line tools and macOS SDK, stable Rust and Python 3. From the repository root:

```sh
./scripts/build-macos.sh
```

The script creates `build/macos/TelaViva OLED.app`. On the first build it downloads the pinned ONNX Runtime and verifies its checksums; the app itself never downloads runtime files. Run `./scripts/build-macos.sh --help` for usage.

### Windows

Requirements: Windows 11 x64, Windows PowerShell 5.1, stable Rust for `x86_64-pc-windows-msvc`, and Visual Studio 2022 with the Desktop development with C++ workload, the Roslyn compiler, the Windows 11 SDK 10.0.26100 and the Windows App SDK C++ component. From the repository root:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-windows.ps1
```

The script fetches the pinned ONNX Runtime on the first run, builds the app, runs the native tests and writes `dist\TelaVivaOLED-<version>-win-x64.zip`, printing its SHA-256. Options and prerequisites are in the [Windows packaging guide](packaging/windows/README.md).

### Tests and checks

The shared Rust checks run on both platforms. The integration test that executes the pinned model needs the ONNX Runtime fetched by the build script, so CI skips it:

```sh
cargo fmt --all -- --check
cargo test --workspace --all-targets --locked -- --skip bundled_runtime_executes_pinned_model_on_cpu
cargo clippy --workspace --all-targets --locked -- -D warnings
```

After fetching the runtime, run `cargo test --workspace --all-targets --locked` to include it. The macOS shell has shell-script test suites under `tools/tests/` (`tools/tests/test-core-bridge.sh` needs `libtelaviva_core.a` built first); the Windows shell tests run as part of `scripts\build-windows.ps1`. The Home Assistant sensor tests use the fake server `tools/tests/ha-test-server.mjs` and need Node.js; on Windows they print a notice and pass without it, unless `TELAVIVA_REQUIRE_NODE=1` makes them fail (CI sets it).

## Repository layout

- `crates/telaviva-core/`: shared settings, protection policy and the C ABI.
- `crates/telaviva-inference/`: image-quality assessment and local RetinaFace inference, with YuNet kept as the benchmark baseline.
- `native/macos/`: SwiftUI/AppKit shell and macOS device adapters.
- `native/windows/`: WinUI 3 shell, the Windows platform layer and tests.
- `include/`: C headers used by the native shells.
- `assets/`: face model and branding sources.
- `packaging/` and `scripts/`: build and packaging for each platform.
- `tools/`: test scripts, icon generation and the inference runtime fetcher.
- `licenses/`: third-party license notices and provenance.

## Documentation

- [User guide](docs/user-guide.md): how each feature behaves.
- [Styleguide](docs/styleguide.md): the visual language of both apps: palette, type, controls, status, and the popup and Settings anatomy.
- [`ARCHITECTURE.md`](ARCHITECTURE.md) and [`api.md`](api.md): the design and the native C ABI.
- [`adr/`](adr/): architecture decision records.
- [`specs/`](specs/): archived requirements, plans and validation evidence.
- [`CHANGELOG.md`](CHANGELOG.md): release history.

## Contributing

Issues and pull requests are welcome. Before you start, read [`AGENTS.md`](AGENTS.md) and [`ARCHITECTURE.md`](ARCHITECTURE.md). A few rules to know up front:

- A change applies to macOS and Windows together, with equivalent behavior, English (US) and Portuguese (Brazil) strings and tests on each, unless the maintainer scopes it to one platform.
- Redistributed dependencies and assets must be open source. Any new network use needs an architecture decision record first.
- Documentation and commit messages are in English (US).

## License

TelaViva OLED is licensed under the [MIT License](LICENSE). Third-party dependency, model, runtime and DDC attribution records are in [`licenses/`](licenses/README.md); those notices remain separate from the project's license. The Windows build redistributes the Windows App SDK and WinUI 3 runtime under Microsoft Software License Terms; see [`licenses/windows/`](licenses/windows/README.md).

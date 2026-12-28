# powera-mac-adapter

**English** | [Español](README.es.md)

Plug-and-play adapter for wired **PowerA Xbox Series X|S** controllers on **macOS**—works in **Microsoft Edge / Google Chrome / Firefox** and in **native macOS apps**. Runs completely in user space with **zero external dependencies**, **without disabling SIP**, and **without modifying controller firmware**. Includes a bilingual **English / Spanish** UI that follows your system/browser language automatically.

## Table of Contents

- [Choose Your Setup](#choose-your-setup)
- [Option A Browser Only WebUSB](#option-a-browser-only-webusb)
- [Option B Automatic macOS Menu Bar App](#option-b-automatic-macos-menu-bar-app)
- [Supported Hardware](#supported-hardware)
- [Advanced CLI Tools and Diagnostics](#advanced-cli-tools-and-diagnostics)
- [Architecture and Repository Structure](#architecture-and-repository-structure)
- [Current Scope and Limitations](#current-scope-and-limitations)

## Choose Your Setup

| Goal | Setup | Terminal needed? |
| --- | --- | --- |
| **Only browser games** (Amazon Luna, Xbox Cloud Gaming, web testers) | **Option A — WebUSB extension** (Edge/Chrome) | No (no build, no server) |
| **Browser + native macOS apps** (Edge/Chrome/Firefox, auto-launch on plug-in) | **Option B — Menu Bar App (`launchd`)** | Only once to install *(or download a Release)* |

> **Important:** macOS allows only **one** owner per USB interface at a time. The browser extension now defaults to **Auto** mode: it automatically uses the Menu Bar App / **Bridge WebSocket** when running, and falls back to **WebUSB** on Edge/Chrome when it is not.

## Option A Browser Only WebUSB

No Xcode, no `make`, no background process.

1. **Plug in** your PowerA controller over USB.
2. **Load the unpacked extension** in Edge or Chrome:
   - **Edge:** `edge://extensions` → enable **Developer mode** → **Load unpacked** → select `extension/`.
   - **Chrome:** `chrome://extensions` → enable **Developer mode** → **Load unpacked** → select `extension/`.
3. **Authorize USB (one-time):** open the **PowerA MacAdapter** popup (auto-localized **EN / ES**, with an **EN/ES** toggle in the header), keep **Auto** or **WebUSB** selected, click **Authorize USB controller**, then in `pair.html` click **Select PowerA USB controller** and pick your controller.
4. **Check `ON` and play:** test with `web/tester.html` (**Gamepad API** mode), `https://hardwaretester.com/gamepad`, `https://luna.amazon.com`, or `https://www.xbox.com/play`.

> **Firefox:** Firefox does not support WebUSB, so it works with **Option B** (Menu Bar App / Bridge WebSocket). Run `make extensions` (or download `powera-extension-firefox-v*.xpi` from GitHub Releases) and load `build/extension-firefox/manifest.json` via `about:debugging#/runtime/this-firefox` → **Load Temporary Add-on...**.

| Badge | Color | Meaning |
| --- | --- | --- |
| `ON` | Green | Controller connected and active. |
| `WAIT` | Amber | Extension active, waiting for controller (or USB not yet authorized). |
| `OFF` | Gray | Extension disabled or WebSocket bridge disconnected. |

> **Daily use:** once authorized, unplugging and replugging reconnects automatically (*hot-plug*). From the popup you can tune **Deadzone** (`10%` default) and **Share as Guide button**.

## Option B Automatic macOS Menu Bar App

Best daily experience if you use **both** Chromium browsers and native macOS apps: a controller icon appears automatically next to the clock when you plug in the USB cable and closes itself when you unplug it (**0% CPU while unplugged**).

### 1. Install once

**From GitHub Releases (no Xcode needed):** download `PowerA-MacAdapter-v*-macos.dmg` or `.zip` (universal `arm64` + `x86_64`), unzip/open it, and run `./install-launchagent.sh` *(it installs the prebuilt app automatically)*.

**Or build from source** (requires Xcode Command Line Tools / `clang`):

```bash
./scripts/install-launchagent.sh
```

This builds `PowerA MacAdapter.app`, installs it to `~/Applications/PowerA MacAdapter.app` *(visible in Finder/Spotlight)*, and registers a `launchd` USB listener for `0x20d6:0x200a`.

### 2. One-time setup

1. In the **PowerA MacAdapter** browser extension popup (Edge / Chrome / Firefox), keep **Auto** mode selected *(connects to the Menu Bar App automatically with zero USB conflicts)*.
2. The first time the controller icon appears next to the clock, click it → **Accessibility required — Open Settings...** *(or Spanish equivalent)* and enable **PowerA MacAdapter** under **System Settings → Privacy & Security → Accessibility** *(no SIP change needed)*. You can switch UI language anytime under **Language / Idioma**.

### 3. Daily use (plug & play)

- **Plug in USB:** the controller icon appears automatically next to the clock.
- **In Edge / Chrome / Brave / Arc / Vivaldi / Firefox / Zen / LibreWolf:** behaves as a standard W3C Xbox controller with dual-rumble *(keyboard/mouse pauses automatically)*.
- **In any native macOS app:** switches automatically to keyboard/mouse/scroll mapping using the selected profile.
- **Unplug USB:** releases all keys, closes the WebSocket, and quits cleanly.
- **Test every button visually:** click the menu bar icon → **Controller Tester...** (`Cmd+T`) to open the native paintable Xbox silhouette (pauses keyboard/mouse while open, tracks `18/18` tested buttons, stick range trails, and includes a **Test Rumble** button).

### Included profiles (switch anytime from the menu bar icon)

| Profile | Description |
| --- | --- |
| `desktop-media.json` | Mouse cursor on left stick, natural scroll on right stick, browser/media shortcuts (`cmd+left_bracket`, `cmd+right_bracket`, `cmd+tab`). |
| `fps-wasd.json` | WASD on left stick, smooth mouse look on right stick, triggers for aim/fire (`LT`/`RT`). |
| `platformer-arrows.json` | Arrow keys shared by left stick and D-Pad (with refcounting), `Z`/`X`/`C`/`V` face buttons, right stick disabled. |
| `Solo WebSocket` | Disables keyboard/mouse mapping and exposes only the WebSocket gamepad. |

### Useful commands

```bash
make cert                                        # One-time local cert so Accessibility survives updates
make update                                      # Rebuild, re-sign, refresh extensions & relaunch live
make app && open "build/PowerA MacAdapter.app"   # Try manually without installing LaunchAgent
./scripts/uninstall-launchagent.sh               # Remove LaunchAgent and installed app
tail -f ~/Library/Logs/powera-mac-adapter.log    # Inspect LaunchAgent logs
```

> **Effortless updates:** run `make cert` once to create a free local Code Signing certificate (`PowerA MacAdapter Local`) in your Keychain. After that, `make update` rebuilds, signs with your certificate, refreshes browser extensions, and relaunches the app automatically without unplugging USB or re-granting Accessibility. Without a local certificate, ad-hoc upgrades automatically clear stale macOS Accessibility entries (`tccutil reset Accessibility com.powera.macadapter`).

## Supported Hardware

| Commercial Model | USB Name | Manufacturer | VID / PID | Protocol | Status |
| --- | --- | --- | --- | --- | --- |
| PowerA Enhanced Wired Controller (Xbox Series X\|S) | `Xbox Series X EnWired Controller Blue inline` | `BDA` | `0x20d6` / `0x200a` | Xbox GIP (`0xff/0x47/0xd0`) | Verified (250 Hz, 18 buttons, analog sticks/triggers, Share, rumble) |

For the full technical specification (USB descriptors, IOKit/WebUSB initialization, byte-by-byte GIP packet map, resting drift, and WebSocket contract), see [docs/powera-20d6-200a.md](docs/powera-20d6-200a.md) *(in Spanish)*. The full Spanish guide is at [README.es.md](README.es.md).

## Advanced CLI Tools and Diagnostics

### Build and Test

No Homebrew, `libusb`, or external packages—only native macOS frameworks (`IOKit`, `CoreFoundation`, `ApplicationServices`, `AppKit`, `CommonCrypto`) and POSIX sockets.

```bash
make                # Builds usb_probe, powera_bridge, powera_keys, and PowerA MacAdapter.app
make extensions     # Builds build/extension-chromium/ and build/extension-firefox/
make dist           # Packages macOS .zip/.dmg, Chromium .zip, Firefox .xpi, and SHA256SUMS.txt
make test           # Runs unit tests and validates profiles/*.json
make app            # Builds only build/PowerA MacAdapter.app
make powera_bridge  # Builds only build/powera_bridge
make powera_keys    # Builds only build/powera_keys
make usb_probe      # Builds only build/usb_probe
make clean          # Removes build/
```

### Unified CLI Bridge (`powera_bridge`)

Run in the foreground with optional automatic browser ↔ native app switching:

```bash
./build/powera_bridge --keys-profile profiles/desktop-media.json --share-as-guide
```

| Option | Description |
| --- | --- |
| `--port <num>` | TCP port on `127.0.0.1` (default `19876`; `0` = ephemeral). |
| `--deadzone <0.0..0.4>` | Smooth deadzone for analog sticks (default `0.10`). |
| `--vid <hex>` / `--pid <hex>` | Filter by `idVendor` / `idProduct` (e.g. `0x20d6` / `0x200a`). |
| `--seize` | Use `USBDeviceOpenSeize` / `USBInterfaceOpenSeize` directly. |
| `--no-invert-y` | Disable Y-axis inversion (inverted by default from GIP to W3C). |
| `--share-as-guide` | Also map `Share` (`buf[18] & 0x01`) to W3C index `16` (`Guide`). |
| `--keys-profile <path>` | Enable integrated `CGEvent` mapping (defaults to `--keys-mode auto`). |
| `--keys-mode <auto\|always\|off>` | `auto` pauses `CGEvent` in focused Chromium browsers with an active WS client. |
| `--keys-sensitivity <0.1..200>` | Override stick sensitivity for `mouse`/`scroll` modes. |
| `--keys-dry-run` | Print mapped `CGEvent`s to stdout without requiring Accessibility. |
| `--prompt-accessibility` | Trigger macOS Accessibility prompt if not trusted. |
| `--verbose` | Log WebSocket connections, rumble commands, and state changes. |
| `-h`, `--help` | Show CLI help. |

### Standalone Keyboard/Mouse Mapper (`powera_keys`)

```bash
./build/powera_keys --list-profiles
./build/powera_keys --validate-profile profiles/fps-wasd.json
./build/powera_keys --profile profiles/fps-wasd.json --dry-run
./build/powera_keys --profile profiles/fps-wasd.json
```

| Option | Description |
| --- | --- |
| `--profile <path>` | Load a JSON profile (defaults to `profiles/fps-wasd.json`). |
| `--list-profiles` | List available JSON profiles in `profiles/` and exit. |
| `--validate-profile <path>` | Validate a JSON profile, print its summary, and exit. |
| `--deadzone <0.0..0.4>` | Override analog stick deadzone. |
| `--sensitivity <0.1..200>` | Override stick sensitivity for `mouse`/`scroll` modes. |
| `--vid <hex>` / `--pid <hex>` | Filter USB device by vendor/product ID. |
| `--seize` | Use `USBDeviceOpenSeize` / `USBInterfaceOpenSeize` directly. |
| `--dry-run` | Print mapped events without posting `CGEvent`s or requiring Accessibility. |
| `--prompt-accessibility` | Trigger macOS Accessibility prompt if not trusted. |
| `--verbose` | Log USB connection/disconnection events. |
| `-h`, `--help` | Show CLI help. |

### USB Diagnostics (`usb_probe`)

```bash
./build/usb_probe --list
./build/usb_probe --monitor --init-gip --duration 20
```

| Option | Description |
| --- | --- |
| `--vid <value>` / `--pid <value>` | Filter by Vendor/Product ID (hex or decimal). |
| `--init-gip` | Send GIP power-on (`05 20 00 01 00`) on Interrupt OUT before listening. |
| `--duration <sec>` | Max duration in seconds (default `10`; `0` = until `Ctrl+C`). |
| `--seize` | Open with `Seize` directly. |
| `--show-all` | Also print unchanged consecutive packets (ignoring `buf[2]`). |
| `--report <path>` / `--no-report` | Custom Markdown report path or disable automatic reporting. |

`--monitor` live-decodes `cmd=0x20` (`GIP_CMD_INPUT`) and `cmd=0x07` (`GIP_CMD_VIRTUAL_KEY`), ignores sequence counter `buf[2]`, and writes Markdown reports to `reports/run-YYYYMMDD-HHMMSS.md` and `reports/latest.md`. Without `--vid`/`--pid`, it auto-detects `Xbox`/`PowerA` names or VIDs `0x20d6`, `0x24c6`, `0x0e6f`, `0x045e`.

- If another app holds the device (`kIOReturnExclusiveAccess` / `0xe00002c5`), close it or switch the extension to **Bridge WebSocket**.
- Inside restricted sandboxes, IOKit may limit USB access; run binaries from a local macOS terminal.

## Architecture and Repository Structure

```text
Option A — Direct WebUSB (no server):
PowerA USB (0x20d6:0x200a)
  -> WebUSB (extension/webusb-gip.js) in Service Worker
  -> Relay (ISOLATED) -> Injector (MAIN) -> navigator.getGamepads()

Option B — Automatic Menu Bar App / Unified Bridge (single USB owner):
PowerA USB (0x20d6:0x200a) -> launchd triggers PowerA MacAdapter.app
  -> IOKit / GIP (src/gip_usb.c)
     ├── Chromium / Firefox focused + WS client -> ws://127.0.0.1:19876 -> Extension -> navigator.getGamepads()
     └── Native macOS app focused     -> CGEvent (src/cg_mapper.c) -> keyboard / mouse / scroll
```

| Path | Description |
| --- | --- |
| `extension/i18n.js` | Bilingual EN/ES translation dictionary and locale detection for the extension. |
| `extension/manifest.firefox.json` | Firefox MV3 manifest (`background.scripts` event page, Gecko settings). |
| `extension/_locales/{en,es}/messages.json` | Browser store/toolbar metadata localization (English default + Spanish). |
| `extension/webusb-gip.js` | WebUSB GIP driver in the Service Worker (`0x20`/`0x07`, deadzone, Y-axis invert, rumble, *hot-plug*). |
| `extension/pair.{html,js}` | Dedicated tab for `navigator.usb.requestDevice()` authorization and device reset. |
| `extension/background.js` | MV3 background script (Auto / WebUSB / Bridge WebSocket, Firefox + Chromium compatibility). |
| `extension/content-relay.js` | `ISOLATED` content script relaying gamepad state and rumble. |
| `extension/content-inject.js` | `MAIN` content script wrapping `navigator.getGamepads()` with native `Gamepad`/`GamepadEvent` prototypes, late `gamepadconnected` replay (Amazon Luna, Xbox Cloud Gaming), and `about:blank`/`blob:` iframe support. |
| `extension/popup.{html,css,js}` | Popup UI (Auto/WebUSB/Bridge switcher, EN/ES toggle, live monitor, deadzone, Share→Guide, rumble test). |
| `src/tester_window.{h,m}` | Native macOS paintable Controller Tester window (60 Hz silhouette, stick trails, rumble). |
| `src/powera_menubar.m` | Native macOS menu bar app (`PowerA MacAdapter.app`) with auto-switch, EN/ES menu, profile selector, and `--exit-on-disconnect`. |
| `src/powera_bridge.c` | Unified CLI bridge (WebSocket + optional `CGEvent` auto-switch). |
| `src/powera_keys.c` | Standalone CLI keyboard/mouse/scroll mapper (`CGEvent`). |
| `src/gip_usb.{h,c}` | Reusable IOKit GIP USB reader with *hot-plug* reconnection and smooth deadzone. |
| `src/bridge_proto.{h,c}` | Shared WebSocket JSON state formatter and rumble parser. |
| `src/ws_server.{h,c}` | Lightweight RFC 6455 WebSocket server on `127.0.0.1` (up to 8 clients). |
| `src/keymap_profile.{h,c}` | Zero-dependency JSON profile parser and macOS ANSI keycode/combo table. |
| `src/cg_mapper.{h,c}` | Mapping engine (refcounting, hysteresis, sub-pixel curves) and `CGEvent` emitter. |
| `src/macos_focus.{h,m}` | Frontmost macOS app detector (`NSWorkspace`) for Chromium/Firefox ↔ native switching. |
| `resources/Info.plist` | macOS bundle metadata (`LSUIElement=true`, `en`/`es` localizations, v0.4.0). |
| `scripts/build-extensions.sh` | Builds `build/extension-chromium/` and `build/extension-firefox/` from shared source. |
| `scripts/package-release.sh` | Builds universal/native release archives (`.zip`, `.dmg`, `.xpi`, `SHA256SUMS.txt`). |
| `scripts/setup-local-cert.sh` | One-time helper creating a local Code Signing certificate so Accessibility persists across updates. |
| `scripts/install-launchagent.sh` | Builds (or uses `--prebuilt`), installs to `~/Applications/`, signs, registers `launchd`, and relaunches live. |
| `scripts/uninstall-launchagent.sh` | Unloads and removes the `launchd` agent and installed app. |
| `.github/workflows/{ci,release}.yml` | GitHub Actions CI build/test and tagged universal release publisher. |
| `profiles/*.json` | Ready-to-use JSON profiles (`desktop-media`, `fps-wasd`, `platformer-arrows`). |
| `tools/usb_probe.c` | USB diagnostic CLI (`--list` and `--monitor`). |
| `tools/gip_report.{h,c}` | GIP decoder, deduplication, and Markdown report generator. |
| `tests/test_powera_keys.c` | Unit tests for profiles, combos, refcounting, hysteresis, curves, and auto-switch. |
| `web/tester.html` | Self-contained visual tester (**Gamepad API** and **direct WebSocket** modes). |
| `docs/powera-20d6-200a.md` | Technical specification for `0x20d6:0x200a` *(in Spanish)*. |
| `README.es.md` | Spanish README. |

## Current Scope and Limitations

- **Covered today:**
  - **Chromium & Firefox browsers** (Amazon Luna, Xbox Cloud Gaming, web testers) via direct **WebUSB** (Chromium, no server) or **Bridge WebSocket**: 2 analog sticks with smooth deadzone, analog `LT`/`RT`, 18 W3C buttons (including `Share`), 250 Hz polling, and `dual-rumble`.
  - **Native macOS apps and games** via `CGEvent` keyboard/mouse/scroll mapping with JSON profiles and automatic browser ↔ native switching.
  - **Plug-and-play menu bar app** launched automatically by `launchd` on USB connect and closed automatically on disconnect.
  - Works without disabling **SIP**, without an Apple Developer account, and without modifying controller firmware.
- **Not covered yet:**
  - **System-wide virtual gamepad** (`DriverKit` / `IOHIDUserDevice`), which requires Apple-restricted entitlements or disabling SIP.
  - **3.5 mm audio jack** (`Interface #1`, Isochronous endpoints `0x08` OUT / `0x87` IN).

# powera-mac-adapter

**English** | [Español](README.es.md)

User-space adapter and USB diagnostic tool for wired **PowerA Xbox Series X|S** controllers on **macOS (Apple Silicon)**. Works directly in **Microsoft Edge** and **Google Chrome** via **WebUSB** (no build step and no local server required), and optionally includes a native IOKit → WebSocket bridge and a zero-dependency C diagnostic tool. Everything runs **without disabling SIP** and **without modifying controller firmware**.

## Table of Contents

- [Quick Start](#quick-start)
- [Native macOS Apps Keyboard and Mouse Mapper](#native-macos-apps-keyboard-and-mouse-mapper)
- [Supported Hardware](#supported-hardware)
- [Architecture and Repository Structure](#architecture-and-repository-structure)
- [Optional Mode WebSocket Bridge](#optional-mode-websocket-bridge)
- [USB Diagnostics and Automatic Reports](#usb-diagnostics-and-automatic-reports)
- [Current Scope and Limitations](#current-scope-and-limitations)

## Quick Start

The default mode is **direct WebUSB**: you do not need Xcode, `make`, or a terminal.

### 1. Connect the controller via USB

Plug your PowerA controller into your Mac over USB.

> If you previously ran `powera_bridge`, stop it with `Ctrl+C` first so it releases the USB interface before using WebUSB.

### 2. Load the extension in Edge or Chrome

- **Microsoft Edge**: open `edge://extensions` → enable **Developer mode** → **Load unpacked** → select the `extension/` folder.
- **Google Chrome**: open `chrome://extensions` → enable **Developer mode** → **Load unpacked** → select the `extension/` folder.

### 3. Authorize the USB controller (one-time setup)

> Note: the extension UI labels are currently in Spanish.

1. Open the **PowerA MacAdapter** extension popup.
2. Confirm **USB directo (sin server)** is selected and click **Autorizar control USB**.
3. In the tab that opens (`pair.html`), click **Seleccionar control PowerA por USB** and pick your controller in the browser's USB device chooser.

### 4. Verify `ON` and play or test

The **PowerA MacAdapter** toolbar badge shows the current status:

| Badge | Color | Meaning |
| --- | --- | --- |
| `ON` | Green | PowerA controller connected and active. |
| `WAIT` | Amber | Extension active, waiting for controller (or USB permission not yet granted). |
| `OFF` | Gray | Extension disabled or WebSocket bridge disconnected. |

Where to test:

- **Built-in tester**: open `web/tester.html` in Edge or Chrome (**Gamepad API** mode).
- **External tester**: `https://hardwaretester.com/gamepad`
- **Xbox Cloud Gaming**: `https://www.xbox.com/play`

> **Daily use:** once authorized, the controller reconnects automatically when unplugged and plugged back in (*hot-plug*). From the popup you can adjust **Zona muerta** (deadzone, `10%` default) and the **Share como botón Guide** toggle.

## Native macOS Apps Keyboard and Mouse Mapper

To use your PowerA controller in native macOS apps and games (desktop, media players, emulators, or keyboard/mouse games) **without disabling SIP**, use `build/powera_keys`. It maps USB GIP inputs directly to macOS `CGEvent` keyboard, mouse, and scroll events using JSON profiles.

### Recommended unified mode (browser + native apps, single USB owner)

Because macOS allows only one exclusive owner per USB interface, the smoothest way to use **both** Chromium browsers and native macOS apps without toggling anything is running `build/powera_bridge` with `--keys-profile`:

```bash
make
./build/powera_bridge --keys-profile profiles/desktop-media.json --share-as-guide
```

Set the **PowerA MacAdapter** extension to **Bridge WebSocket**. When a Chromium browser (Edge, Chrome, Brave, Arc, Vivaldi) is focused and connected over WebSocket, `CGEvent` automatically pauses and releases held keys so you get pure W3C Gamepad + rumble. Switch to any native macOS app and keyboard/mouse/scroll mapping resumes automatically.

### Build and list profiles (standalone `powera_keys`)

```bash
make powera_keys
./build/powera_keys --list-profiles
```

Included profiles in `profiles/`:

| Profile | Description |
| --- | --- |
| `profiles/fps-wasd.json` | WASD on left stick, smooth mouse look on right stick, triggers for aim/fire (`LT`/`RT`). |
| `profiles/platformer-arrows.json` | Arrow keys shared by left stick and D-Pad (with refcounting), `Z`/`X`/`C`/`V` face buttons, right stick disabled. |
| `profiles/desktop-media.json` | Mouse cursor on left stick, smooth natural scrolling on right stick, browser/media shortcuts (`cmd+left_bracket`, `cmd+right_bracket`, `cmd+tab`). |

### Run

```bash
./build/powera_keys --profile profiles/fps-wasd.json
```

> **macOS Accessibility permission:** the first time you run without `--dry-run`, enable your terminal app under **System Settings → Privacy & Security → Accessibility** (or pass `--prompt-accessibility`). You can test profile loading and events without permissions using `--dry-run`.

`build/powera_keys` options:

| Option | Description |
| --- | --- |
| `--profile <path>` | Load a JSON profile (defaults to `profiles/fps-wasd.json` if present). |
| `--list-profiles` | List available JSON profiles in `profiles/` and exit. |
| `--validate-profile <path>` | Validate a JSON profile, print its summary, and exit. |
| `--deadzone <0.0..0.4>` | Override the profile's analog stick deadzone. |
| `--sensitivity <0.1..200>` | Override stick sensitivity for `mouse`/`scroll` modes. |
| `--vid <hex>` / `--pid <hex>` | Filter USB device by vendor/product ID. |
| `--seize` | Use `USBDeviceOpenSeize` / `USBInterfaceOpenSeize` directly. |
| `--dry-run` | Print mapped events to stdout without posting `CGEvent`s or requiring Accessibility. |
| `--prompt-accessibility` | Trigger macOS Accessibility permission prompt if not trusted. |
| `--verbose` | Log USB connection/disconnection events. |
| `-h`, `--help` | Show CLI help. |

## Supported Hardware

| Commercial Model | USB Name | Manufacturer | VID / PID | Protocol | Status |
| --- | --- | --- | --- | --- | --- |
| PowerA Enhanced Wired Controller (Xbox Series X\|S) | `Xbox Series X EnWired Controller Blue inline` | `BDA` | `0x20d6` / `0x200a` | Xbox GIP (`0xff/0x47/0xd0`) | Verified (250 Hz, 18 buttons, analog sticks/triggers, Share, rumble) |

For the full technical specification (USB descriptors, IOKit/WebUSB initialization, byte-by-byte GIP packet map, resting drift, and WebSocket contract), see [docs/powera-20d6-200a.md](docs/powera-20d6-200a.md) *(in Spanish)*. The full Spanish guide is available at [README.es.md](README.es.md).

## Architecture and Repository Structure

```text
Default mode (direct WebUSB, no server):
PowerA USB Controller (0x20d6:0x200a)
  -> WebUSB (extension/webusb-gip.js) in Service Worker
  -> Relay (ISOLATED) -> Injector (MAIN)
  -> navigator.getGamepads() (W3C Standard Gamepad API + dual-rumble)

Optional / fallback mode (WebSocket Bridge):
PowerA USB Controller (0x20d6:0x200a)
  -> IOKit / GIP (build/powera_bridge)
  -> Local WebSocket ws://127.0.0.1:19876 (RFC 6455)
  -> MV3 Extension: Service Worker -> Relay (ISOLATED) -> Injector (MAIN)
  -> navigator.getGamepads() (W3C Standard Gamepad API + dual-rumble)
```

| Path | Description |
| --- | --- |
| `extension/webusb-gip.js` | WebUSB GIP driver running in the Service Worker (`0x20`/`0x07` decoding, deadzone, Y-axis inversion, `cmd=0x09` rumble, and *hot-plug*). |
| `extension/pair.{html,js}` | Dedicated tab to authorize the controller via `navigator.usb.requestDevice()` (and forget authorized devices). |
| `extension/background.js` | MV3 Service Worker managing active mode (`webusb` default or `websocket`), persistence, and toolbar badge state. |
| `extension/content-relay.js` | Content script (`ISOLATED`) relaying gamepad state and rumble commands between the Service Worker and the page. |
| `extension/content-inject.js` | Content script (`MAIN`) wrapping `navigator.getGamepads()` to expose a standard W3C `Xbox Wireless Controller`. |
| `extension/popup.{html,css,js}` | Popup UI (mode switcher, live monitor, deadzone slider, Share→Guide toggle, and rumble test). |
| `src/powera_bridge.c` | Unified USB (IOKit GIP) → WebSocket bridge with optional `CGEvent` auto-switch, *hot-plug* reconnect, smooth deadzone, Y-axis inversion, and rumble (`cmd=0x09`). |
| `src/macos_focus.{h,m}` | Active macOS app detector (`NSWorkspace`) for automatic browser ↔ native app switching. |
| `src/powera_keys.c` | Native USB (IOKit GIP) → `CGEvent` keyboard/mouse/scroll mapper for native macOS apps without disabling SIP. |
| `src/gip_usb.{h,c}` | Reusable IOKit GIP USB reader with *hot-plug* reconnection and smooth deadzone. |
| `src/keymap_profile.{h,c}` | Zero-dependency JSON profile parser and macOS ANSI keycode/combo table. |
| `src/cg_mapper.{h,c}` | Input-to-keyboard/mouse mapper engine (refcounting, hysteresis, sub-pixel curves) and `CGEvent` emitter. |
| `profiles/*.json` | Ready-to-use JSON profiles (`fps-wasd`, `platformer-arrows`, `desktop-media`). |
| `tests/test_powera_keys.c` | Unit tests for JSON profile validation, combos, refcounting, hysteresis, mouse/scroll curves, and disconnect cleanup. |
| `src/ws_server.{h,c}` | Lightweight RFC 6455 WebSocket server on `127.0.0.1` (up to 8 concurrent clients). |
| `tools/usb_probe.c` | USB diagnostic tool (`--list` and `--monitor`) to inspect descriptors, initialize GIP, and capture packets. |
| `tools/gip_report.{h,c}` | GIP decoder (`0x20` Input / `0x07` Guide), deduplication ignoring `buf[2]`, and Markdown report generator. |
| `web/tester.html` | Self-contained visual tester with **Gamepad API** and **direct WebSocket** modes, stick canvas, LT/RT bars, Hz counter, and rumble test. |
| `docs/powera-20d6-200a.md` | Technical specification for verified model `0x20d6:0x200a` *(in Spanish)*. |
| `README.es.md` | Spanish README. |

## Optional Mode WebSocket Bridge

Use this mode only if you prefer reading USB through native macOS IOKit or if your browser restricts WebUSB access.

### Requirements and Build

- macOS with Xcode Command Line Tools (`clang` and macOS SDK).
- No Homebrew, `libusb`, or external packages (uses only `IOKit`, `CoreFoundation`, `CommonCrypto`, and POSIX sockets).

```bash
make
```

Available targets:

```bash
make all            # Builds build/usb_probe, build/powera_bridge, and build/powera_keys
make usb_probe      # Builds only build/usb_probe
make powera_bridge  # Builds only build/powera_bridge
make powera_keys    # Builds only build/powera_keys
make test           # Runs unit tests and validates profiles/*.json
make clean          # Removes build/
```

### Running the Local Bridge

1. Open the **PowerA MacAdapter** popup and switch the mode selector to **Bridge WebSocket**.
2. Run the bridge in the foreground from a terminal:

```bash
./build/powera_bridge --share-as-guide --verbose
```

Press `Ctrl+C` in that terminal to stop cleanly (sends zero rumble and releases the USB interface).

To validate it without the extension, open `web/tester.html` in **WebSocket directo** mode.

`build/powera_bridge` options:

| Option | Description |
| --- | --- |
| `--port <num>` | TCP port on `127.0.0.1` (default `19876`; `0` = ephemeral). |
| `--deadzone <0.0..0.4>` | Smooth deadzone for analog sticks (default `0.10`). |
| `--vid <hex>` | Filter by `idVendor` (e.g., `0x20d6`). |
| `--pid <hex>` | Filter by `idProduct` (e.g., `0x200a`). |
| `--seize` | Use `USBDeviceOpenSeize` / `USBInterfaceOpenSeize` directly. |
| `--no-invert-y` | Disable Y-axis inversion (by default inverted from GIP to W3C standard). |
| `--share-as-guide` | Also map the `Share` button (`buf[18] & 0x01`) to W3C index `16` (`Guide`). |
| `--verbose` | Log WebSocket connections, rumble commands, and state changes. |
| `--keys-profile <path>` | Enable integrated `CGEvent` mapping with a JSON profile (defaults to `--keys-mode auto`). |
| `--keys-mode <auto\|always\|off>` | `auto` pauses `CGEvent` when a Chromium browser is focused with an active WS client; `always` runs both; `off` disables `CGEvent`. |
| `--keys-sensitivity <0.1..200>` | Override stick sensitivity for `mouse`/`scroll` modes. |
| `--keys-dry-run` | Print mapped `CGEvent`s to stdout without requiring Accessibility permission. |
| `--prompt-accessibility` | Trigger macOS Accessibility permission prompt if not trusted. |
| `-h`, `--help` | Show CLI help. |

## USB Diagnostics and Automatic Reports

`tools/usb_probe.c` inspects USB descriptors, opens the GIP interface (`0xff/0x47/0xd0`), sends the power-on packet, and logs live packets. Requires building with `make` (or `make usb_probe`).

### List USB devices and descriptors

```bash
./build/usb_probe --list
```

*(Running with no arguments defaults to `--list`.)*

### Monitor GIP packets

```bash
./build/usb_probe --monitor --init-gip --duration 20
```

`--monitor` options:

| Option | Description |
| --- | --- |
| `--vid <value>` | Filter by Vendor ID (hexadecimal or decimal). |
| `--pid <value>` | Filter by Product ID (hexadecimal or decimal). |
| `--init-gip` | Send the GIP power-on packet (`05 20 00 01 00`) on Interrupt OUT before listening. |
| `--duration <sec>` | Max duration in seconds (default `10`; `0` = unlimited until `Ctrl+C`). |
| `--seize` | Request open with `USBDeviceOpenSeize` / `USBInterfaceOpenSeize` directly. |
| `--show-all` | Also print consecutive packets with no state change (ignoring `buf[2]`). |
| `--report <path>` | Write the Markdown report to the specified path. |
| `--no-report` | Disable automatic Markdown report generation. |

By default, `--monitor` live-decodes `cmd=0x20` (`GIP_CMD_INPUT`) and `cmd=0x07` (`GIP_CMD_VIRTUAL_KEY`), ignores sequence counter `buf[2]` when detecting changes, and automatically writes a Markdown report to `reports/run-YYYYMMDD-HHMMSS.md` plus a copy at `reports/latest.md` (even on `Ctrl+C` or open errors).

If neither `--vid` nor `--pid` is passed, it automatically searches for a device whose name contains `Xbox` or `PowerA`, or whose `idVendor` is `0x20d6`, `0x24c6`, `0x0e6f`, or `0x045e`.

### macOS Permissions and Sandbox Notes

- If another process or service holds the device or interface, `USBDeviceOpen` / `USBInterfaceOpen` may return `kIOReturnExclusiveAccess` (`0xe00002c5`); the tool retries with `Seize` (or you can force it with `--seize`).
- Inside restricted sandboxes, IOKit may block USB enumeration or interface access; run the binaries from a local macOS terminal.

## Current Scope and Limitations

- **Covered today:**
  - Full support in Chromium-based browsers (**Microsoft Edge** and **Google Chrome**) via **direct WebUSB** (no server) and **WebSocket Bridge** fallback: 2 analog sticks with smooth deadzone, analog `LT`/`RT` triggers, 18 W3C buttons (including `Share`), 250 Hz polling, and `dual-rumble`.
  - Native macOS apps and games via keyboard/mouse/scroll mapping (`build/powera_keys` using `CGEvent` and JSON profiles).
  - Runs without disabling **SIP**, without an Apple Developer account, and without modifying controller firmware.
- **Not covered yet:**
  - **System-wide virtual gamepad** (`DriverKit` / `IOHIDUserDevice`), since macOS requires Apple-restricted entitlements or disabling SIP for local development.
  - **3.5 mm audio jack** (`Interface #1`, Isochronous endpoints `0x08` OUT / `0x87` IN).

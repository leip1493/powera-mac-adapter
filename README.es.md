# powera-mac-adapter

[English](README.md) | **Español**

Adaptador *plug & play* para controles con cable **PowerA para Xbox Series X|S** en **macOS (Apple Silicon)** — funciona en **Microsoft Edge / Google Chrome** y en **apps nativas de macOS**. Corre en espacio de usuario con **cero dependencias externas**, **sin desactivar SIP** y **sin modificar el firmware del control**.

## Índice

- [Elige cómo usarlo](#elige-cómo-usarlo)
- [Opción A Solo navegador WebUSB](#opción-a-solo-navegador-webusb)
- [Opción B App automática en la barra de menú de macOS](#opción-b-app-automática-en-la-barra-de-menú-de-macos)
- [Modelo soportado y verificado](#modelo-soportado-y-verificado)
- [Herramientas CLI avanzadas y diagnóstico](#herramientas-cli-avanzadas-y-diagnóstico)
- [Arquitectura y estructura del repositorio](#arquitectura-y-estructura-del-repositorio)
- [Alcance y limitaciones actuales](#alcance-y-limitaciones-actuales)

## Elige cómo usarlo

| Objetivo | Configuración | ¿Requiere terminal? |
| --- | --- | --- |
| **Solo juegos en navegador** (Xbox Cloud Gaming, testers web) | **Opción A — Extensión WebUSB** | No (sin compilar ni servidor) |
| **Navegador + apps nativas de macOS** (se abre al enchufar y se cierra al desenchufar) | **Opción B — App de barra de menú (`launchd`)** | Solo una vez para instalar |

> **Importante:** macOS permite solo **un** dueño por interfaz USB a la vez. No dejes la extensión en **USB directo (WebUSB)** mientras usas la App de barra de menú o las herramientas CLI (`powera_bridge` / `powera_keys`).

## Opción A Solo navegador WebUSB

Sin Xcode, sin `make`, sin procesos en segundo plano.

1. **Conecta** tu control PowerA por cable USB.
2. **Carga la extensión desempaquetada** en Edge o Chrome:
   - **Edge:** `edge://extensions` → activa **Modo de desarrollador** → **Cargar desempaquetada** → elige `extension/`.
   - **Chrome:** `chrome://extensions` → activa **Modo de desarrollador** → **Cargar descomprimida** → elige `extension/`.
3. **Autoriza el USB (una sola vez):** abre el popup de **PowerA MacAdapter**, confirma que está en **USB directo (sin server)**, pulsa **Autorizar control USB**, y en la pestaña `pair.html` pulsa **Seleccionar control PowerA por USB**.
4. **Verifica `ON` y juega:** prueba en `web/tester.html` (modo **Gamepad API**), `https://hardwaretester.com/gamepad` o `https://www.xbox.com/play`.

| Insignia | Color | Significado |
| --- | --- | --- |
| `ON` | Verde | Control conectado y activo. |
| `WAIT` | Ámbar | Extensión activa esperando control (o falta autorizar USB). |
| `OFF` | Gris | Extensión desactivada o bridge WebSocket desconectado. |

> **Uso diario:** una vez autorizado, al desenchufar y volver a enchufar se reconecta solo (*hot-plug*). Desde el popup puedes ajustar **Zona muerta** (`10%` por defecto) y **Share como botón Guide**.

## Opción B App automática en la barra de menú de macOS

La experiencia más cómoda si usas **navegador + apps nativas**: aparece un icono de mando junto al reloj al enchufar el cable USB y se cierra solo al desenchufarlo (**0% CPU mientras está desconectado**).

### 1. Instalar una sola vez

Requiere macOS con Xcode Command Line Tools (`clang`):

```bash
./scripts/install-launchagent.sh
```

Esto compila `PowerA MacAdapter.app`, la instala en `~/Library/Application Support/PowerAMacAdapter/` y registra un agente `launchd` que escucha el USB `0x20d6:0x200a`.

### 2. Configuración inicial (una sola vez)

1. En el popup de la extensión de Edge/Chrome (si usas navegador), cambia el modo a **Bridge WebSocket**.
2. La primera vez que aparezca el icono de mando junto al reloj, haz clic → **Accesibilidad requerida — Abrir Ajustes...** y activa **PowerA MacAdapter** en **Ajustes del Sistema → Privacidad y seguridad → Accesibilidad** *(sin tocar SIP)*.

### 3. Uso diario (*plug & play*)

- **Enchufas el USB:** aparece el icono junto al reloj automáticamente.
- **En Edge / Chrome / Brave / Arc / Vivaldi:** funciona como mando Xbox W3C con vibración *(pausa teclado/ratón automáticamente)*.
- **En cualquier app nativa de macOS:** cambia automáticamente a teclado/ratón/scroll según el perfil elegido.
- **Desenchufas el USB:** suelta todas las teclas, cierra el WebSocket y se apaga solo.

### Perfiles incluidos (se cambian en 1 clic desde el icono)

| Perfil | Descripción |
| --- | --- |
| `desktop-media.json` | Cursor en stick izquierdo, scroll natural en stick derecho y atajos de navegación/media (`cmd+left_bracket`, `cmd+right_bracket`, `cmd+tab`). |
| `fps-wasd.json` | WASD en stick izquierdo, ratón suavizado en stick derecho y gatillos para apuntar/disparar (`LT`/`RT`). |
| `platformer-arrows.json` | Flechas compartidas entre stick izquierdo y D-Pad (con *refcounting*), `Z`/`X`/`C`/`V` frontales y stick derecho desactivado. |
| `Solo WebSocket` | Desactiva teclado/ratón y expone únicamente el gamepad WebSocket. |

### Comandos útiles

```bash
make app && open "build/PowerA MacAdapter.app"   # Probar manualmente sin instalar LaunchAgent
./scripts/uninstall-launchagent.sh               # Desinstalar LaunchAgent y app instalada
tail -f ~/Library/Logs/powera-mac-adapter.log    # Ver logs del LaunchAgent
```

## Modelo soportado y verificado

| Modelo comercial | Nombre USB | Fabricante | VID / PID | Protocolo | Estado |
| --- | --- | --- | --- | --- | --- |
| PowerA Enhanced Wired Controller (Xbox Series X\|S) | `Xbox Series X EnWired Controller Blue inline` | `BDA` | `0x20d6` / `0x200a` | Xbox GIP (`0xff/0x47/0xd0`) | Verificado (250 Hz, 18 botones, analógicos, Share, vibración) |

Consulta la ficha técnica completa (descriptores USB, inicialización IOKit/WebUSB, mapa byte a byte GIP, deriva en reposo y contrato WebSocket) en [docs/powera-20d6-200a.md](docs/powera-20d6-200a.md).

## Herramientas CLI avanzadas y diagnóstico

### Compilar y probar

Sin Homebrew, `libusb` ni paquetes externos — solo frameworks nativos de macOS (`IOKit`, `CoreFoundation`, `ApplicationServices`, `AppKit`, `CommonCrypto`) y sockets POSIX.

```bash
make                # Compila usb_probe, powera_bridge, powera_keys y PowerA MacAdapter.app
make test           # Ejecuta pruebas unitarias y valida profiles/*.json
make app            # Compila solo build/PowerA MacAdapter.app
make powera_bridge  # Compila solo build/powera_bridge
make powera_keys    # Compila solo build/powera_keys
make usb_probe      # Compila solo build/usb_probe
make clean          # Elimina build/
```

### Puente CLI unificado (`powera_bridge`)

Ejecútalo en primer plano con cambio automático navegador ↔ apps nativas:

```bash
./build/powera_bridge --keys-profile profiles/desktop-media.json --share-as-guide
```

| Opción | Descripción |
| --- | --- |
| `--port <num>` | Puerto TCP en `127.0.0.1` (por defecto `19876`; `0` = efímero). |
| `--deadzone <0.0..0.4>` | Zona muerta suavizada para sticks (por defecto `0.10`). |
| `--vid <hex>` / `--pid <hex>` | Filtra por `idVendor` / `idProduct` (p. ej. `0x20d6` / `0x200a`). |
| `--seize` | Usa `USBDeviceOpenSeize` / `USBInterfaceOpenSeize` directamente. |
| `--no-invert-y` | Desactiva la inversión de ejes Y (por defecto se invierte de GIP a W3C). |
| `--share-as-guide` | Mapea también `Share` (`buf[18] & 0x01`) al índice W3C `16` (`Guide`). |
| `--keys-profile <ruta>` | Activa mapeo `CGEvent` integrado (por defecto `--keys-mode auto`). |
| `--keys-mode <auto\|always\|off>` | `auto` pausa `CGEvent` si un navegador Chromium está en foco con cliente WS activo. |
| `--keys-sensitivity <0.1..200>` | Sobrescribe sensibilidad de sticks en modo `mouse`/`scroll`. |
| `--keys-dry-run` | Imprime eventos `CGEvent` por stdout sin requerir Accesibilidad. |
| `--prompt-accessibility` | Abre el diálogo de permiso de Accesibilidad si no está autorizado. |
| `--verbose` | Muestra logs de conexiones WebSocket, vibración y cambios de estado. |
| `-h`, `--help` | Muestra la ayuda CLI. |

### Mapeador teclado/ratón independiente (`powera_keys`)

```bash
./build/powera_keys --list-profiles
./build/powera_keys --validate-profile profiles/fps-wasd.json
./build/powera_keys --profile profiles/fps-wasd.json --dry-run
./build/powera_keys --profile profiles/fps-wasd.json
```

| Opción | Descripción |
| --- | --- |
| `--profile <ruta>` | Carga un perfil JSON (por defecto `profiles/fps-wasd.json`). |
| `--list-profiles` | Lista los perfiles JSON en `profiles/` y sale. |
| `--validate-profile <ruta>` | Valida un perfil JSON, muestra su resumen y sale. |
| `--deadzone <0.0..0.4>` | Sobrescribe la zona muerta del perfil. |
| `--sensitivity <0.1..200>` | Sobrescribe sensibilidad de sticks en modo `mouse`/`scroll`. |
| `--vid <hex>` / `--pid <hex>` | Filtra por Vendor/Product ID. |
| `--seize` | Usa `USBDeviceOpenSeize` / `USBInterfaceOpenSeize` directamente. |
| `--dry-run` | Imprime eventos mapeados sin enviar `CGEvent` ni requerir Accesibilidad. |
| `--prompt-accessibility` | Abre el diálogo de permiso de Accesibilidad si no está autorizado. |
| `--verbose` | Muestra logs de conexión/desconexión USB. |
| `-h`, `--help` | Muestra la ayuda CLI. |

### Diagnóstico USB (`usb_probe`)

```bash
./build/usb_probe --list
./build/usb_probe --monitor --init-gip --duration 20
```

| Opción | Descripción |
| --- | --- |
| `--vid <valor>` / `--pid <valor>` | Filtra por Vendor/Product ID (hexadecimal o decimal). |
| `--init-gip` | Envía GIP Power-On (`05 20 00 01 00`) por Interrupt OUT antes de escuchar. |
| `--duration <seg>` | Duración máxima en segundos (por defecto `10`; `0` = hasta `Ctrl+C`). |
| `--seize` | Abre con `Seize` directamente. |
| `--show-all` | Muestra también paquetes consecutivos sin cambio (ignorando `buf[2]`). |
| `--report <ruta>` / `--no-report` | Ruta personalizada de informe Markdown o desactiva informes. |

`--monitor` decodifica en vivo `cmd=0x20` (`GIP_CMD_INPUT`) y `cmd=0x07` (`GIP_CMD_VIRTUAL_KEY`), ignora `buf[2]` al deduplicar y guarda informes en `reports/run-YYYYMMDD-HHMMSS.md` y `reports/latest.md`. Sin `--vid`/`--pid`, busca `Xbox`/`PowerA` o VIDs `0x20d6`, `0x24c6`, `0x0e6f`, `0x045e`.

- Si otra app retiene el dispositivo (`kIOReturnExclusiveAccess` / `0xe00002c5`), ciérrala o cambia la extensión a **Bridge WebSocket**.
- Dentro de sandboxes restringidos, IOKit puede limitar el acceso USB; ejecuta los binarios desde una terminal local de macOS.

## Arquitectura y estructura del repositorio

```text
Opción A — WebUSB directo (sin servidor):
Control PowerA USB (0x20d6:0x200a)
  -> WebUSB (extension/webusb-gip.js) en Service Worker
  -> Relay (ISOLATED) -> Inyector (MAIN) -> navigator.getGamepads()

Opción B — App automática de barra de menú / Puente unificado (un solo dueño USB):
Control PowerA USB (0x20d6:0x200a) -> launchd dispara PowerA MacAdapter.app
  -> IOKit / GIP (src/gip_usb.c)
     ├── Navegador Chromium en foco + WS -> ws://127.0.0.1:19876 -> Extensión -> navigator.getGamepads()
     └── App nativa de macOS en foco     -> CGEvent (src/cg_mapper.c) -> teclado / ratón / scroll
```

| Ruta | Descripción |
| --- | --- |
| `extension/webusb-gip.js` | Driver WebUSB GIP en el Service Worker (`0x20`/`0x07`, deadzone, inversión Y, vibración, *hot-plug*). |
| `extension/pair.{html,js}` | Pestaña dedicada para autorizar con `navigator.usb.requestDevice()` y olvidar dispositivos. |
| `extension/background.js` | Service Worker MV3 (modo `webusb`/`websocket`, persistencia e insignia). |
| `extension/content-relay.js` | Script `ISOLATED` que reenvía estado y vibración. |
| `extension/content-inject.js` | Script `MAIN` que envuelve `navigator.getGamepads()` como `Xbox Wireless Controller` W3C. |
| `extension/popup.{html,css,js}` | UI del popup (selector de modo, monitor en vivo, deadzone, Share→Guide, vibración). |
| `src/powera_menubar.m` | App nativa de barra de menú (`PowerA MacAdapter.app`) con auto-switch, selector de perfil y `--exit-on-disconnect`. |
| `src/powera_bridge.c` | Puente CLI unificado (WebSocket + auto-switch opcional a `CGEvent`). |
| `src/powera_keys.c` | Mapeador CLI independiente teclado/ratón/scroll (`CGEvent`). |
| `src/gip_usb.{h,c}` | Lector reutilizable IOKit GIP USB con *hot-plug* y zona muerta suavizada. |
| `src/bridge_proto.{h,c}` | Formateador JSON WebSocket y parser de vibración compartidos. |
| `src/ws_server.{h,c}` | Servidor WebSocket RFC 6455 ligero sobre `127.0.0.1` (hasta 8 clientes). |
| `src/keymap_profile.{h,c}` | Parser JSON de perfiles sin dependencias y tabla de keycodes ANSI/combos. |
| `src/cg_mapper.{h,c}` | Motor de mapeo (refcounting, histéresis, curvas sub-píxel) y emisor `CGEvent`. |
| `src/macos_focus.{h,m}` | Detector de app activa en macOS (`NSWorkspace`) para auto-switch navegador ↔ apps nativas. |
| `resources/Info.plist` | Metadatos del bundle macOS (`LSUIElement=true`, sin icono en el Dock). |
| `scripts/install-launchagent.sh` | Compila, instala y registra el agente `launchd` por USB (`0x20d6:0x200a`). |
| `scripts/uninstall-launchagent.sh` | Descarga y elimina el agente `launchd` y la app instalada. |
| `profiles/*.json` | Perfiles JSON listos para usar (`desktop-media`, `fps-wasd`, `platformer-arrows`). |
| `tools/usb_probe.c` | CLI de diagnóstico USB (`--list` y `--monitor`). |
| `tools/gip_report.{h,c}` | Decodificador GIP, deduplicación y generador de informes Markdown. |
| `tests/test_powera_keys.c` | Pruebas unitarias de perfiles, combos, refcounting, histéresis, curvas y auto-switch. |
| `web/tester.html` | Probador visual autocontenido (modos **Gamepad API** y **WebSocket directo**). |
| `docs/powera-20d6-200a.md` | Ficha técnica de `0x20d6:0x200a`. |
| `README.md` | Documentación principal en inglés. |

## Alcance y limitaciones actuales

- **Cubierto hoy:**
  - **Navegadores Chromium** (Edge / Chrome) vía **WebUSB directo** (sin servidor) o **Bridge WebSocket**: 2 sticks analógicos con *deadzone* suavizada, gatillos analógicos `LT`/`RT`, 18 botones W3C (incluido `Share`), 250 Hz y vibración `dual-rumble`.
  - **Apps y juegos nativos de macOS** vía mapeo `CGEvent` teclado/ratón/scroll con perfiles JSON y cambio automático navegador ↔ apps nativas.
  - **App de barra de menú *plug & play*** iniciada automáticamente por `launchd` al enchufar el USB y cerrada al desconectar.
  - Funciona sin desactivar **SIP**, sin cuenta Apple Developer y sin modificar el firmware del control.
- **No cubierto todavía:**
  - **Gamepad virtual a nivel de sistema** (`DriverKit` / `IOHIDUserDevice`), ya que macOS exige *entitlements* restringidos de Apple o desactivar SIP.
  - **Audio del jack de 3.5 mm** (`Interface #1`, endpoints Isochronous `0x08` OUT / `0x87` IN).

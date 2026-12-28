# powera-mac-adapter

[English](README.md) | **Español**

Adaptador en espacio de usuario y herramienta de diagnóstico para controles con cable **PowerA para Xbox Series X|S** en **macOS (Apple Silicon)**. Funciona directamente en **Microsoft Edge** y **Google Chrome** vía **WebUSB** (sin compilar nada ni levantar un servidor local), e incluye opcionalmente un puente nativo IOKit → WebSocket y una utilidad de diagnóstico en C con cero dependencias externas. Todo opera **sin desactivar SIP** y **sin modificar el firmware del control**.

## Índice

- [Inicio rápido](#inicio-rápido)
- [Apps nativas en macOS mapeador teclado y ratón](#apps-nativas-en-macos-mapeador-teclado-y-ratón)
- [Modelo soportado y verificado](#modelo-soportado-y-verificado)
- [Arquitectura y estructura del repositorio](#arquitectura-y-estructura-del-repositorio)
- [Modo opcional Bridge WebSocket](#modo-opcional-bridge-websocket)
- [Diagnóstico USB e informes automáticos](#diagnóstico-usb-e-informes-automáticos)
- [Alcance y limitaciones actuales](#alcance-y-limitaciones-actuales)

## Inicio rápido

El modo por defecto es **WebUSB directo**: no necesitas Xcode, `make` ni abrir una terminal.

### 1. Conecta el control por USB

Conecta el control PowerA a tu Mac por cable USB.

> Si antes probaste `powera_bridge`, asegúrate de cerrarlo con `Ctrl+C` para liberar la interfaz USB antes de usar WebUSB.

### 2. Carga la extensión en Edge o Chrome

- **Microsoft Edge**: abre `edge://extensions` → activa **Modo de desarrollador** → **Cargar desempaquetada** → selecciona la carpeta `extension/`.
- **Google Chrome**: abre `chrome://extensions` → activa **Modo de desarrollador** → **Cargar descomprimida** → selecciona la carpeta `extension/`.

### 3. Autoriza el control USB (solo la primera vez)

1. Abre el popup de la extensión **PowerA MacAdapter**.
2. Confirma que está seleccionado **USB directo (sin server)** y pulsa **Autorizar control USB**.
3. En la pestaña que se abre (`pair.html`), pulsa **Seleccionar control PowerA por USB** y elige el control en el selector del navegador.

### 4. Verifica `ON` y juega o prueba

La insignia del icono **PowerA MacAdapter** indica el estado actual:

| Insignia | Color | Significado |
| --- | --- | --- |
| `ON` | Verde | Control PowerA conectado y activo. |
| `WAIT` | Ámbar | Extensión activa esperando control (o falta autorizar USB). |
| `OFF` | Gris | Extensión desactivada o bridge WebSocket desconectado. |

Para probarlo:

- **Probador local incluido**: abre `web/tester.html` en Edge o Chrome (modo **Gamepad API**).
- **Probador externo**: `https://hardwaretester.com/gamepad`
- **Xbox Cloud Gaming**: `https://www.xbox.com/play`

> **Uso diario:** una vez autorizado, el control se reconecta automáticamente al desenchufar y volver a enchufar el cable (*hot-plug*). Desde el popup puedes ajustar la **Zona muerta** (`10%` por defecto) y el interruptor **Share como botón Guide**.

## Apps nativas en macOS mapeador teclado y ratón

Para usar tu control PowerA en apps y juegos nativos de macOS (escritorio, multimedia, emuladores o juegos de teclado/ratón) **sin desactivar SIP**, usa `build/powera_keys`. Convierte la entrada USB GIP directamente a eventos `CGEvent` de teclado, ratón y scroll mediante perfiles JSON.

### Modo unificado recomendado (navegador + apps nativas, un solo dueño USB)

Como macOS solo permite un único dueño exclusivo por interfaz USB, la forma más cómoda de usar **a la vez** el navegador y apps nativas sin apagar ni encender nada es ejecutar `build/powera_bridge` con `--keys-profile`:

```bash
make
./build/powera_bridge --keys-profile profiles/desktop-media.json --share-as-guide
```

Deja la extensión **PowerA MacAdapter** en modo **Bridge WebSocket**. Cuando un navegador Chromium (Edge, Chrome, Brave, Arc, Vivaldi) está en foco y conectado por WebSocket, `CGEvent` se pausa automáticamente (soltando teclas) para usar solo Gamepad W3C + vibración. Al cambiar a cualquier app nativa de macOS, se reactiva el mapeo teclado/ratón/scroll solo.

### Compilar y listar perfiles (`powera_keys` independiente)

```bash
make powera_keys
./build/powera_keys --list-profiles
```

Perfiles incluidos en `profiles/`:

| Perfil | Descripción |
| --- | --- |
| `profiles/fps-wasd.json` | WASD en stick izquierdo, cámara con ratón suavizado en stick derecho, gatillos para apuntar/disparar (`LT`/`RT`). |
| `profiles/platformer-arrows.json` | Flechas compartidas entre stick izquierdo y D-Pad (con *refcounting*), `Z`/`X`/`C`/`V` en botones frontales y stick derecho desactivado. |
| `profiles/desktop-media.json` | Cursor de ratón en stick izquierdo, scroll natural suavizado en stick derecho y atajos de navegación/media (`cmd+left_bracket`, `cmd+right_bracket`, `cmd+tab`). |

### Ejecutar

```bash
./build/powera_keys --profile profiles/fps-wasd.json
```

> **Permiso de Accesibilidad en macOS:** la primera vez que lo ejecutes sin `--dry-run`, activa tu app de terminal en **Ajustes del Sistema → Privacidad y seguridad → Accesibilidad** (o usa `--prompt-accessibility`). Puedes probar la carga de perfiles y eventos sin permisos usando `--dry-run`.

Opciones de `build/powera_keys`:

| Opción | Descripción |
| --- | --- |
| `--profile <ruta>` | Carga un perfil JSON (por defecto `profiles/fps-wasd.json` si existe). |
| `--list-profiles` | Lista los perfiles JSON disponibles en `profiles/` y sale. |
| `--validate-profile <ruta>` | Valida un perfil JSON, muestra su resumen y sale. |
| `--deadzone <0.0..0.4>` | Sobrescribe la zona muerta del perfil. |
| `--sensitivity <0.1..200>` | Sobrescribe la sensibilidad de sticks en modo `mouse`/`scroll`. |
| `--vid <hex>` / `--pid <hex>` | Filtra el dispositivo USB por Vendor/Product ID. |
| `--seize` | Usa `USBDeviceOpenSeize` / `USBInterfaceOpenSeize` directamente. |
| `--dry-run` | Imprime los eventos mapeados por stdout sin enviar `CGEvent` ni requerir Accesibilidad. |
| `--prompt-accessibility` | Abre el diálogo de permiso de Accesibilidad de macOS si no está autorizado. |
| `--verbose` | Muestra logs de conexión/desconexión USB. |
| `-h`, `--help` | Muestra la ayuda CLI. |

## Modelo soportado y verificado

| Modelo comercial | Nombre USB | Fabricante | VID / PID | Protocolo | Estado |
| --- | --- | --- | --- | --- | --- |
| PowerA Enhanced Wired Controller (Xbox Series X\|S) | `Xbox Series X EnWired Controller Blue inline` | `BDA` | `0x20d6` / `0x200a` | Xbox GIP (`0xff/0x47/0xd0`) | Verificado (250 Hz, 18 botones, analógicos, Share, vibración) |

Consulta la ficha técnica completa (descriptores USB, inicialización IOKit/WebUSB, mapa byte a byte GIP, deriva en reposo y contrato WebSocket) en [docs/powera-20d6-200a.md](docs/powera-20d6-200a.md).

## Arquitectura y estructura del repositorio

```text
Modo por defecto (WebUSB directo, sin servidor):
Control PowerA USB (0x20d6:0x200a)
  -> WebUSB (extension/webusb-gip.js) en Service Worker
  -> Relay (ISOLATED) -> Inyector (MAIN)
  -> navigator.getGamepads() (W3C Standard Gamepad API + dual-rumble)

Modo opcional / fallback (Bridge WebSocket):
Control PowerA USB (0x20d6:0x200a)
  -> IOKit / GIP (build/powera_bridge)
  -> WebSocket local ws://127.0.0.1:19876 (RFC 6455)
  -> Extensión MV3: Service Worker -> Relay (ISOLATED) -> Inyector (MAIN)
  -> navigator.getGamepads() (W3C Standard Gamepad API + dual-rumble)
```

| Ruta | Descripción |
| --- | --- |
| `extension/webusb-gip.js` | Driver WebUSB GIP ejecutado en el Service Worker (lectura `0x20`/`0x07`, deadzone, inversión Y, vibración `cmd=0x09` y *hot-plug*). |
| `extension/pair.{html,js}` | Pestaña dedicada para autorizar el control con `navigator.usb.requestDevice()` (y olvidar dispositivos autorizados). |
| `extension/background.js` | Service Worker MV3 que gestiona el modo activo (`webusb` por defecto o `websocket`), persistencia y estado de la insignia. |
| `extension/content-relay.js` | Script de contenido (`ISOLATED`) que reenvía estados y comandos de vibración entre el Service Worker y la página. |
| `extension/content-inject.js` | Script de contenido (`MAIN`) que envuelve `navigator.getGamepads()` exponiendo un `Xbox Wireless Controller` estándar W3C. |
| `extension/popup.{html,css,js}` | Interfaz del popup (selector de modo, monitor en vivo, zona muerta, Share→Guide y prueba de vibración). |
| `src/powera_bridge.c` | Puente unificado USB (IOKit GIP) → WebSocket con auto-switch opcional a `CGEvent`, reconexión *hot-plug*, zona muerta suavizada, inversión de eje Y y vibración (`cmd=0x09`). |
| `src/macos_focus.{h,m}` | Detector de app activa en macOS (`NSWorkspace`) para conmutación automática navegador ↔ apps nativas. |
| `src/powera_keys.c` | Mapeador nativo USB (IOKit GIP) → `CGEvent` teclado/ratón/scroll para apps nativas de macOS sin desactivar SIP. |
| `src/gip_usb.{h,c}` | Lector reutilizable IOKit GIP USB con reconexión *hot-plug* y zona muerta suavizada. |
| `src/keymap_profile.{h,c}` | Parser JSON de perfiles sin dependencias y tabla de keycodes ANSI/combos de macOS. |
| `src/cg_mapper.{h,c}` | Motor de mapeo (refcounting, histéresis, curvas sub-píxel) y emisor `CGEvent`. |
| `profiles/*.json` | Perfiles JSON listos para usar (`fps-wasd`, `platformer-arrows`, `desktop-media`). |
| `tests/test_powera_keys.c` | Pruebas unitarias de validación JSON, combos, refcounting, histéresis, ratón/scroll y limpieza al desconectar. |
| `src/ws_server.{h,c}` | Servidor WebSocket RFC 6455 ligero sobre `127.0.0.1` (hasta 8 clientes simultáneos). |
| `tools/usb_probe.c` | Utilidad de diagnóstico USB (`--list` y `--monitor`) para inspeccionar descriptores, inicializar GIP y capturar paquetes. |
| `tools/gip_report.{h,c}` | Decodificador GIP (`0x20` Input / `0x07` Guide), deduplicación ignorando `buf[2]` y generador de informes Markdown. |
| `web/tester.html` | Probador visual autocontenido con modos **Gamepad API** y **WebSocket directo**, canvas de sticks, barras LT/RT, tasa en Hz y prueba de vibración. |
| `docs/powera-20d6-200a.md` | Ficha técnica y especificación detallada del modelo verificado `0x20d6:0x200a`. |
| `README.md` | Documentación principal en inglés. |

## Modo opcional Bridge WebSocket

Usa este modo únicamente si prefieres leer el dispositivo USB desde macOS con IOKit o si el navegador restringe el acceso WebUSB.

### Requisitos y compilación

- macOS con Xcode Command Line Tools (`clang` y SDK de macOS).
- Sin Homebrew, `libusb` ni paquetes externos (usa solo `IOKit`, `CoreFoundation`, `CommonCrypto` y sockets POSIX).

```bash
make
```

Targets disponibles:

```bash
make all            # Compila build/usb_probe, build/powera_bridge y build/powera_keys
make usb_probe      # Solo build/usb_probe
make powera_bridge  # Solo build/powera_bridge
make powera_keys    # Solo build/powera_keys
make test           # Ejecuta pruebas unitarias y valida profiles/*.json
make clean          # Elimina build/
```

### Ejecutar el puente local

1. Abre el popup de **PowerA MacAdapter** y cambia el selector de modo a **Bridge WebSocket**.
2. Ejecuta el puente en primer plano desde una terminal:

```bash
./build/powera_bridge --share-as-guide --verbose
```

Pulsa `Ctrl+C` en esa terminal para detenerlo limpiamente (envía vibración `0` y libera la interfaz USB).

Para validarlo sin la extensión, puedes abrir `web/tester.html` en modo **WebSocket directo**.

Opciones de `build/powera_bridge`:

| Opción | Descripción |
| --- | --- |
| `--port <num>` | Puerto TCP en `127.0.0.1` (por defecto `19876`; `0` = efímero). |
| `--deadzone <0.0..0.4>` | Zona muerta suavizada para los sticks (por defecto `0.10`). |
| `--vid <hex>` | Filtra por `idVendor` (p. ej. `0x20d6`). |
| `--pid <hex>` | Filtra por `idProduct` (p. ej. `0x200a`). |
| `--seize` | Usa `USBDeviceOpenSeize` / `USBInterfaceOpenSeize` directamente. |
| `--no-invert-y` | Desactiva la inversión de los ejes Y (por defecto se invierte de GIP al estándar W3C). |
| `--share-as-guide` | Mapea el botón `Share` (`buf[18] & 0x01`) también al índice W3C `16` (`Guide`). |
| `--verbose` | Muestra logs de conexiones WebSocket, vibración y cambios de estado. |
| `--keys-profile <ruta>` | Activa mapeo `CGEvent` integrado con un perfil JSON (por defecto `--keys-mode auto`). |
| `--keys-mode <auto\|always\|off>` | `auto` pausa `CGEvent` si un navegador Chromium está en foco con cliente WS activo; `always` ejecuta ambos; `off` desactiva `CGEvent`. |
| `--keys-sensitivity <0.1..200>` | Sobrescribe la sensibilidad de sticks en modo `mouse`/`scroll`. |
| `--keys-dry-run` | Imprime eventos `CGEvent` por stdout sin requerir permiso de Accesibilidad. |
| `--prompt-accessibility` | Abre el diálogo de permiso de Accesibilidad de macOS si no está autorizado. |
| `-h`, `--help` | Muestra la ayuda CLI. |

## Diagnóstico USB e informes automáticos

La herramienta `tools/usb_probe.c` permite inspeccionar descriptores USB, abrir la interfaz GIP (`0xff/0x47/0xd0`), enviar el paquete de encendido y registrar paquetes en vivo. Requiere haber compilado con `make` (o `make usb_probe`).

### Listar dispositivos USB y descriptores

```bash
./build/usb_probe --list
```

*(Sin argumentos ejecuta `--list` por defecto.)*

### Monitorear paquetes GIP

```bash
./build/usb_probe --monitor --init-gip --duration 20
```

Opciones de `--monitor`:

| Opción | Descripción |
| --- | --- |
| `--vid <valor>` | Filtra por Vendor ID específico (hexadecimal o decimal). |
| `--pid <valor>` | Filtra por Product ID específico (hexadecimal o decimal). |
| `--init-gip` | Envía el paquete GIP de encendido (`05 20 00 01 00`) por Interrupt OUT antes de escuchar. |
| `--duration <seg>` | Duración máxima en segundos (por defecto `10`; `0` = sin límite hasta `Ctrl+C`). |
| `--seize` | Solicita apertura con `USBDeviceOpenSeize` / `USBInterfaceOpenSeize` directamente. |
| `--show-all` | Muestra también paquetes consecutivos sin cambio de estado (ignorando `buf[2]`). |
| `--report <ruta>` | Guarda el informe Markdown en la ruta indicada. |
| `--no-report` | Desactiva la generación automática del informe Markdown. |

Por defecto, `--monitor` decodifica en vivo `cmd=0x20` (`GIP_CMD_INPUT`) y `cmd=0x07` (`GIP_CMD_VIRTUAL_KEY`), ignora el contador de secuencia `buf[2]` al detectar cambios y guarda automáticamente un informe Markdown en `reports/run-YYYYMMDD-HHMMSS.md` y una copia actualizada en `reports/latest.md` (incluso ante `Ctrl+C` o errores de apertura).

Si no se pasan `--vid` ni `--pid`, se busca automáticamente un dispositivo cuyo nombre contenga `Xbox` o `PowerA`, o cuyo `idVendor` sea `0x20d6`, `0x24c6`, `0x0e6f` o `0x045e`.

### Notas sobre permisos y acceso en macOS

- Si otro proceso o servicio reclama el dispositivo o la interfaz, `USBDeviceOpen` / `USBInterfaceOpen` pueden devolver `kIOReturnExclusiveAccess` (`0xe00002c5`); la herramienta reintenta con `Seize` (o puede forzarse con `--seize`).
- Dentro de entornos restringidos (sandbox), IOKit puede limitar la enumeración o el acceso a interfaces USB; ejecuta los binarios desde una terminal local de macOS.

## Alcance y limitaciones actuales

- **Cubierto hoy:**
  - Uso completo en navegadores basados en Chromium (**Microsoft Edge** y **Google Chrome**) vía **WebUSB directo** (sin servidor) y fallback **Bridge WebSocket**: 2 sticks analógicos con *deadzone* suavizada, gatillos analógicos `LT`/`RT`, 18 botones W3C (incluido `Share`), tasa de muestreo de 250 Hz y vibración `dual-rumble`.
  - Apps y juegos nativos en macOS vía mapeo teclado/ratón/scroll (`build/powera_keys` con `CGEvent` y perfiles JSON).
  - Funciona sin desactivar **SIP**, sin cuenta Apple Developer y sin tocar el firmware del control.
- **No cubierto todavía:**
  - **Gamepad virtual a nivel de sistema** (`DriverKit` / `IOHIDUserDevice`), ya que macOS exige *entitlements* restringidos de Apple o desactivar SIP en modo desarrollo local.
  - **Audio del jack de 3.5 mm** (`Interface #1`, endpoints Isochronous `0x08` OUT / `0x87` IN).

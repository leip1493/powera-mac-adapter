# powera-mac-adapter

Adaptador en espacio de usuario y herramienta de diagnóstico para controles con cable **PowerA para Xbox Series X|S** en **macOS (Apple Silicon)**. Utiliza únicamente frameworks nativos (`IOKit`, `CoreFoundation`, `CommonCrypto`) y sockets POSIX, **sin dependencias externas**, sin desactivar SIP y sin modificar el firmware del control.

## Modelo soportado y verificado

| Modelo comercial | Nombre USB | Fabricante | VID / PID | Protocolo | Estado |
| --- | --- | --- | --- | --- | --- |
| PowerA Enhanced Wired Controller (Xbox Series X\|S) | `Xbox Series X EnWired Controller Blue inline` | `BDA` | `0x20d6` / `0x200a` | Xbox GIP (`0xff/0x47/0xd0`) | Verificado (250 Hz, 18 botones, analógicos, Share, vibración) |

Consulta la ficha técnica completa (descriptores USB, inicialización IOKit, mapa byte a byte GIP, deriva en reposo y contrato WebSocket) en [docs/powera-20d6-200a.md](docs/powera-20d6-200a.md).

## Arquitectura y estructura del repositorio

```text
Control PowerA USB (0x20d6:0x200a)
  -> IOKit / GIP (build/powera_bridge)
  -> WebSocket local ws://127.0.0.1:19876 (RFC 6455)
  -> Extensión MV3: Service Worker -> Relay (ISOLATED) -> Inyector (MAIN)
  -> navigator.getGamepads() (W3C Standard Gamepad API + dual-rumble)
```

| Ruta | Descripción |
| --- | --- |
| `src/powera_bridge.c` | Puente nativo USB (IOKit GIP) → WebSocket con reconexión *hot-plug*, zona muerta suavizada, inversión de eje Y y vibración (`cmd=0x09`). |
| `src/ws_server.{h,c}` | Servidor WebSocket RFC 6455 ligero sobre `127.0.0.1` (hasta 8 clientes simultáneos). |
| `tools/usb_probe.c` | Utilidad de diagnóstico USB (`--list` y `--monitor`) para inspeccionar descriptores, inicializar GIP y capturar paquetes. |
| `tools/gip_report.{h,c}` | Decodificador GIP (`0x20` Input / `0x07` Guide), deduplicación ignorando `buf[2]` y generador de informes Markdown. |
| `extension/` | Extensión Manifest V3 para Microsoft Edge y Google Chrome (inyecta `Xbox Wireless Controller` estándar en `navigator.getGamepads()`). |
| `web/tester.html` | Probador visual autocontenido con modos **Gamepad API** y **WebSocket directo**, canvas de sticks, barras LT/RT, tasa en Hz y prueba de vibración. |
| `docs/powera-20d6-200a.md` | Ficha técnica y especificación detallada del modelo verificado `0x20d6:0x200a`. |

### Requisitos y compilación

- macOS con Xcode Command Line Tools (`clang` y SDK de macOS).
- Sin Homebrew, `libusb` ni paquetes externos.

```bash
make
```

Targets disponibles:

```bash
make all            # Compila build/usb_probe y build/powera_bridge
make usb_probe      # Solo build/usb_probe
make powera_bridge  # Solo build/powera_bridge
make clean          # Elimina build/
```

## Uso diario: Adaptador Web (Microsoft Edge / Chrome)

### 1. Arrancar el puente local en primer plano

Desde la raíz del repositorio, ejecuta `powera_bridge` en una terminal visible:

```bash
./build/powera_bridge --share-as-guide --verbose
```

Pulsa `Ctrl+C` en esa terminal para detenerlo limpiamente (envía vibración `0` y libera la interfaz USB).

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
| `-h`, `--help` | Muestra la ayuda CLI. |

### 2. Cargar la extensión desempaquetada en Edge o Chrome

- **Microsoft Edge**: abre `edge://extensions` → activa **Modo de desarrollador** → **Cargar desempaquetada** → selecciona la carpeta `extension/`.
- **Google Chrome**: abre `chrome://extensions` → activa **Modo de desarrollador** → **Cargar descomprimida** → selecciona la carpeta `extension/`.

La insignia del icono **PowerA MacAdapter** muestra el estado:

| Insignia | Color | Significado |
| --- | --- | --- |
| `ON` | Verde | Bridge local y control PowerA conectados y activos. |
| `WAIT` | Ámbar | Bridge local conectado, esperando conexión del control. |
| `OFF` | Gris | Bridge desconectado o extensión desactivada desde el popup. |

Desde el popup puedes activar/desactivar la inyección, editar el puerto WebSocket (por defecto `19876`), ver botones/gatillos/sticks en vivo y probar la vibración.

### 3. Probar el control

- **Probador local incluido**: abre `web/tester.html` en Edge o Chrome (alterna entre modo **Gamepad API** para validar la extensión y **WebSocket directo** para probar `powera_bridge`).
- **Probador externo**: `https://hardwaretester.com/gamepad`
- **Xbox Cloud Gaming**: `https://www.xbox.com/play` (con el puente activo y la extensión en `ON`).

## Diagnóstico USB (`usb_probe`) e informes automáticos

La herramienta `tools/usb_probe.c` permite inspeccionar descriptores USB, abrir la interfaz GIP (`0xff/0x47/0xd0`), enviar el paquete de encendido y registrar paquetes en vivo.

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
  - Uso completo en navegadores basados en Chromium (**Microsoft Edge** y **Google Chrome**): 2 sticks analógicos con *deadzone* suavizada, gatillos analógicos `LT`/`RT`, 18 botones W3C (incluido `Share`), tasa de muestreo de 250 Hz y vibración `dual-rumble`.
  - Funciona sin desactivar **SIP**, sin cuenta Apple Developer y sin tocar el firmware del control.
- **No cubierto todavía:**
  - **Gamepad virtual a nivel de sistema** para apps nativas (Steam, App Store, Apple Arcade, Safari sin extensión), ya que macOS exige *entitlements* restringidos de Apple (`DriverKit` / `IOHIDUserDevice`) o desactivar SIP en modo desarrollo local.
  - **Audio del jack de 3.5 mm** (`Interface #1`, endpoints Isochronous `0x08` OUT / `0x87` IN).

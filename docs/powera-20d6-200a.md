# Ficha técnica: PowerA Enhanced Wired Controller (`0x20d6:0x200a`)

Este documento recoge los descriptores USB, la secuencia de inicialización en macOS (Apple Silicon), el mapa exacto del protocolo Xbox GIP y la normalización hacia la **W3C Standard Gamepad API** verificados en hardware real con `powera-mac-adapter`.

> **Privacidad:** esta ficha no incluye el número de serie individual de la unidad probada.

## 1. Hardware identificado

| Campo | Valor verificado |
| --- | --- |
| Nombre USB (`Product`) | `Xbox Series X EnWired Controller Blue inline` |
| Modelo comercial | PowerA Enhanced Wired Controller for Xbox Series X\|S |
| Fabricante USB (`Vendor`) | `BDA` |
| `idVendor` (VID) | `0x20d6` |
| `idProduct` (PID) | `0x200a` |
| `bcdDevice` | `0x0101` |
| Clase / Subclase / Protocolo USB | `0xff` / `0x47` / `0xd0` (Microsoft GIP) |
| Configuraciones USB | `1` |
| Estado al conectar en macOS | `configActual=0` (sin driver nativo asociado) |

## 2. Descriptores USB verificados

Enumeración obtenida con `./build/usb_probe --list`:

- **`Configuration[0]`**: `bConfigurationValue=1`, `bNumInterfaces=2`, `wTotalLength=64`
  - **`Interface #0` (alt 0) — Gamepad GIP**
    - Clase/Subclase/Protocolo: `0xff` / `0x47` / `0xd0`
    - `Endpoint 0x01` (`ep=1 OUT`): `Interrupt`, `maxPacketSize=64`, `interval=4` (4 ms / **250 Hz**)
    - `Endpoint 0x81` (`ep=1 IN`): `Interrupt`, `maxPacketSize=64`, `interval=4` (4 ms / **250 Hz**)
  - **`Interface #1` (alt 0 / alt 1) — Audio 3.5 mm** *(no implementado actualmente)*
    - `alt 0`: clase `0xff` / `0x47` / `0xd0`, `0` endpoints
    - `alt 1`: clase `0xff` / `0x47` / `0xd0`, `2` endpoints:
      - `Endpoint 0x08` (`ep=8 OUT`): `Isoch`, `maxPacketSize=228`, `interval=1`
      - `Endpoint 0x87` (`ep=7 IN`): `Isoch`, `maxPacketSize=64`, `interval=1`

## 3. Inicialización en macOS Apple Silicon (IOKit)

### Por qué macOS no lo activa solo

El driver nativo de macOS (`XboxGamepad.dext`) únicamente reconoce los Vendor/Product ID oficiales de Microsoft (y un subconjunto acotado de dispositivos). Al detectar `0x20d6:0x200a` con clase propietaria `0xff/0x47/0xd0`, el sistema lo deja sin configurar (`configActual=0`) y no crea ningún nodo `IOHIDDevice`.

### Secuencia ejecutada por `usb_probe` y `powera_bridge`

1. Enumeración con `IOKit` (`kIOUSBDeviceClassName`) buscando por nombre (`Xbox`/`PowerA`) o `idVendor` (`0x20d6`, `0x24c6`, `0x0e6f`, `0x045e`).
2. Apertura mediante `USBDeviceOpen` (con fallback automático a `USBDeviceOpenSeize` ante `kIOReturnExclusiveAccess`, o forzado con `--seize`).
3. Lectura de configuración con `GetConfiguration`. Si es `0`, se ejecuta **`SetConfiguration(1)`** para que macOS exponga los `IOUSBHostInterface`.
4. Selección y apertura de **`Interface #0`** (`0xff/0x47/0xd0`), identificando los pipes `Interrupt`:
   - `pipeRef=1`: `0x01 OUT` (`maxPacketSize=64`, `interval=4`)
   - `pipeRef=2`: `0x81 IN` (`maxPacketSize=64`, `interval=4`)
5. Envío del paquete **GIP Power-On** por `Interrupt OUT` (`WritePipe`):
   ```text
   05 20 00 01 00
   ```
6. Respuesta inicial del control por `Interrupt IN`:
   - Paquete de estado `GIP_CMD_STATUS` (`cmd=0x03`, 8 bytes):
     ```text
     03 20 <seq> 04 80 00 00 00
     ```
   - Inicio del flujo de entrada `GIP_CMD_INPUT` (`cmd=0x20`, **36 bytes**) cada **4 ms (250 Hz)**.

### Nota técnica sobre lecturas Interrupt en IOKit

En macOS, `ReadPipeTO` sobre pipes `Interrupt` devuelve `kIOReturnBadArgument` (`0xe00002c2`) porque los timeouts síncronos solo aplican a pipes `Bulk`. Por ese motivo tanto `tools/usb_probe.c` como `src/powera_bridge.c` utilizan **`ReadPipeAsync`** acompañado de `CFRunLoopRunInMode` para poder cortar limpiamente con `Ctrl+C`, respetar `--duration` y atender desconexiones o comandos de vibración.

### Inicialización directa desde el navegador (WebUSB)

En el modo por defecto sin servidor, `extension/webusb-gip.js` ejecuta la misma secuencia USB directamente desde el Service Worker MV3 usando `navigator.usb`:

1. `device.open()` sobre el dispositivo previamente autorizado.
2. `device.selectConfiguration(1)` si la configuración activa no es `1`.
3. `device.claimInterface(0)` para reclamar `Interface #0` (`0xff/0x47/0xd0`).
4. `device.transferOut` con el paquete GIP Power-On (`05 20 00 01 00`).
5. Bucle asíncrono `device.transferIn` decodificando `cmd=0x20` (`GIP_CMD_INPUT`) y `cmd=0x07` (`GIP_CMD_VIRTUAL_KEY`), más envío de vibración `cmd=0x09` por `transferOut`.

La autorización inicial (`navigator.usb.requestDevice()`) se realiza una sola vez desde la pestaña dedicada `extension/pair.html` (para evitar que macOS cierre el popup de la extensión al abrir el selector nativo de dispositivos USB). No debe ejecutarse `powera_bridge` al mismo tiempo que el modo WebUSB, ya que ambos reclaman exclusivamente `Interface #0`.

## 4. Mapa byte a byte del protocolo GIP

### Paquete de entrada `cmd=0x20` (`GIP_CMD_INPUT`, 36 bytes verificados)

| Offset | Tipo / Campo | Descripción verificada |
| --- | --- | --- |
| `buf[0]` | `uint8` | Comando: `0x20` (`GIP_CMD_INPUT`). |
| `buf[1]` | `uint8` | Flags (`0x00` en las capturas). |
| `buf[2]` | `uint8` | Contador de secuencia incremental (`0x00..0xFF`). Se **ignora** al deduplicar cambios reales. |
| `buf[3]` | `uint8` | Longitud de payload: `0x20` (32 bytes; total 36 bytes). |
| `buf[4]` | `uint8` (`buttons1`) | Máscara verificada `0xfc`: `0x04=Menu`, `0x08=View`, `0x10=A`, `0x20=B`, `0x40=X`, `0x80=Y`. *(Bits `0x01`/`0x02` no se activaron.)* |
| `buf[5]` | `uint8` (`buttons2`) | Máscara verificada `0xff`: `0x01=Up`, `0x02=Down`, `0x04=Left`, `0x08=Right`, `0x10=LB`, `0x20=RB`, `0x40=LS`, `0x80=RS`. |
| `buf[6..7]` | `uint16_le` | Gatillo izquierdo `LT`, rango verificado `0..1023`. |
| `buf[8..9]` | `uint16_le` | Gatillo derecho `RT`, rango verificado `0..1023`. |
| `buf[10..11]` | `int16_le` | Stick izquierdo X (`LX`), rango verificado `-32768..32767`. |
| `buf[12..13]` | `int16_le` | Stick izquierdo Y (`LY`), rango verificado `-32768..32767` *(en GIP positivo es arriba)*. |
| `buf[14..15]` | `int16_le` | Stick derecho X (`RX`), rango verificado `-32768..32767`. |
| `buf[16..17]` | `int16_le` | Stick derecho Y (`RY`), rango verificado `-32768..32767` *(en GIP positivo es arriba)*. |
| `buf[18]` | `uint8` (extra) | Bit `0x01` verificado: botón **Share** (`Xbox Series X\|S`). |
| `buf[19..35]` | `uint8[17]` (extra) | Observados en `0x00` durante las pruebas. |

### Deriva en reposo y zona muerta (*deadzone*)

En las capturas de la unidad probada, los sticks en reposo reportaron un leve *offset* (~7%):

- `LX ≈ -2238`
- `LY ≈ -2426`
- `RX ≈ -2195`
- `RY ≈ 891`

Por esta razón `powera_bridge` aplica por defecto una **zona muerta suavizada de `0.10` (10%)** (`--deadzone 0.10`), reescalando suavemente el rango restante hacia `[-1.0, 1.0]` para evitar *drift* en reposo sin perder resolución útil.

### Botón Guide (`cmd=0x07`) y fallback `--share-as-guide`

En el protocolo GIP estándar, el botón central Xbox/Guide se envía como `GIP_CMD_VIRTUAL_KEY` (`cmd=0x07`, `len >= 5`, estado en `buf[4] & 0x01`). Tanto `usb_probe` como `powera_bridge` decodifican `cmd=0x07`.

En la captura inicial de 20 s no apareció ningún paquete `cmd=0x07`. Si el botón Guide no reporta en alguna situación o juego en la nube, `powera_bridge` ofrece el flag **`--share-as-guide`**, que refleja el botón Share (`buf[18] & 0x01`) también en el índice W3C `16` (`Guide`). En modo WebUSB, tanto la **zona muerta** (`0–30%`, `10%` por defecto) como **Share como botón Guide** se ajustan en vivo desde el popup de la extensión.

### Paquete de vibración (`cmd=0x09`, 13 bytes)

Al recibir una orden de vibración por WebSocket, `powera_bridge` envía por el pipe `Interrupt OUT`:

```text
09 00 <seq> 09 00 0f 00 00 <strong 0..100> <weak 0..100> <dur_10ms 0..255> 00 00
```

- `strong`: motor izquierdo (`0..100`, escalado desde `0.0..1.0`).
- `weak`: motor derecho (`0..100`, escalado desde `0.0..1.0`).
- `dur_10ms`: duración en múltiplos de 10 ms (`0..255`, equivalente a `0..2550 ms`).
- Al salir limpiamente con `SIGINT`/`SIGTERM`, el puente envía un paquete con `strong=0`, `weak=0`, `dur_10ms=0` para apagar la vibración.

## 5. Mapeo GIP → W3C Standard Gamepad

### Ejes (`axes[0..3]`)

| Índice W3C | Origen GIP | Rango | Notas |
| --- | --- | --- | --- |
| `axes[0]` | `LX` (`buf[10..11]`) | `-1.0..1.0` | Deadzone suavizada (`--deadzone`). |
| `axes[1]` | `LY` (`buf[12..13]`) | `-1.0..1.0` | Invertido por defecto (W3C: negativo es arriba). Usar `--no-invert-y` para desactivar. |
| `axes[2]` | `RX` (`buf[14..15]`) | `-1.0..1.0` | Deadzone suavizada (`--deadzone`). |
| `axes[3]` | `RY` (`buf[16..17]`) | `-1.0..1.0` | Invertido por defecto (W3C: negativo es arriba). Usar `--no-invert-y` para desactivar. |

### Botones (`buttons[0..17]`)

| Índice W3C | Botón | Origen GIP |
| --- | --- | --- |
| `0` | A | `buf[4] & 0x10` |
| `1` | B | `buf[4] & 0x20` |
| `2` | X | `buf[4] & 0x40` |
| `3` | Y | `buf[4] & 0x80` |
| `4` | LB | `buf[5] & 0x10` |
| `5` | RB | `buf[5] & 0x20` |
| `6` | LT | `buf[6..7]` (`uint16_le / 1023.0`, analógico `0.0..1.0`) |
| `7` | RT | `buf[8..9]` (`uint16_le / 1023.0`, analógico `0.0..1.0`) |
| `8` | View | `buf[4] & 0x08` |
| `9` | Menu | `buf[4] & 0x04` |
| `10` | LS | `buf[5] & 0x40` |
| `11` | RS | `buf[5] & 0x80` |
| `12` | D-Pad Up | `buf[5] & 0x01` |
| `13` | D-Pad Down | `buf[5] & 0x02` |
| `14` | D-Pad Left | `buf[5] & 0x04` |
| `15` | D-Pad Right | `buf[5] & 0x08` |
| `16` | Guide | `cmd=0x07` (`buf[4] & 0x01`), o también Share con `--share-as-guide` |
| `17` | Share | `buf[18] & 0x01` (si `len > 18`) |

## 6. Contrato WebSocket (`ws://127.0.0.1:19876`)

El servidor WebSocket (`src/ws_server.c`) implementa RFC 6455 sobre `127.0.0.1` (puerto por defecto `19876`, hasta 8 clientes simultáneos).

### Bridge → Cliente (`state`)

Se emite en cada cambio de estado, al conectarse un nuevo cliente y como *heartbeat* cada `2000 ms`:

```json
{"t":"state","connected":true,"device":"Xbox Series X EnWired Controller Blue inline","vid":"0x20d6","pid":"0x200a","axes":[0.0000,0.0000,0.0000,0.0000],"buttons":[0,0,0,0,0,0,0.0000,0.0000,0,0,0,0,0,0,0,0,0,0],"ts":1735320000000}
```

Cuando el control está desconectado:

```json
{"t":"state","connected":false,"device":"","vid":"","pid":"","axes":[0,0,0,0],"buttons":[0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0],"ts":1735320000000}
```

### Cliente → Bridge (`rumble`)

```json
{"t":"rumble","strong":0.5,"weak":0.2,"duration":200}
```

- `strong`, `weak`: `0.0..1.0`
- `duration`: milisegundos (`0..2550`)

## 7. Advertencia sobre herramientas de flasheo de firmware

Existen utilidades externas de la comunidad como `powera-flash` (`jki127/powera-xbox-mac`) que modifican el firmware interno de ciertos controles PowerA para reportar el USB ID oficial de Xbox One S (`0x045e:0x02ea`).

- Dichas herramientas están diseñadas para el **PowerA Enhanced Wired Controller de Xbox One (`0x24c6:0x581a`, modelo `1505660-03`)**.
- **No deben aplicarse al modelo Xbox Series X|S (`0x20d6:0x200a`)**: el *bootloader* de PowerA no permite respaldar el firmware original y flashear una imagen incompatible conlleva riesgo de dejar el control inutilizable (*brick*).
- `powera-mac-adapter` opera exclusivamente en espacio de usuario desde macOS, sin modificar el firmware del control ni la configuración de seguridad (SIP) del sistema.

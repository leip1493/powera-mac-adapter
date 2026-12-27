# powera-mac-adapter

Herramienta y proyecto base para diagnosticar y adaptar un control con cable **PowerA para Xbox Series X|S** en **macOS (Apple Silicon)** utilizando únicamente frameworks nativos del sistema (`IOKit` y `CoreFoundation`), sin dependencias externas.

## Fase 1: Diagnóstico USB (`usb_probe`)

La herramienta `tools/usb_probe.c` permite inspeccionar cómo macOS enumera el control por USB, validar descriptores de configuración/interfaces/endpoints, comprobar acceso exclusivo a la interfaz GIP (`0xFF/0x47/0xD0`), enviar el paquete estándar de encendido GIP y observar los paquetes de entrada en tiempo real al pulsar botones o mover los sticks.

### Requisitos

- macOS con Xcode Command Line Tools instalados (`clang` y SDK de macOS).
- No requiere Homebrew, `libusb` ni librerías de terceros.

### Compilación

```bash
make
```

Para limpiar los artefactos generados:

```bash
make clean
```

El binario se genera en `build/usb_probe`.

### Uso

#### 1. Listar todos los dispositivos USB y sus descriptores

```bash
./build/usb_probe --list
```

*(Si se ejecuta `./build/usb_probe` sin argumentos, utiliza `--list` por defecto.)*

Muestra para cada dispositivo USB detectado por IOKit:

- Nombre de producto, fabricante y número de serie.
- `idVendor`, `idProduct`, `bcdDevice`, `locationID`.
- Clase, subclase, protocolo y número de configuraciones.
- Listado de interfaces (`bInterfaceNumber`, `bInterfaceClass`, `bInterfaceSubClass`, `bInterfaceProtocol`, `bNumEndpoints`) y endpoints (dirección, `IN`/`OUT`, tipo de transferencia, `maxPacketSize` e `interval`).

#### 2. Monitorear el control e inicializar protocolo GIP

```bash
./build/usb_probe --monitor --init-gip
```

Opciones disponibles para `--monitor`:

| Opción | Descripción |
| --- | --- |
| `--vid 0xXXXX` | Filtra por Vendor ID específico (hexadecimal o decimal). |
| `--pid 0xXXXX` | Filtra por Product ID específico (hexadecimal o decimal). |
| `--init-gip` | Envía el paquete GIP de encendido (`05 20 00 01 00`) por el pipe Interrupt OUT antes de escuchar. |
| `--duration <seg>` | Duración del monitoreo en segundos (por defecto `10`; `0` para ejecutar hasta `Ctrl+C`). |
| `--seize` | Solicita apertura con `USBDeviceOpenSeize` / `USBInterfaceOpenSeize` directamente. |
| `--show-all` | Muestra también paquetes consecutivos sin cambio de estado (ignorando `buf[2]`). |
| `--report <ruta>` | Guarda el informe Markdown de la corrida en la ruta indicada. |
| `--no-report` | Desactiva la generación automática del informe Markdown. |

Por defecto, cada ejecución de `--monitor` decodifica paquetes GIP en vivo (`0x20` Input y `0x07` Guide) y genera automáticamente un informe Markdown en `reports/run-YYYYMMDD-HHMMSS.md` y una copia actualizada en `reports/latest.md` (incluso si finaliza con `Ctrl+C` o con error de apertura/inicialización).

Si no se especifican `--vid` ni `--pid`, la herramienta busca automáticamente un dispositivo cuyo nombre contenga `Xbox` o `PowerA`, o cuyo `idVendor` corresponda a `0x20d6`, `0x24c6`, `0x0e6f` o `0x045e`.

### Notas sobre permisos y acceso en macOS

- Si otro driver o servicio del sistema ya reclamó el dispositivo o la interfaz, `USBDeviceOpen` o `USBInterfaceOpen` devolverán `kIOReturnExclusiveAccess` (`0xe00002c5`). En ese caso la herramienta intenta automáticamente `USBDeviceOpenSeize` / `USBInterfaceOpenSeize` (o puede forzarse desde el inicio con `--seize`).
- Si el proceso se ejecuta dentro de un entorno restringido (sandbox), IOKit puede limitar la enumeración o el acceso a interfaces USB; ejecútalo directamente desde una terminal local de macOS.
- Pulsa `Ctrl+C` en cualquier momento para detener la lectura y cerrar los pipes, la interfaz y el dispositivo limpiamente.

## Fase 3: Adaptador Web (Microsoft Edge / Chrome)

Esta fase conecta el puente local WebSocket (`powera_bridge`) con una extensión de navegador Manifest V3 (`extension/`) que expone el control PowerA como un mando Xbox estándar mediante la **W3C Gamepad API** (incluyendo vibración `dual-rumble`), más una página visual de pruebas (`web/tester.html`).

### 1. Compilar y ejecutar el puente en primer plano

Desde la raíz del repositorio, compila los binarios y levanta `powera_bridge` en primer plano en una terminal visible:

```bash
make
./build/powera_bridge
```

Por defecto, el puente escucha en `ws://127.0.0.1:19876`. Pulsa `Ctrl+C` en esa terminal cuando quieras detenerlo.

### 2. Cargar la extensión desempaquetada en Edge o Chrome

- **Microsoft Edge**:
  1. Abre `edge://extensions`.
  2. Activa el interruptor **Modo de desarrollador** (panel lateral izquierdo).
  3. Haz clic en **Cargar desempaquetada** (*Load unpacked*).
  4. Selecciona la carpeta `extension/` dentro de este repositorio.
- **Google Chrome**:
  1. Abre `chrome://extensions`.
  2. Activa **Modo de desarrollador** (esquina superior derecha).
  3. Haz clic en **Cargar descomprimida** (*Load unpacked*).
  4. Selecciona la carpeta `extension/` dentro de este repositorio.

El icono de **PowerA MacAdapter** en la barra del navegador indica el estado actual:

| Insignia | Color | Significado |
| --- | --- | --- |
| `ON` | Verde | Bridge local y control PowerA conectados y activos. |
| `WAIT` | Ámbar | Bridge local conectado, esperando a que se conecte el control PowerA. |
| `OFF` | Gris | Bridge desconectado o extensión desactivada desde el popup. |

Desde el popup de la extensión puedes activar/desactivar la inyección, cambiar el puerto WebSocket (por defecto `19876`), ver sticks/gatillos/botones en vivo y enviar un pulso corto de prueba de vibración.

### 3. Probar el control

- **Probador local incluido**: abre `web/tester.html` directamente en Edge o Chrome.
  - En modo **Gamepad API (`navigator.getGamepads()`)** validas de extremo a extremo la extensión, los 2 sticks, LT/RT, los 18 botones W3C, la frecuencia en Hz y la vibración `dual-rumble`.
  - En modo **WebSocket directo (`ws://127.0.0.1:19876`)** puedes diagnosticar el puente `powera_bridge` sin depender de la extensión.
- **Probador externo**: visita `https://hardwaretester.com/gamepad` y mueve los sticks o pulsa botones.
- **Xbox Cloud Gaming**: abre `https://www.xbox.com/play` en Edge o Chrome con el puente activo y la extensión en estado `ON`.


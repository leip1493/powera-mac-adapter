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
| `--show-all` | Muestra también paquetes consecutivos idénticos del mismo tipo de reporte. |

Si no se especifican `--vid` ni `--pid`, la herramienta busca automáticamente un dispositivo cuyo nombre contenga `Xbox` o `PowerA`, o cuyo `idVendor` corresponda a `0x20d6`, `0x24c6`, `0x0e6f` o `0x045e`.

### Notas sobre permisos y acceso en macOS

- Si otro driver o servicio del sistema ya reclamó el dispositivo o la interfaz, `USBDeviceOpen` o `USBInterfaceOpen` devolverán `kIOReturnExclusiveAccess` (`0xe00002c5`). En ese caso la herramienta intenta automáticamente `USBDeviceOpenSeize` / `USBInterfaceOpenSeize` (o puede forzarse desde el inicio con `--seize`).
- Si el proceso se ejecuta dentro de un entorno restringido (sandbox), IOKit puede limitar la enumeración o el acceso a interfaces USB; ejecútalo directamente desde una terminal local de macOS.
- Pulsa `Ctrl+C` en cualquier momento para detener la lectura y cerrar los pipes, la interfaz y el dispositivo limpiamente.

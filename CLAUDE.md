# fm1buddy: adaptación a la ESP32-8048S043C (para Claude Code)

Este repositorio es fm1buddy (konsumer, GPL-3.0) con un entorno nuevo, `s43`, para la placa Sunton
**ESP32-8048S043C** (4.3", 800x480). El dueño tiene un M-VAVE FM-1 y un Mac. Se conecta al FM-1 **solo por
Bluetooth MIDI**.

## Estado

- La rama `esp32-8048s043c` compila (`pio run -e s43`: RAM 26%, flash 30%). **Todavía no se ha probado en la
  placa real.**
- Archivos nuevos: `src/s43/main_s43.cpp` (pantalla RGB y touch GT911), `src/s43/hal_s43.cpp` (SD por SPI, log por
  serial), `src/s43/usb_none_s43.cpp` (sustitutos de todo lo que necesita host USB). Se reutiliza
  `src/s3/ble_s3.cpp` sin cambios. El resto de `src/app` no se tocó.

## Hardware (ESP32-8048S043C)

- ESP32-S3 N16R8. El USB-C pasa por un **CH340** (UART0): sirve para cargar el firmware y para la consola serial
  (115200).
- Pantalla ST7262 RGB de 16 bits: HSYNC 39, VSYNC 41, DE 40, PCLK 42; datos B 8,3,46,9,1 / G 5,6,7,15,16,4 /
  R 45,48,47,21,14; luz de fondo en GPIO2; pclk 12.5 MHz.
- Touch GT911 por I2C SDA 19 / SCL 20, dirección 0x5D o 0x14 (se detecta sola).
- SD por SPI: CS 10, MOSI 11, SCK 12, MISO 13.
- **No hay host USB:** los pines 19/20 (el USB nativo del S3) los usa el touch. Por eso no funcionan instalar
  firmwares al FM-1, la recuperación, el disco USB, la grabación de audio USB ni el MIDI USB al computador.

## Cómo se dibuja

La app está hecha para 320x240. `flush()` dibuja cada píxel como un bloque de 2x2, centrado: queda en 640x480, con
franjas negras de 80 px a cada lado. El touch se convierte al revés: `(x-80)/2`, `y/2`.

## Compilar, cargar y monitorear (Mac)

```sh
pio run -e s43 -t upload        # el puerto aparece como /dev/cu.wchusbserial* o /dev/cu.usbserial*
pio device monitor -b 115200
```

Si la carga falla: mantener BOOT, tocar RST y soltar BOOT. Después se puede usar la consola serial con
`tools/s3.py` (`shot`, `tap X Y`, `log`). Las coordenadas son las de 320x240.

## Lista de pruebas (en orden)

1. Arranca: el log muestra `touch: GT911 at 0x..` y `fm1buddy (ESP32-8048S043C): up`.
2. Imagen: si los colores salen cambiados (rojo↔azul), invertir el orden de `data[]` en `panelBegin()`. Si la
   imagen se corre o parpadea, bajar `pclk_hz` a 10 MHz o agregar `bounce_buffer_size_px = 800*10`.
3. Touch: si queda espejado o girado, corregirlo en `readFingers()`. También está Settings > Touch para calibrar.
4. SD: el log dice `sd mounted` (FAT32).
5. Bluetooth: MIDI > activar Bluetooth > buscar > tocar el FM-1. Luego la página Touch controller (pads y X/Y)
   debe sonar en el FM-1.
6. Wi-Fi y Bluetooth no funcionan al mismo tiempo (está así en el diseño original).

## Pendientes y posibles mejoras

- Ocultar en la interfaz las opciones que necesitan USB (instalar firmware, Recover, USB disk, grabación). Hoy
  aparecen pero no hacen nada.
- Aprovechar los 800x480 completos: subir `SCREEN_W/H` en `src/app/ui_priv.h` y revisar el layout de cada página.
- Opcional: MIDI por cable al jack de 3.5 mm del FM-1 (TX por UART en un pin libre del conector P2/P3).

# fm1buddy: adaptación a la ESP32-8048S043C (para Claude Code)

Este repositorio es fm1buddy (konsumer, GPL-3.0) con un entorno nuevo, `s43`, para la placa Sunton
**ESP32-8048S043C** (4.3", 800x480). El dueño tiene un M-VAVE FM-1 y un Mac. Se conecta al FM-1 **solo por
Bluetooth MIDI**.

## Estado

- La rama `esp32-8048s043c` compila (`pio run -e s43`: RAM 26%, flash 29%) y **ya se probó en la placa real**:
  arranque, imagen, touch y Bluetooth MIDI funcionan (la página Touch controller suena en el FM-1, con el FM-1
  original V15 y con JIANT). **Falta probar la SD** (no hay tarjeta) y **la luz de fondo con PWM**.
- Archivos nuevos: `src/s43/main_s43.cpp` (pantalla RGB y touch GT911), `src/s43/hal_s43.cpp` (SD por SPI, log por
  serial), `src/s43/usb_none_s43.cpp` (sustitutos de todo lo que necesita host USB). Se reutiliza
  `src/s3/ble_s3.cpp`, con un arreglo (abajo).
- Cambios fuera de `src/s43`:
  - `src/s3/ble_s3.cpp`, `dial()`: la dirección se pasa como `ble_addr_t`. Con NimBLE-Arduino 2.x,
    `NimBLEAddress(uint8_t[6], type)` invierte los bytes, y `peers[].addr` está guardado con el byte menos
    significativo primero; la placa marcaba a una dirección inexistente y la conexión se agotaba (status 13).
  - `src/app/page_midi.cpp`: `reload()` conserva el scroll al reconstruir la página (antes saltaba arriba en cada
    reintento o resultado de búsqueda BLE).

## Hardware (ESP32-8048S043C)

- ESP32-S3 N16R8. El USB-C pasa por un **CH340** (UART0): sirve para cargar el firmware y para la consola serial
  (115200).
- Pantalla ST7262 RGB de 16 bits: HSYNC 39, VSYNC 41, DE 40, PCLK 42; datos B 8,3,46,9,1 / G 5,6,7,15,16,4 /
  R 45,48,47,21,14; luz de fondo en GPIO2; pclk 12.5 MHz (se ve bien, colores correctos, sin parpadeo).
- **Luz de fondo:** con PWM (`ledcAttach`, 5 kHz) la pantalla se quedaba negra aunque la señal RGB estaba bien.
  `hal::backlight()` en `hal_s43.cpp` es hoy solo encendido/apagado, así que el slider de brillo no hace nada.
- Touch GT911 por I2C SDA 19 / SCL 20, dirección 0x5D o 0x14 (se detecta sola).
- SD por SPI: CS 10, MOSI 11, SCK 12, MISO 13.
- **No hay host USB:** los pines 19/20 (el USB nativo del S3) los usa el touch. Por eso no funcionan instalar
  firmwares al FM-1, la recuperación, el disco USB, la grabación de audio USB ni el MIDI USB al computador.

## Cómo se dibuja

La app está hecha para 320x240. `flush()` dibuja cada píxel como un bloque de 2x2, centrado: queda en 640x480, con
franjas negras de 80 px a cada lado. El touch se convierte al revés: `(x-80)/2`, `y/2`.

## Compilar, cargar y monitorear (Mac)

```sh
pio run -e s43 -t upload        # el puerto aparece como /dev/cu.wchusbserial* o /dev/cu.usbserial* (aquí: usbserial-110)
pio device monitor -b 115200
```

`pio` no está en el PATH de este Mac: se instaló con pip en un entorno virtual, `~/.venvs/platformio/bin/pio`
(Homebrew bloquea el `pip install` global).

Si la carga falla: mantener BOOT, tocar RST y soltar BOOT. Después se puede usar la consola serial con
`tools/s3.py` (`shot`, `tap X Y`, `log`). Las coordenadas son las de 320x240. `tools/s3.py` busca
`/dev/cu.usbmodem*`, así que aquí hay que pasar `PORT=/dev/cu.usbserial-110`. `shot` son 150 KB a 115200: el script
se agota; hay que leer con más margen (~15 s).

Cosas que conviene saber al depurar:
- **MIDI routing arranca apagado** tras cada reinicio (no se guarda salvo "Start it on power-up"). Con routing
  apagado la pila Bluetooth está pausada: no busca ni conecta. Actívalo primero en la página MIDI.
- La pantalla puede quedarse con colores planos pasando después de cambiar `pclk` en vivo; RST no basta, hace
  falta quitar y volver a poner el USB-C.
- El log BLE de `ble_s3.cpp` es mínimo (solo "on"/"off"). Para depurar la conexión hay que añadir logs en los
  callbacks de `ClientCB` (con `esp_rom_printf`, porque corren en la tarea de NimBLE).

## Lista de pruebas (en orden)

1. ✅ Arranca: el log muestra `touch: GT911 at 0x..` y `fm1buddy (ESP32-8048S043C): up`. (El GT911 dice 480x272,
   pero el touch quedó bien.)
2. ✅ Imagen: colores correctos y estable con `pclk` 12.5 MHz. Si algún día se cambian, invertir `data[]` en
   `panelBegin()` (rojo↔azul) o bajar `pclk_hz` / agregar `bounce_buffer_size_px = 800*10` (imagen corrida o parpadeo).
3. ✅ Touch: responde donde se toca. Settings > Touch sirve para calibrar si hiciera falta.
4. ⏳ SD: el log dice `sd mounted` (FAT32). Sin tarjeta da `Card Failed` y `sd none`: es normal.
5. ✅ Bluetooth: MIDI > activar **MIDI routing** > activar Bluetooth > buscar > tocar el FM-1. Luego la página
   Touch controller (pads y X/Y) suena en el FM-1. Se anuncia como `FM-1_BLE` (firmware original V15, ya trae
   Bluetooth MIDI) o `JIANT FM-1` (JIANT: MENU > SYSTEM > BLUETOOTH ON, fila en `ADV`; no dejarla en `AIR`, que
   deja de anunciarse). El FM-1 acepta una sola conexión: desconectarlo del Mac antes.
6. Wi-Fi y Bluetooth no funcionan al mismo tiempo (está así en el diseño original).

## Pendientes y posibles mejoras

- Recuperar el brillo por PWM (probar otra frecuencia o resolución de `ledc` en `hal::backlight()`).
- MIDI routing y Bluetooth: guardarlos por defecto al arrancar ("Start it on power-up") para no activarlos a mano.
- Ocultar en la interfaz las opciones que necesitan USB (instalar firmware, Recover, USB disk, grabación). Hoy
  aparecen pero no hacen nada.
- Aprovechar los 800x480 completos: subir `SCREEN_W/H` en `src/app/ui_priv.h` y revisar el layout de cada página.
- Opcional: MIDI por cable al jack de 3.5 mm del FM-1 (TX por UART en un pin libre del conector P2/P3).

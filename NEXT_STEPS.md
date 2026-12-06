# Próximos pasos (ESP32-8048S043C)

Estado al 2026-12-05: arranque, imagen, touch y Bluetooth MIDI probados en la placa real; la página Touch controller
suena en el FM-1 (original V15 y JIANT). Ver `CLAUDE.md` para el detalle del hardware y de cómo depurar.

Orden sugerido: 2 y 3, luego 6, luego 4 y 5; el 1 en cualquier hueco.

## Arreglos rápidos

### 1. Brillo por PWM
- **Qué pasa:** con `ledcAttach` a 5 kHz la pantalla se quedaba negra aunque la señal RGB estaba bien. Hoy
  `hal::backlight()` (`src/s43/hal_s43.cpp`) es solo encendido/apagado y el slider de brillo no hace nada. No se
  conoce la causa exacta.
- **Plan:** probar otra frecuencia y resolución (p. ej. 1 kHz o 20 kHz con 10 bits) o un canal `ledc` explícito. Cada
  prueba necesita que alguien mire la pantalla.
- **Esfuerzo:** bajo (2 a 4 cargas de firmware). **Valor:** poco; no bloquea nada.

### 2. MIDI routing y Bluetooth al arrancar
- **Qué pasa:** tras cada reinicio hay que activar MIDI routing y Bluetooth a mano. Existe el interruptor "Start it on
  power-up" en la página MIDI, pero no queda activo por defecto.
- **Plan:** dejarlo activo por defecto en este entorno, o confirmar que guardándolo basta. El FM-1 recordado debería
  reconectar solo.
- **Esfuerzo:** bajo. **Valor:** alto para el uso diario (se enciende y suena).

### 3. Ocultar las opciones que necesitan USB
- **Qué pasa:** instalar firmware, Recover, USB disk y grabación aparecen pero no hacen nada (no hay host USB).
- **Plan:** la interfaz ya consulta cosas como `hal::usbHost()`; esconder lo que no aplica con esas consultas o con
  `#ifdef BOARD_S43`. Toca `src/app`, que hasta ahora no se había modificado salvo `page_midi.cpp`.
- **Esfuerzo:** medio-bajo; hay que revisar cada página sin romper las otras placas.

## Pruebas que dependen de algo externo

### 4. SD
- Falta una microSD en FAT32. El código y los pines ya están; solo hay que ver `sd mounted` en el log. Desbloquea
  backups, `midimap.txt` (reglas de mapeo) y guardar ajustes en tarjeta. Sin tarjeta el log da `Card Failed` y
  `sd none`: es normal.

### 5. Robustez del Bluetooth
- Probar: apagar y encender el FM-1 y ver si la placa reconecta sola, distancia máxima, uso prolongado y latencia de
  los pads. Si hubiera más FM-1, probar los hasta 3 guardados (`SAVED = 3`). No es código: son pruebas con el equipo.

## Trabajo grande

### 6. Usar los 800x480 completos
- **Hoy:** la app se dibuja a 320x240 y `flush()` la escala 2x (640x480 centrado, franjas negras de 80 px).
- **Plan:** subir `SCREEN_W/H` en `src/app/ui_priv.h`, quitar el escalado de `flush()` y revisar el layout de cada
  página. Se puede hacer página por página; empezar por Touch controller y MIDI.
- **Beneficios:** más espacio, pads más grandes, texto más nítido y un `flush()` más rápido (desaparece el buffer
  ampliado en PSRAM).
- **Riesgo:** el resto de `src/app` está pensado para pantallas pequeñas; hay que decidir si se separa por entorno o
  se hace adaptable. **Esfuerzo:** alto.

## Opcionales

### 7. MIDI por cable al jack de 3.5 mm del FM-1
- Ya no hace falta porque el Bluetooth funciona. Reservarlo por si el enlace BLE resulta inestable (latencia o
  cortes). Requiere un conector (TX por UART en un pin libre del conector P2/P3).

### 8. Contribuir el arreglo de la dirección BLE al repo original
- El bug (`NimBLEAddress(uint8_t[6], type)` invierte los bytes desde NimBLE-Arduino 2.x) está en
  `src/s3/ble_s3.cpp`, que comparte la placa original (CYD-S3), así que probablemente también afecta a su Bluetooth.
  Sería un PR al repo original. Solo si el dueño lo decide.

## Referencias
- Wi-Fi y Bluetooth no funcionan al mismo tiempo (diseño original).
- Compilar con `~/.venvs/platformio/bin/pio run -e s43 -t upload`; el puerto es `/dev/cu.usbserial-110`.
- Para subir a `gabola` puede hacer falta `git -c http.postBuffer=524288000 push`.

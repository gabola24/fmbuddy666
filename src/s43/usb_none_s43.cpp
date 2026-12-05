// The parts of hal.h and board.h that need the S3's own USB (src/s3: usb, key, uac, disk, computer), on a board that
// has none: the ESP32-8048S043C's GPIO19/20 are its touch panel's I2C, and its USB-C is a CH340. Nothing is ever on
// the "hub" (MIDI devices 0-3); MIDI goes to Bluetooth (devices 4-7) only
#include <Arduino.h>

#include "board.h"
#include "hal.h"
#include "midi.h"

// --- usb_s3.cpp
bool hal::storageSeen(uint16_t, uint16_t) {
  return false;
}

bool hal::storageThere(uint16_t, uint16_t) {
  return false;
}

bool hal::storageCommand(const uint8_t*, uint8_t, bool, uint8_t*, uint32_t, uint32_t* got, uint32_t) {
  if (got) {
    *got = 0;
  }
  return false;
}

uint32_t hal::midiSent(int) {
  return 0;
}

uint32_t hal::midiOut(int d, const uint8_t* p, uint32_t n) {
  if (d < MIDI_USB) {
    return n;  // (nothing there: taken, and dropped)
  }
  return board::bleOut(d, p, n);
}

int board::usbSlot(uint8_t) {
  return -1;
}

bool hal::usbHost() {
  return false;
}

void hal::usbRestart() {}

void board::usbHostBegin() {}

// --- key_s3.cpp
void hal::keyStart() {}

int hal::keyState() {
  return KEY_IDLE;
}

// --- uac_s3.cpp
void board::audioPoll() {}

bool hal::audioIn(AudioIn&) {
  return false;
}

uint32_t hal::audioLost() {
  return 0;
}

void hal::audioOn(bool) {}

uint32_t hal::audioRead(uint8_t*, uint32_t) {
  return 0;
}

// --- disk_s3.cpp
void board::diskBegin() {}

int hal::diskState() {
  return DISK_WAITING;
}

// --- computer_s3.cpp
void board::computerBegin() {}

bool board::computerOn() {
  return false;
}

uint32_t board::computerOut(const uint8_t*, uint32_t) {
  return 0;
}

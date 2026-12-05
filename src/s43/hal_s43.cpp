// hal.h on the ESP32-8048S043C: the SD card (SPI, at /sdcard for stdio), NVS for the settings, Wi-Fi, and HTTPS
// with ESP-IDF's certificate bundle. Made from src/s3/hal_s3.cpp: the same, less what needs the S3's own USB (the
// USB host, USB disk, recovery, USB MIDI for a computer): this board's USB-C is a CH340 serial port, so the log goes
// to it (and to the SD card)
#include <Arduino.h>
#include <Preferences.h>
#include <SD.h>
#include <SPI.h>
#include <WiFi.h>
#include <dirent.h>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <mbedtls/platform.h>
#include <mbedtls/sha256.h>
#include <sys/stat.h>

#include <algorithm>

#include "board.h"
#include "hal.h"

static bool sdOk, logToSd;
#define LOG_FILE "/sdcard/fm1buddy/log.txt"
#define LOG_PREV "/sdcard/fm1buddy/log-1.txt"  // the run before

// a crash, kept through the restart (RTC memory) and logged then: decode its addresses against the build's
// firmware.elf (xtensa-esp32s3-elf-addr2line -pfiaC -e .pio/build/cyd-s3/firmware.elf ADDR...)
#define CRASH_MAGIC 0x43524153
static RTC_NOINIT_ATTR struct {
  uint32_t magic;
  int core;
  char reason[48];
  uint32_t pc, n;
  uint32_t bt[24];
} crash;

static void onPanic(arduino_panic_info_t* info, void*) {
  crash.core = info->core;
  strlcpy(crash.reason, info->reason ? info->reason : "?", sizeof crash.reason);
  crash.pc = (uint32_t)info->pc;
  crash.n = info->backtrace_len < 24 ? info->backtrace_len : 24;
  for (uint32_t i = 0; i < crash.n; i++) {
    crash.bt[i] = info->backtrace[i];
  }
  crash.magic = CRASH_MAGIC;
}

static void logCrash() {
  if (crash.magic != CRASH_MAGIC || crash.n > 24) {
    crash.magic = 0;
    return;
  }
  crash.magic = 0;
  hal::log("crash: %s, core %d, pc %08X", crash.reason, crash.core, (unsigned)crash.pc);
  for (uint32_t i = 0; i < crash.n; i += 12) {
    char s[12 * 9 + 1];
    uint32_t k = 0;
    for (uint32_t j = i; j < crash.n && j < i + 12; j++) {
      k += snprintf(s + k, sizeof s - k, "%08X ", (unsigned)crash.bt[j]);
    }
    hal::log("crash: backtrace %s", s);
  }
}

// a new log for this run, the last one kept
static bool newLog() {
  remove(LOG_PREV);
  rename(LOG_FILE, LOG_PREV);
  FILE* f = fopen(LOG_FILE, "w");
  if (!f) {
    return false;
  }
  fclose(f);
  return true;
}
static volatile bool wifiUp, radio;

// lines from other tasks wait here for the main loop: only it writes them (to the SD card or the serial port)
#define LOG_Q 32
static char (*logQ)[160];
static uint32_t logW, logR;
static portMUX_TYPE logMux = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t mainTask;

static void writeLine(const char* line, uint32_t ms) {
  Serial.println(line);
  if (!logToSd) {
    return;
  }
  if (FILE* f = fopen(LOG_FILE, "a")) {
    fprintf(f, "%7.1f %s\n", ms / 1000.0, line);
    fclose(f);
  }
}

static void flushLog() {
  char line[160];
  for (;;) {
    portENTER_CRITICAL(&logMux);
    bool any = logR != logW;
    if (any) {
      memcpy(line, logQ[logR % LOG_Q], sizeof line);
      logR++;
    }
    portEXIT_CRITICAL(&logMux);
    if (!any) {
      return;
    }
    uint32_t ms;
    memcpy(&ms, line + sizeof line - 4, 4);  // when it was said, in its last 4 bytes
    writeLine(line, ms);
  }
}

void hal::psramFirst(bool on) {
  heap_caps_malloc_extmem_enable(on ? 0 : CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL);  // (as the Arduino core has it)
}

void hal::logRam(const char* what) {
  hal::log("ram: %s: %u KB internal free (biggest %u KB), %u KB PSRAM", what,
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
}

void hal::log(const char* fmt, ...) {
  char buf[160];
  va_list a;
  va_start(a, fmt);
  vsnprintf(buf, sizeof buf - 4, fmt, a);
  va_end(a);
  uint32_t ms = ::millis();
  if (!mainTask || xTaskGetCurrentTaskHandle() == mainTask) {
    if (logQ) {
      flushLog();
    }
    writeLine(buf, ms);
    return;
  }
  if (!logQ) {
    return;
  }
  memcpy(buf + sizeof buf - 4, &ms, 4);
  portENTER_CRITICAL(&logMux);
  if (logW - logR < LOG_Q) {
    memcpy(logQ[logW % LOG_Q], buf, sizeof buf);
    logW++;
  }
  portEXIT_CRITICAL(&logMux);
}

void board::begin() {
  mainTask = xTaskGetCurrentTaskHandle();
  set_arduino_panic_handler(onPanic, 0);
  logQ = (char (*)[160])heap_caps_malloc(LOG_Q * 160, MALLOC_CAP_SPIRAM);
  mbedtls_platform_set_calloc_free(
      [](size_t n, size_t size) {
        void* p = heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM);
        return p ? p : heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL);
      },
      free);
  SPI.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  sdOk = SD.begin(SD_CS, SPI, 20000000, "/sdcard", 8);
  WiFi.mode(WIFI_OFF);
  if (sdOk) {
    mkdir("/sdcard/fm1buddy", 0777);
    if (newLog()) {
      logToSd = true;
    }
  }
  hal::log("fm1buddy: ESP32-8048S043C, sd %s, Bluetooth MIDI only (no USB host), last reset: %d",
           sdOk ? "mounted" : "none", (int)esp_reset_reason());
  logCrash();
}

// no USB host on this board (its USB-C is a CH340): nothing to start
void board::usbBegin() {}

void board::loop() {
  flushLog();
}

void board::hostTestStart(const char*) {
  hal::log("usb: no USB host on this board");
}

const char* board::hostTestScript() {
  return "";
}

void board::printLog() {
  for (const char* p : {LOG_PREV, LOG_FILE}) {
    FILE* f = fopen(p, "r");
    if (!f) {
      continue;
    }
    Serial.printf("--- %s\n", p + 8);
    char line[200];
    while (fgets(line, sizeof line, f)) {
      Serial.print(line);
    }
    fclose(f);
  }
}

void board::printFile(const char* path) {
  std::string p = std::string("/sdcard/") + path;
  FILE* f = hal::sd() ? fopen(p.c_str(), "r") : 0;
  if (!f) {
    Serial.printf("no %s\n", path);
    return;
  }
  char line[200];
  while (fgets(line, sizeof line, f)) {
    Serial.print(line);
  }
  fclose(f);
}

void board::printDir(const char* path) {
  std::string p = std::string("/sdcard/") + path;
  DIR* d = hal::sd() ? opendir(p.c_str()) : 0;
  if (!d) {
    Serial.printf("no %s\n", path);
    return;
  }
  while (dirent* e = readdir(d)) {
    Serial.printf("%s%s\n", e->d_name, e->d_type == DT_DIR ? "/" : "");
  }
  closedir(d);
}

uint32_t hal::millis() {
  return ::millis();
}

const char* hal::sd() {
  return sdOk ? "/sdcard" : 0;
}

// the modes that need the S3's own USB: never on this board
bool hal::diskMode() {
  return false;
}

bool hal::recoveryMode() {
  return false;
}

void hal::recoveryModeSet(bool) {
  hal::log("usb: recovery needs a USB host: not on this board");
}

bool hal::computerMidi() {
  return false;
}

void hal::computerMidiSet(bool) {
  hal::log("usb: USB MIDI for a computer needs the S3's own USB: not on this board");
}

bool hal::onComputer() {
  return false;
}

void hal::diskModeSet(bool) {
  hal::log("usb: USB disk mode needs the S3's own USB: not on this board");
}

bool hal::sdSpace(uint64_t& total, uint64_t& used) {
  if (!sdOk) {
    return false;
  }
  total = SD.totalBytes();
  used = SD.usedBytes();
  return true;
}

bool hal::load(const char* key, void* p, size_t n) {
  Preferences prefs;
  prefs.begin("fm1buddy", false);
  bool ok = prefs.getBytesLength(key) == n && prefs.getBytes(key, p, n) == n;
  prefs.end();
  return ok;
}

void hal::save(const char* key, const void* p, size_t n) {
  Preferences prefs;
  prefs.begin("fm1buddy", false);
  prefs.putBytes(key, p, n);
  prefs.end();
}

void hal::backlight(uint8_t percent) {
  static bool attached;
  if (!attached) {
    ledcAttach(TFT_BL, 5000, 8);
    attached = true;
  }
  ledcWrite(TFT_BL, percent * 255 / 100);
}

// --------------------------------------------------------------------------------------------- Wi-Fi ---
bool hal::wifiScan(std::vector<Ap>& out) {
  board::blePause(true);  // both don't fit
  radio = true;
  WiFi.mode(WIFI_STA);
  int n = WiFi.scanNetworks();
  out.clear();
  for (int i = 0; i < n; i++) {
    String s = WiFi.SSID(i);
    if (!s.length()) {
      continue;  // hidden
    }
    auto a = std::find_if(out.begin(), out.end(), [&](const Ap& x) { return x.ssid == s.c_str(); });
    if (a == out.end()) {
      out.push_back({s.c_str(), (int)WiFi.RSSI(i), WiFi.encryptionType(i) == WIFI_AUTH_OPEN});
    } else if (WiFi.RSSI(i) > a->rssi) {
      a->rssi = WiFi.RSSI(i);
    }
  }
  WiFi.scanDelete();
  std::sort(out.begin(), out.end(), [](const Ap& a, const Ap& b) { return a.rssi > b.rssi; });
  return n >= 0;
}

bool hal::wifiJoin(const char* ssid, const char* pass, std::string& err) {
  hal::log("wifi: %u KB internal RAM free", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
  board::blePause(true);
  radio = true;
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, pass);
  for (uint32_t t = ::millis(); ::millis() - t < 15000; delay(50)) {
    wl_status_t s = WiFi.status();
    if (s == WL_CONNECTED) {
      wifiUp = true;
      return true;
    }
    if (s == WL_CONNECT_FAILED || s == WL_NO_SSID_AVAIL) {
      break;
    }
  }
  wl_status_t s = WiFi.status();
  err = std::string(s == WL_NO_SSID_AVAIL ? "Can't find " : "Can't join ") + ssid +
        (s == WL_NO_SSID_AVAIL ? "." : ": check the password.");
  wifiOff();
  return false;
}

void hal::wifiOff() {
  wifiUp = false;
  if (!radio) {
    return;
  }
  radio = false;
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  board::blePause(false);
}

bool hal::wifiOn() {
  return wifiUp;
}

// ---------------------------------------------------------------------------------------------- HTTPS ---
static esp_err_t onEvent(esp_http_client_event_t* e) {
  if (e->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(e->header_key, "ETag")) {
    *(std::string*)e->user_data = e->header_value;
  }
  return ESP_OK;
}

int hal::get(const char* url, const char* path, std::string* etag, void (*progress)(uint32_t, uint32_t),
             std::string& err) {
  std::string tag;
  esp_http_client_config_t c = {};
  c.url = url;
  c.event_handler = onEvent;
  c.user_data = &tag;
  c.crt_bundle_attach = esp_crt_bundle_attach;
  c.timeout_ms = 15000;
  c.buffer_size = 4096;
  c.user_agent = "fm1buddy";
  esp_http_client_handle_t h = esp_http_client_init(&c);
  if (etag && !etag->empty()) {
    esp_http_client_set_header(h, "If-None-Match", etag->c_str());
  }
  int status = -1;
  for (int hops = 0; hops < 5; hops++) {
    esp_err_t r = esp_http_client_open(h, 0);
    if (r != ESP_OK) {
      err = std::string("Can't reach it (") + esp_err_to_name(r) + ").";
      break;
    }
    int64_t len = esp_http_client_fetch_headers(h);
    status = esp_http_client_get_status_code(h);
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
      esp_http_client_set_redirection(h);
      esp_http_client_close(h);
      status = -1;
      continue;
    }
    if (status != 200) {
      break;
    }
    std::string part = std::string(path) + ".part";
    FILE* f = fopen(part.c_str(), "wb");
    if (!f) {
      err = "Can't write to the SD card.";
      status = -1;
      break;
    }
    static char* buf = (char*)heap_caps_malloc(4096, MALLOC_CAP_SPIRAM);
    uint32_t got = 0;
    bool ok = true;
    for (;;) {
      int n = esp_http_client_read(h, buf, 4096);
      if (n < 0) {
        err = "The download stopped part way.";
        ok = false;
        break;
      }
      if (n == 0) {
        if (!esp_http_client_is_complete_data_received(h)) {
          err = "The download stopped part way.";
          ok = false;
        }
        break;
      }
      if (fwrite(buf, 1, n, f) != (size_t)n) {
        err = "Can't write to the SD card (is it full?).";
        ok = false;
        break;
      }
      got += n;
      if (progress) {
        progress(got, len > 0 ? (uint32_t)len : 0);
      }
    }
    fclose(f);
    remove(path);
    if (!ok || rename(part.c_str(), path)) {
      if (ok) {
        err = "Can't rename it on the SD card.";
      }
      remove(part.c_str());
      status = -1;
    }
    break;
  }
  esp_http_client_close(h);
  esp_http_client_cleanup(h);
  if (status == 200 && etag) {
    *etag = tag;
  }
  return status;
}

static void toHex(const uint8_t sum[32], char hex[65]) {
  for (int i = 0; i < 32; i++) {
    sprintf(hex + i * 2, "%02x", sum[i]);
  }
}

bool hal::sha256(const uint8_t* p, size_t n, char hex[65]) {
  uint8_t sum[32];
  if (mbedtls_sha256(p, n, sum, 0)) {
    return false;
  }
  toHex(sum, hex);
  return true;
}

bool hal::sha256(const char* path, char hex[65]) {
  FILE* f = fopen(path, "rb");
  if (!f) {
    return false;
  }
  mbedtls_sha256_context ctx;
  mbedtls_sha256_init(&ctx);
  mbedtls_sha256_starts(&ctx, 0);
  static uint8_t* buf = (uint8_t*)heap_caps_malloc(4096, MALLOC_CAP_SPIRAM);
  for (size_t n; (n = fread(buf, 1, 4096, f));) {
    mbedtls_sha256_update(&ctx, buf, n);
  }
  fclose(f);
  uint8_t sum[32];
  mbedtls_sha256_finish(&ctx, sum);
  mbedtls_sha256_free(&ctx);
  toHex(sum, hex);
  return true;
}

// ----------------------------------------------------------------------------------------------- jobs ---
struct Spawn {
  void (*fn)(void*);
  void* arg;
};

static void trampoline(void* p) {
  Spawn s = *(Spawn*)p;
  delete (Spawn*)p;
  s.fn(s.arg);
  vTaskDelete(0);
}

void hal::spawn(void (*fn)(void*), void* arg, uint32_t stack, int priority) {
  xTaskCreatePinnedToCore(trampoline, "job", stack, new Spawn{fn, arg}, priority, 0, 0);
}

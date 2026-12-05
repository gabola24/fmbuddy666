// fm1buddy on the Sunton ESP32-8048S043C (4.3", 800x480): the ST7262 RGB panel (ESP-IDF's esp_lcd RGB driver, its
// frame buffer in PSRAM) and the GT911 touch panel for LVGL, and the app (src/app).
//
// The app is laid out for 320x240: LVGL draws that, and flush() writes each pixel as a 2x2 block, so the app fills
// 640x480 in the middle of the panel (80 px of black left and right). Touches are mapped back the same way.
#include <Arduino.h>
#include <Wire.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>
#include <lvgl.h>

#include "board.h"
#include "hal.h"
#include "midi.h"
#include "ui.h"

#define W 320  // the app's screen
#define H 240
#define PANEL_W 800
#define PANEL_H 480
#define SCALE 2
#define OFF_X ((PANEL_W - W * SCALE) / 2)  // 80
#define OFF_Y ((PANEL_H - H * SCALE) / 2)  // 0

// ------------------------------------------------------------------------------------------------ screen ---
static esp_lcd_panel_handle_t panel;
static uint16_t* big;  // one flush, made twice as big (PSRAM)

static void panelBegin() {
  esp_lcd_rgb_panel_config_t c = {};
  c.clk_src = LCD_CLK_SRC_DEFAULT;
  c.timings.pclk_hz = 12500000;  // (raise to 14-16 MHz if it's steady; lower if the picture drifts with Wi-Fi on)
  c.timings.h_res = PANEL_W;
  c.timings.v_res = PANEL_H;
  c.timings.hsync_pulse_width = 4;
  c.timings.hsync_back_porch = 8;
  c.timings.hsync_front_porch = 8;
  c.timings.vsync_pulse_width = 4;
  c.timings.vsync_back_porch = 8;
  c.timings.vsync_front_porch = 8;
  c.timings.flags.pclk_active_neg = 1;
  c.data_width = 16;
  c.num_fbs = 1;
  c.hsync_gpio_num = 39;
  c.vsync_gpio_num = 41;
  c.de_gpio_num = 40;
  c.pclk_gpio_num = 42;
  c.disp_gpio_num = -1;
  // data lines 0-4 blue, 5-10 green, 11-15 red
  const int data[16] = {8, 3, 46, 9, 1, 5, 6, 7, 15, 16, 4, 45, 48, 47, 21, 14};
  for (int i = 0; i < 16; i++) {
    c.data_gpio_nums[i] = data[i];
  }
  c.flags.fb_in_psram = 1;
  ESP_ERROR_CHECK(esp_lcd_new_rgb_panel(&c, &panel));
  ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
  ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
  // black all over (the bands left and right stay that way)
  uint16_t* row = (uint16_t*)heap_caps_calloc(PANEL_W, 2, MALLOC_CAP_SPIRAM);
  for (int y = 0; y < PANEL_H; y++) {
    esp_lcd_panel_draw_bitmap(panel, 0, y, PANEL_W, y + 1, row);
  }
  free(row);
}

static void flush(lv_display_t* d, const lv_area_t* a, uint8_t* px) {
  const int w = lv_area_get_width(a), h = lv_area_get_height(a);
  const uint16_t* src = (const uint16_t*)px;
  const int bw = w * SCALE;
  for (int y = 0; y < h; y++) {
    uint16_t* r0 = big + (y * SCALE) * bw;
    for (int x = 0; x < w; x++) {
      uint16_t c = src[y * w + x];
      r0[x * 2] = c;
      r0[x * 2 + 1] = c;
    }
    memcpy(r0 + bw, r0, bw * 2);  // the second row of the pair
  }
  int x1 = OFF_X + a->x1 * SCALE, y1 = OFF_Y + a->y1 * SCALE;
  esp_lcd_panel_draw_bitmap(panel, x1, y1, x1 + bw, y1 + h * SCALE, big);  // (copies into the frame buffer)
  lv_display_flush_ready(d);
}

// ------------------------------------------------------------------------------------------------- touch ---
// GT911: status at 0x814E (bit 7: ready, low 4 bits: how many points), points from 0x814F, 8 bytes each (id, x lo,
// x hi, y lo, y hi, size lo, size hi, -); the status is cleared by writing 0 to it. Its resolution (what it reports
// x and y in) at 0x8048. Its address is 0x5D or 0x14, as it came up
static uint8_t gt = 0;
static uint16_t gtW = PANEL_W, gtH = PANEL_H;

static bool gtRead(uint16_t reg, uint8_t* buf, uint8_t n) {
  Wire.beginTransmission(gt);
  Wire.write(reg >> 8);
  Wire.write(reg & 0xFF);
  if (Wire.endTransmission(false) || Wire.requestFrom(gt, n) != n) {
    return false;
  }
  for (int i = 0; i < n; i++) {
    buf[i] = Wire.read();
  }
  return true;
}

static void gtWrite(uint16_t reg, uint8_t v) {
  Wire.beginTransmission(gt);
  Wire.write(reg >> 8);
  Wire.write(reg & 0xFF);
  Wire.write(v);
  Wire.endTransmission();
}

static void touchBegin() {
  Wire.begin(TOUCH_SDA, TOUCH_SCL, 400000);
  for (uint8_t addr : {0x5D, 0x14}) {
    Wire.beginTransmission(addr);
    if (!Wire.endTransmission()) {
      gt = addr;
      break;
    }
  }
  if (!gt) {
    hal::log("touch: no GT911 found (0x5D, 0x14)");
    return;
  }
  uint8_t r[4];
  if (gtRead(0x8048, r, 4)) {
    uint16_t w = r[0] | r[1] << 8, h = r[2] | r[3] << 8;
    if (w && h && w < 4096 && h < 4096) {
      gtW = w;
      gtH = h;
    }
  }
  hal::log("touch: GT911 at 0x%02X, %ux%u", gt, gtW, gtH);
}

// a tap from the serial console, until then; or a drag, from (tapX, tapY) to (toX, toY) over 300 ms from dragAt
static int16_t tapX, tapY, toX, toY;
static uint32_t tapUntil, dragAt;

static hal::TouchCal cal;
static bool calOn;

void hal::touchCal(const TouchCal* c) {
  calOn = c;
  if (c) {
    cal = *c;
  }
}

static int stretch(int v, int lo, int hi, int size) {
  return TOUCH_CAL_IN + (v - lo) * (size - 1 - 2 * TOUCH_CAL_IN) / (hi - lo);
}

static hal::Finger seen[2];
static int nSeen;
static uint32_t seenAt;

static void readFingers() {
  if (millis() == seenAt) {
    return;
  }
  seenAt = millis();
  if (tapUntil && (int32_t)(tapUntil - millis()) > 0) {
    seen[0] = {tapX, tapY, 0, 32, 2};
    nSeen = 1;
    return;
  }
  if (!gt) {
    nSeen = 0;
    return;
  }
  uint8_t st;
  if (!gtRead(0x814E, &st, 1) || !(st & 0x80)) {
    return;  // nothing new: the fingers stay as they were
  }
  int n = st & 0x0F;
  uint8_t p[16];
  nSeen = 0;
  if (n && gtRead(0x814F, p, n >= 2 ? 16 : 8)) {
    for (int i = 0; i < n && i < 2; i++) {
      const uint8_t* q = p + i * 8;
      int px = (q[1] | q[2] << 8) * PANEL_W / gtW, py = (q[3] | q[4] << 8) * PANEL_H / gtH;
      int x = (px - OFF_X) / SCALE, y = (py - OFF_Y) / SCALE;  // onto the app's 320x240
      if (calOn && cal.x1 != cal.x0 && cal.y1 != cal.y0) {
        x = stretch(x, cal.x0, cal.x1, W);
        y = stretch(y, cal.y0, cal.y1, H);
      }
      uint16_t size = q[5] | q[6] << 8;
      hal::Finger& f = seen[nSeen++];
      f.x = (int16_t)constrain(x, 0, W - 1);
      f.y = (int16_t)constrain(y, 0, H - 1);
      f.id = q[0];
      f.weight = size > 255 ? 255 : size;
      f.area = 0;
    }
  }
  gtWrite(0x814E, 0);
}

int hal::fingers(Finger* out, int max) {
  readFingers();
  int n = nSeen < max ? nSeen : max;
  for (int i = 0; i < n; i++) {
    out[i] = seen[i];
  }
  return n;
}

static void readTouch(lv_indev_t*, lv_indev_data_t* data) {
  static int16_t lx, ly;
  if (tapUntil && (int32_t)(tapUntil - millis()) > 0) {
    uint32_t k = dragAt ? millis() - dragAt : 0;
    k = k > 300 ? 300 : k;
    data->point.x = (int16_t)(tapX + (toX - tapX) * (int32_t)k / 300);
    data->point.y = (int16_t)(tapY + (toY - tapY) * (int32_t)k / 300);
    data->state = LV_INDEV_STATE_PRESSED;
    return;
  }
  tapUntil = 0;
  readFingers();
  data->state = nSeen ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
  if (nSeen) {
    lx = seen[0].x;
    ly = seen[0].y;
  }
  data->point.x = lx;
  data->point.y = ly;
}

static uint32_t tick() {
  return millis();
}

void setup() {
  Serial.begin(115200);
  board::begin();

  hal::log("boot: screen");
  panelBegin();
  touchBegin();

  hal::log("boot: lvgl");
  lv_init();
  lv_tick_set_cb(tick);
  lv_log_register_print_cb([](lv_log_level_t, const char* s) { hal::log("%s", s); });
  lv_display_t* disp = lv_display_create(W, H);
  const size_t n = W * 40 * 2;
  void* a = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  void* b = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  big = (uint16_t*)heap_caps_malloc(n * SCALE * SCALE, MALLOC_CAP_SPIRAM);
  lv_display_set_buffers(disp, a, b, n, LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_flush_cb(disp, flush);
  lv_indev_t* in = lv_indev_create();
  lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(in, readTouch);

  hal::log("boot: app");
  ui::begin();
  board::usbBegin();
  hal::log("fm1buddy (ESP32-8048S043C): up, %u KB internal RAM free, %u KB PSRAM free",
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024), (unsigned)(ESP.getFreePsram() / 1024));
}

// the serial console (over the CH340: it's always there on this board): "shot", "tap x y", "drag x1 y1 x2 y2",
// "log", "cat path", "ls path", "crash" as on the CYD-S3 (coordinates in the app's 320x240)
static void console() {
  static char line[160];
  static uint8_t n;
  while (Serial.available() > 0) {
    char c = Serial.read();
    if (c != '\n' && c != '\r') {
      if (n < sizeof line - 1) {
        line[n++] = c;
      }
      continue;
    }
    line[n] = 0;
    n = 0;
    int x, y, x2, y2;
    if (!strcmp(line, "log")) {
      board::printLog();
    } else if (!strncmp(line, "cat ", 4)) {
      board::printFile(line + 4);
    } else if (!strcmp(line, "ls") || !strncmp(line, "ls ", 3)) {
      board::printDir(line[2] ? line + 3 : "");
    } else if (!strcmp(line, "crash")) {
      abort();
    } else if (!strcmp(line, "shot")) {
      lv_draw_buf_t* d = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
      if (d) {
        Serial.printf("SHOT %d %d\n", W, H);
        for (int r = 0; r < H; r++) {
          Serial.write(d->data + r * d->header.stride, W * 2);
        }
        Serial.flush();
        lv_draw_buf_destroy(d);
      } else {
        Serial.println("NOSHOT");
      }
    } else if (sscanf(line, "drag %d %d %d %d", &x, &y, &x2, &y2) == 4) {
      tapX = x, tapY = y, toX = x2, toY = y2;
      dragAt = millis();
      tapUntil = dragAt + 400;
    } else if (sscanf(line, "tap %d %d", &x, &y) == 2) {
      tapX = x;
      tapY = y;
      dragAt = 0;
      tapUntil = millis() + 80;
    }
  }
}

void loop() {
  console();
  board::loop();
  board::bleLoop();
  uint32_t wait = lv_timer_handler();
  delay(wait > 5 ? 5 : wait);
}

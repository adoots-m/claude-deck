// deck.cpp - Claude Deck firmware v0.5: setup/loop, LVGL glue, USB, helper protocol, saved settings
#include <Arduino.h>
#include <lvgl.h>
#include <Preferences.h>
#include "USB.h"
#include "esp_heap_caps.h"
#include "ArduinoJson.h"
#include "board.h"
#include "keys.h"
#include "ui.h"
#include "panels_default.h"

#define DECK_VERSION "v0.5"
const char *const DECK_FW = DECK_VERSION;

// ============================================================ settings in flash (NVS)
static Preferences prefs;

static ui::DeckSettings loadSettings() {
  ui::DeckSettings s;
  if (prefs.begin("deck", true)) {          // read-only open; fails harmlessly on first boot
    s.brightness = prefs.getInt("bright", 100);
    s.idleSec = prefs.getInt("idle", -1);
    prefs.getString("hidden", s.hidden, sizeof s.hidden);
    prefs.end();
  }
  if (s.brightness < 10 || s.brightness > 100) s.brightness = 100;
  return s;
}

void storeSettings(const ui::DeckSettings &s) {
  if (!prefs.begin("deck", false)) return;
  prefs.putInt("bright", s.brightness);
  prefs.putInt("idle", s.idleSec);
  prefs.putString("hidden", s.hidden);
  prefs.end();
}

// ArduinoJson: keep big documents in PSRAM
struct PsramAllocator : ArduinoJson::Allocator {
  void *allocate(size_t n) override { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }
  void deallocate(void *p) override { heap_caps_free(p); }
  void *reallocate(void *p, size_t n) override { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM); }
};
static PsramAllocator psram;
static JsonDocument g_config(&psram);

// ============================================================ helper link (USB serial, one JSON per line)
void sendToHelper(JsonDocument &msg) {
  if (!Serial) return;  // nobody listening
  serializeJson(msg, Serial);
  Serial.write('\n');
}

static void sendHello() {
  JsonDocument m;
  m["t"] = "hello"; m["fw"] = DECK_VERSION;
  sendToHelper(m);
}

static void handleLine(char *line) {
  if (strcmp(line, "PING") == 0) {            // v0.2 helper / Serial Monitor check
    Serial.println("PONG " DECK_VERSION);
    return;
  }
  if (line[0] != '{') return;
  JsonDocument msg(&psram);
  if (deserializeJson(msg, line)) { ui::toast("Bad message from helper"); return; }
  ui::helperSeen();
  const char *t = msg["t"] | "";
  if (!strcmp(t, "config")) {
    if (!msg["data"]["decks"].is<JsonArray>()) { ui::toast("Helper config has no decks"); return; }
    g_config.set(msg["data"]);
    ui::reloadConfig();
    ui::toast("Panels updated from PC");
  } else if (!strcmp(t, "show")) {
    ui::showDeck(msg["deck"] | "");
  } else if (!strcmp(t, "time")) {
    ui::setClock(msg["hm"] | "");
  } else if (!strcmp(t, "running")) {
    ui::setRunning(msg["ids"].as<JsonArrayConst>());
  } else if (!strcmp(t, "toast")) {
    ui::toast(msg["text"] | "");
  } else if (!strcmp(t, "media")) {
    ui::setMedia(msg.as<JsonObjectConst>());
  } else if (!strcmp(t, "art")) {
    ui::artChunk(msg.as<JsonObjectConst>());
  } else if (!strcmp(t, "claude")) {
    ui::setClaudeState(msg["state"] | "");
  } else if (!strcmp(t, "ask")) {
    ui::showAsk(msg.as<JsonObjectConst>());
  } else if (!strcmp(t, "ask_close")) {
    ui::closeAsk(msg["id"] | -1);
  } else if (!strcmp(t, "call")) {
    ui::showCall(msg.as<JsonObjectConst>());
  } else if (!strcmp(t, "call_end")) {
    ui::endCall(msg["id"] | -1);
  } else if (!strcmp(t, "info")) {
    ui::setHelperVersion(msg["helper"] | "");
  } else if (!strcmp(t, "hello")) {
    sendHello();
  }
}

static void pollSerial() {
  static char *buf = nullptr;
  static size_t len = 0;
  const size_t CAP = 48 * 1024;  // panels.json can be ~20 KB
  if (!buf) buf = (char *)heap_caps_malloc(CAP, MALLOC_CAP_SPIRAM);
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r') continue;
    if (c != '\n') {
      if (len < CAP - 1) buf[len++] = c;
      continue;
    }
    buf[len] = 0;
    if (len) handleLine(buf);
    len = 0;
  }
}

// ============================================================ LVGL glue
static void flushCb(lv_disp_drv_t *drv, const lv_area_t *a, lv_color_t *px) {
  esp_lcd_panel_draw_bitmap(board::panel(), a->x1, a->y1, a->x2 + 1, a->y2 + 1, px);
  lv_disp_flush_ready(drv);
}

static void touchCb(lv_indev_drv_t *, lv_indev_data_t *data) {
  uint16_t x, y;
  bool down = board::readTouch(x, y);
  data->state = down ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL;
  data->point.x = x;
  data->point.y = y;
}

static bool lvglBegin() {
  lv_init();
  const size_t lines = 40;
  const size_t bytes = board::LCD_W * lines * sizeof(lv_color_t);
  void *b1 = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
  void *b2 = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
  if (!b1 || !b2) {
    if (b1) heap_caps_free(b1);
    if (b2) heap_caps_free(b2);
    b1 = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
    b2 = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
    if (!b1 || !b2) return false;
  }
  static lv_disp_draw_buf_t drawBuf;
  lv_disp_draw_buf_init(&drawBuf, b1, b2, board::LCD_W * lines);
  static lv_disp_drv_t disp;
  lv_disp_drv_init(&disp);
  disp.hor_res = board::LCD_W;
  disp.ver_res = board::LCD_H;
  disp.flush_cb = flushCb;
  disp.draw_buf = &drawBuf;
  lv_disp_drv_register(&disp);
  static lv_indev_drv_t indev;
  lv_indev_drv_init(&indev);
  indev.type = LV_INDEV_TYPE_POINTER;
  indev.read_cb = touchCb;
  lv_indev_drv_register(&indev);
  return true;
}

// ============================================================ setup / loop
void setup() {
  keys::begin();
  USB.begin();
  Serial.setRxBufferSize(16384);  // default is 256 bytes: a panels.json push would overflow it
  Serial.begin(115200);

  bool hwOk = board::begin();
  if (!lvglBegin()) {
    while (true) { Serial.println("LVGL buffer allocation failed"); delay(1000); }
  }
  if (deserializeJson(g_config, PANELS_DEFAULT)) {
    g_config.clear();
    g_config["decks"].to<JsonArray>();
  }
  ui::begin(&g_config, loadSettings());
  if (!hwOk || strcmp(board::lastError(), "ok") != 0) ui::toast(board::lastError());
  lv_refr_now(nullptr);
  board::setBacklight(true);
  sendHello();
}

void loop() {
  static bool wasMounted = false;
  bool mounted = (bool)USB;
  ui::setUsb(mounted);
  if (mounted && !wasMounted) sendHello();  // tell a running helper we (re)appeared
  wasMounted = mounted;
  pollSerial();
  ui::tick();
  lv_timer_handler();
  delay(5);
}

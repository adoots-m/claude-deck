// ui.cpp - builds every screen from the deck config (panels.json)
#include "ui.h"
#include <lvgl.h>
#include "assets.h"
#include "icons_map.h"
#include "keys.h"
#include "board.h"
#include "mbedtls/base64.h"
#include <ctype.h>

namespace ui {

// ------------------------------------------------------------------ layout constants (match the mockups)
constexpr int W = board::LCD_W, H = board::LCD_H;
constexpr int BAR = 52;
constexpr int GX = 12, GY = 64, GW = 185, GH = 126, GAP = 12;

// ------------------------------------------------------------------ state
static JsonDocument *s_cfg = nullptr;
static int s_deck = 0;            // index into decks[]
static bool s_home = false;       // Home screen showing
static bool s_idle = false;       // idle (logo) screen showing
static uint32_t s_idleMs = 30000;
static char s_clock[8] = "";
static bool s_usb = false;
static uint32_t s_helperSeenAt = 0;
static bool s_helperWas = false;
static uint32_t s_lastGesture = 0;
static bool s_gestureLatch = false;  // one deck change per swipe, until the finger lifts
static JsonDocument s_running;    // array of deck ids with a running app
static DeckSettings s_set;        // brightness / idle / hidden decks (saved on the deck)
static bool s_settings = false;   // Settings screen showing
static char s_helperVer[16] = "";
static lv_obj_t *s_dim = nullptr; // black veil on the system layer = software brightness

static lv_obj_t *s_lblClock = nullptr, *s_lblUsb = nullptr;
static bool s_dirty = false;

// Claude status chip (Claude deck status bar)
static char s_claudeState[12] = "";
static lv_obj_t *s_chip = nullptr, *s_chipDot = nullptr, *s_chipText = nullptr;

// Spotify / media state (kept across screen rebuilds)
struct Media {
  char title[96] = "Nothing playing", artist[96] = "", album[96] = "";
  int pos = 0, dur = 0, repeat = 0;
  bool playing = false, shuffle = false, has = false;
  uint32_t at = 0;  // millis() when pos was received
} s_media;
static lv_obj_t *s_mTitle = nullptr, *s_mArtist = nullptr, *s_mAlbum = nullptr, *s_mBar = nullptr,
                *s_mPos = nullptr, *s_mDur = nullptr, *s_mPlayIcon = nullptr, *s_mShuffle = nullptr,
                *s_mRepeat = nullptr, *s_mArt = nullptr, *s_mArtIcon = nullptr;
static uint8_t *s_artBuf = nullptr;      // finished picture shown on screen
static uint8_t *s_artNext = nullptr;     // picture being received
static int s_artNextId = -1, s_artGot = 0, s_artW = 0, s_artH = 0;
static lv_img_dsc_t s_artDsc;
static bool s_artValid = false;

// Claude question / approval overlay
static lv_obj_t *s_ask = nullptr, *s_askBar = nullptr;
static int s_askId = -1;
static uint32_t s_askUntil = 0;
static bool s_askCloseReq = false;
static bool s_askIsNotice = false;
static void updateMediaWidgets();
static void fmtTime(char *out, size_t n, int sec);
// Never rebuild inside an LVGL event (that deletes the object being touched):
// mark the screen dirty and tick() rebuilds it right after.
static void requestRebuild() { s_dirty = true; }
static void buildNow();
static lv_obj_t *s_toast = nullptr;
static lv_timer_t *s_toastTimer = nullptr;

// ------------------------------------------------------------------ small helpers
static JsonArrayConst decks() { return (*s_cfg)["decks"].as<JsonArrayConst>(); }
static int deckCount() { return decks().size(); }
static JsonObjectConst deck(int i) { return decks()[i].as<JsonObjectConst>(); }

static int deckIndex(const char *id) {
  int i = 0;
  for (JsonObjectConst d : decks()) {
    if (strcmp(d["id"] | "", id) == 0) return i;
    i++;
  }
  return -1;
}

static lv_color_t hexColor(const char *s, uint32_t fallback) {
  if (!s || s[0] != '#' || strlen(s) < 7) return lv_color_hex(fallback);
  return lv_color_hex(strtoul(s + 1, nullptr, 16));
}

struct Theme {
  lv_color_t bg, bar, bartext, surface, text, muted, accent, danger, confirm;
  const FontFamily *font;
};

static const FontFamily *fontFamily(const char *name) {
  for (int i = 0; i < FONT_FAMILY_COUNT; i++)
    if (name && strcmp(FONT_FAMILIES[i].name, name) == 0) return &FONT_FAMILIES[i];
  for (int i = 0; i < FONT_FAMILY_COUNT; i++)
    if (strcmp(FONT_FAMILIES[i].name, "inter") == 0) return &FONT_FAMILIES[i];
  return &FONT_FAMILIES[0];
}

static Theme themeOf(JsonObjectConst d) {
  JsonObjectConst t = d["theme"];
  Theme th;
  th.bg = hexColor(t["bg"], 0x15171C);
  th.bar = hexColor(t["bar"], 0x0D0E12);
  th.surface = hexColor(t["surface"], 0x232630);
  th.text = hexColor(t["text"], 0xF2F2F2);
  th.muted = hexColor(t["muted"], 0x8A8F9C);
  th.accent = hexColor(t["accent"], 0xD97757);
  th.danger = hexColor(t["danger"], 0xC0392B);
  th.confirm = hexColor(t["confirm"], 0x1E8E3E);
  th.bartext = t["bartext"].is<const char *>() ? hexColor(t["bartext"], 0xFFFFFF) : th.text;
  th.font = fontFamily(d["font"] | "inter");
  return th;
}

static Theme homeTheme() {
  Theme th;
  th.bg = lv_color_hex(0x15171C); th.bar = lv_color_hex(0x0D0E12); th.surface = lv_color_hex(0x232630);
  th.text = lv_color_hex(0xF2F2F2); th.muted = lv_color_hex(0x8A8F9C); th.accent = lv_color_hex(0xD97757);
  th.danger = lv_color_hex(0xC0392B); th.confirm = lv_color_hex(0x1E8E3E); th.bartext = th.text;
  th.font = fontFamily("inter");
  return th;
}

// Dark text on light buttons, white text on dark ones
static lv_color_t textOn(lv_color_t bg) {
  uint32_t c = lv_color_to32(bg);
  int r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
  return (r * 299 + g * 587 + b * 114) / 1000 > 160 ? lv_color_hex(0x111111) : lv_color_white();
}

static const char *iconGlyph(const char *name) {
  if (!name) return "";
  for (int i = 0; i < ICON_COUNT; i++)
    if (strcmp(ICON_MAP[i].name, name) == 0) return ICON_MAP[i].glyph;
  return "";
}

static const LogoEntry *logoOf(const char *id) {
  for (int i = 0; i < LOGO_COUNT; i++)
    if (strcmp(LOGOS[i].id, id) == 0) return &LOGOS[i];
  return nullptr;
}

static bool isRunning(const char *id) {
  for (JsonVariantConst v : s_running.as<JsonArrayConst>())
    if (strcmp(v | "", id) == 0) return true;
  return false;
}

// ---- settings helpers
static bool isHidden(const char *id) {
  if (!id || !*id) return false;
  size_t n = strlen(id);
  for (const char *p = s_set.hidden; (p = strstr(p, id)) != nullptr; p += n) {
    bool startOk = (p == s_set.hidden || p[-1] == ',');
    bool endOk = (p[n] == 0 || p[n] == ',');
    if (startOk && endOk) return true;
  }
  return false;
}

static void setHidden(const char *id, bool hide) {
  char out[sizeof s_set.hidden] = "";
  // rebuild the list without this id
  char tmp[sizeof s_set.hidden];
  strlcpy(tmp, s_set.hidden, sizeof tmp);
  for (char *tok = strtok(tmp, ","); tok; tok = strtok(nullptr, ",")) {
    if (!strcmp(tok, id)) continue;
    if (out[0]) strlcat(out, ",", sizeof out);
    strlcat(out, tok, sizeof out);
  }
  if (hide) {
    if (out[0]) strlcat(out, ",", sizeof out);
    strlcat(out, id, sizeof out);
  }
  strlcpy(s_set.hidden, out, sizeof s_set.hidden);
}

static uint32_t idleMsNow() {   // 0 = never go idle
  int sec = s_set.idleSec >= 0 ? s_set.idleSec : (int)((*s_cfg)["idle_seconds"] | 30);
  return sec <= 0 ? 0 : (uint32_t)sec * 1000;
}

static void applyBrightness() {
  if (!s_dim) {
    s_dim = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(s_dim);
    lv_obj_set_size(s_dim, W, H);
    lv_obj_set_style_bg_color(s_dim, lv_color_black(), 0);
    lv_obj_clear_flag(s_dim, LV_OBJ_FLAG_CLICKABLE);   // taps go through to the screen
  }
  int b = s_set.brightness;
  if (b < 10) b = 10;
  if (b > 100) b = 100;
  // 100 % -> no veil, 10 % -> 85 % black. The backlight itself is on/off only on this board.
  lv_obj_set_style_bg_opa(s_dim, (lv_opa_t)((100 - b) * 217 / 90), 0);
  if (b >= 100) lv_obj_add_flag(s_dim, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_clear_flag(s_dim, LV_OBJ_FLAG_HIDDEN);
}

static lv_obj_t *label(lv_obj_t *parent, const char *txt, const lv_font_t *f, lv_color_t c) {
  lv_obj_t *l = lv_label_create(parent);
  lv_label_set_text(l, txt);
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_set_style_text_color(l, c, 0);
  return l;
}

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t fill, int radius) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_color(o, fill, 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(o, radius, 0);
  lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);  // decoration only; tapBox() makes it tappable
  return o;
}

// A tappable box with a pressed effect
static lv_obj_t *tapBox(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t fill, int radius) {
  lv_obj_t *o = box(parent, x, y, w, h, fill, radius);
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(o, lv_color_lighten(fill, LV_OPA_20), LV_STATE_PRESSED);
  lv_obj_set_style_transform_width(o, -3, LV_STATE_PRESSED);
  lv_obj_set_style_transform_height(o, -3, LV_STATE_PRESSED);
  return o;
}

// ------------------------------------------------------------------ toast
static void hideToast(lv_timer_t *t) {
  if (s_toast) lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
  lv_timer_del(t);
  s_toastTimer = nullptr;
}

void toast(const char *msg) {
  if (!s_toast) {
    s_toast = lv_label_create(lv_layer_top());
    lv_obj_set_style_bg_color(s_toast, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_toast, LV_OPA_80, 0);
    lv_obj_set_style_text_color(s_toast, lv_color_white(), 0);
    lv_obj_set_style_text_font(s_toast, &font_inter_18, 0);
    lv_obj_set_style_pad_hor(s_toast, 18, 0);
    lv_obj_set_style_pad_ver(s_toast, 10, 0);
    lv_obj_set_style_radius(s_toast, 20, 0);
    lv_obj_align(s_toast, LV_ALIGN_BOTTOM_MID, 0, -16);
  }
  lv_label_set_text(s_toast, msg);
  lv_obj_clear_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
  lv_obj_align(s_toast, LV_ALIGN_BOTTOM_MID, 0, -16);
  if (s_toastTimer) lv_timer_reset(s_toastTimer);
  else s_toastTimer = lv_timer_create(hideToast, 1800, nullptr);
}

// ------------------------------------------------------------------ actions
static void runButton(int deckIdx, int btnIdx) {
  JsonObjectConst d = deck(deckIdx);
  JsonObjectConst b = d["buttons"][btnIdx];
  bool sent = false;
  if (!s_usb) { toast("Not connected to a PC"); return; }
  if (b["keys"].is<const char *>())       sent = keys::sendCombo(b["keys"]);
  else if (b["text"].is<const char *>())  { keys::typeText(b["text"]); sent = true; }
  else if (b["media"].is<const char *>()) sent = keys::sendMedia(b["media"]);
  else if (!b["helper"].isNull()) {
    if (!helperConnected()) { toast("Needs the PC helper running"); return; }
    JsonDocument m;
    m["t"] = "act"; m["deck"] = d["id"]; m["btn"] = btnIdx;
    sendToHelper(m);
    sent = true;
  }
  JsonDocument log;
  log["t"] = "btn"; log["deck"] = d["id"]; log["label"] = b["label"];
  sendToHelper(log);
  if (!sent) toast("Button has no action");
}

static void onDeckButton(lv_event_t *e) {
  uintptr_t v = (uintptr_t)lv_event_get_user_data(e);
  runButton(v >> 8, v & 0xFF);
}

static void sendMediaCmd(const char *cmd) {
  JsonDocument m;
  m["t"] = "media"; m["cmd"] = cmd;
  sendToHelper(m);
}

static void onMediaButton(lv_event_t *e) {
  const char *what = (const char *)lv_event_get_user_data(e);
  if (!s_usb) { toast("Not connected to a PC"); return; }
  if (!strcmp(what, "shuffle") || !strcmp(what, "repeat")) {
    if (!helperConnected()) { toast("Needs the PC helper running"); return; }
    sendMediaCmd(what);
  } else {
    keys::sendMedia(what);
  }
}

// ------------------------------------------------------------------ status bar
static void onHomeTap(lv_event_t *) { goHome(); }

static void chipStyle() {
  if (!s_chip) return;
  const char *st = s_claudeState;
  uint32_t col = 0x888888; const char *txt = "No session";
  if (!strcmp(st, "ready"))         { col = 0x3F8F5B; txt = "Ready"; }
  else if (!strcmp(st, "working"))  { col = 0xE0A030; txt = "Working"; }
  else if (!strcmp(st, "waiting"))  { col = 0xD97757; txt = "Needs you"; }
  else if (!strcmp(st, "approval")) { col = 0xE0423B; txt = "Approval"; }
  lv_obj_set_style_bg_color(s_chipDot, lv_color_hex(col), 0);
  lv_label_set_text(s_chipText, txt);
}

static void statusBar(lv_obj_t *scr, const Theme &th, const char *title, bool claudeChip = false) {
  lv_obj_t *bar = box(scr, 0, 0, W, BAR, th.bar, 0);
  // home button (big touch target)
  lv_obj_t *hb = lv_obj_create(bar);
  lv_obj_remove_style_all(hb);
  lv_obj_set_size(hb, 56, BAR);
  lv_obj_add_flag(hb, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(hb, onHomeTap, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *hi = label(hb, iconGlyph("layout-grid"), &icon_24, th.bartext);
  lv_obj_set_style_text_opa(hi, LV_OPA_80, 0);
  lv_obj_align(hi, LV_ALIGN_LEFT_MID, 18, 0);
  if (title && *title) {
    lv_obj_t *t = label(bar, title, th.font->f20, th.bartext);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 56, 0);
  }
  if (claudeChip) {
    s_chip = box(bar, 452, 13, 124, 26, th.surface, 13);
    s_chipDot = box(s_chip, 13, 8, 10, 10, lv_color_hex(0x888888), 5);
    s_chipText = label(s_chip, "", th.font->f14, th.text);
    lv_obj_align(s_chipText, LV_ALIGN_LEFT_MID, 30, 0);
    chipStyle();
  }
  s_lblUsb = label(bar, iconGlyph("usb"), &icon_24, s_usb ? lv_color_hex(0x2ECC71) : th.muted);
  lv_obj_align(s_lblUsb, LV_ALIGN_RIGHT_MID, -76, 0);
  s_lblClock = label(bar, s_clock, th.font->f18, th.bartext);
  lv_obj_set_style_text_opa(s_lblClock, LV_OPA_80, 0);
  lv_obj_align(s_lblClock, LV_ALIGN_RIGHT_MID, -16, 0);
}

// ------------------------------------------------------------------ templates
static void buildGrid(lv_obj_t *scr, int di) {
  JsonObjectConst d = deck(di);
  Theme th = themeOf(d);
  statusBar(scr, th, d["name"] | "", strcmp(d["id"] | "", "claude") == 0);
  bool labels = d["labels"] | true, hints = d["hints"] | true;
  bool used[3][4] = {};
  int bi = 0;
  for (JsonObjectConst b : d["buttons"].as<JsonArrayConst>()) {
    int cs = b["span"][0] | 1, rs = b["span"][1] | 1;
    // first free spot (row-major) where the span fits
    int pr = -1, pc = -1;
    for (int r = 0; r + rs <= 3 && pr < 0; r++)
      for (int c = 0; c + cs <= 4 && pr < 0; c++) {
        bool ok = true;
        for (int rr = r; rr < r + rs; rr++)
          for (int cc = c; cc < c + cs; cc++) ok &= !used[rr][cc];
        if (ok) { pr = r; pc = c; }
      }
    if (pr < 0) break;  // grid full
    for (int rr = pr; rr < pr + rs; rr++)
      for (int cc = pc; cc < pc + cs; cc++) used[rr][cc] = true;

    int x = GX + pc * (GW + GAP), y = GY + pr * (GH + GAP);
    int w = cs * GW + (cs - 1) * GAP, h = rs * GH + (rs - 1) * GAP;
    const char *style = b["style"] | "normal";
    lv_color_t fill = th.surface, fg = th.text, hintc = th.muted;
    if (!strcmp(style, "accent"))  { fill = th.accent;  fg = textOn(fill); hintc = fg; }
    if (!strcmp(style, "danger"))  { fill = th.danger;  fg = lv_color_white(); hintc = fg; }
    if (!strcmp(style, "confirm")) { fill = th.confirm; fg = textOn(fill); hintc = fg; }
    if (!strcmp(style, "outline")) { fg = th.accent; }

    bool big = (cs >= 2 && rs >= 2);
    lv_obj_t *btn = tapBox(scr, x, y, w, h, fill, big ? 20 : 16);
    if (!strcmp(style, "outline")) {
      lv_obj_set_style_border_color(btn, th.accent, 0);
      lv_obj_set_style_border_width(btn, 2, 0);
    }
    lv_obj_add_event_cb(btn, onDeckButton, LV_EVENT_CLICKED, (void *)(uintptr_t)((di << 8) | bi));

    if (!labels) {
      lv_obj_t *ic = label(btn, iconGlyph(b["icon"]), &icon_52, fg);
      lv_obj_center(ic);
    } else if (big) {
      lv_obj_t *ic = label(btn, iconGlyph(b["icon"]), &icon_72, fg);
      lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 44);
      lv_obj_t *l = label(btn, b["label"] | "", th.font->f26, fg);
      lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 140);
      if (b["sub"].is<const char *>()) {
        lv_obj_t *s = label(btn, b["sub"], th.font->f14, fg);
        lv_obj_set_style_text_opa(s, LV_OPA_80, 0);
        lv_obj_align(s, LV_ALIGN_TOP_MID, 0, 178);
      }
    } else {
      lv_obj_t *ic = label(btn, iconGlyph(b["icon"]), &icon_34, fg);
      lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 32);
      lv_obj_t *l = label(btn, b["label"] | "", th.font->f18, fg);
      lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 88);
    }
    if (labels && hints && b["hint"].is<const char *>()) {
      lv_obj_t *hl = label(btn, b["hint"], th.font->f12, hintc);
      lv_obj_set_style_text_opa(hl, LV_OPA_70, 0);
      lv_obj_align(hl, LV_ALIGN_TOP_RIGHT, -12, 9);
    }
    bi++;
  }
}

static void buildMeeting(lv_obj_t *scr, int di) {
  JsonObjectConst d = deck(di);
  Theme th = themeOf(d);
  statusBar(scr, th, d["name"] | "");
  const int bw = 248, bh = 316, x0 = 16, y0 = 68, gap = 12;
  int bi = 0;
  for (JsonObjectConst b : d["buttons"].as<JsonArrayConst>()) {
    if (bi >= 3) break;
    int x = x0 + bi * (bw + gap);
    lv_obj_t *btn = tapBox(scr, x, y0, bw, bh, th.surface, 20);
    lv_obj_add_event_cb(btn, onDeckButton, LV_EVENT_CLICKED, (void *)(uintptr_t)((di << 8) | bi));
    lv_obj_t *ic = label(btn, iconGlyph(b["icon"]), &icon_72, th.accent);
    lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 70);
    lv_obj_t *l = label(btn, b["label"] | "", th.font->f26, lv_color_white());
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 180);
    lv_obj_t *s = label(btn, b["sub"] | "", th.font->f14, lv_color_white());
    lv_obj_set_style_text_opa(s, LV_OPA_70, 0);
    lv_obj_align(s, LV_ALIGN_TOP_MID, 0, 220);
    if (b["hint"].is<const char *>()) {
      lv_obj_t *chip = box(btn, (bw - 140) / 2, 258, 140, 30, lv_color_black(), 15);
      lv_obj_set_style_bg_opa(chip, LV_OPA_30, 0);
      lv_obj_t *hl = label(chip, b["hint"], th.font->f14, lv_color_white());
      lv_obj_center(hl);
    }
    bi++;
  }
  lv_obj_t *note = label(scr, "The helper brings the meeting window forward, presses the shortcut, then returns you to your app.",
                         th.font->f14, th.muted);
  lv_obj_set_pos(note, 24, 420);
}

static void buildMedia(lv_obj_t *scr, int di) {
  JsonObjectConst d = deck(di);
  Theme th = themeOf(d);
  statusBar(scr, th, d["name"] | "");
  // album art
  lv_obj_t *art = box(scr, 24, 72, 200, 200, th.surface, 12);
  lv_obj_set_style_clip_corner(art, true, 0);
  s_mArtIcon = label(art, iconGlyph("music"), &icon_52, th.muted);
  lv_obj_center(s_mArtIcon);
  s_mArt = lv_img_create(art);
  lv_obj_center(s_mArt);
  // track info
  s_mTitle = label(scr, "", th.font->f32, th.text);
  lv_obj_set_pos(s_mTitle, 252, 84);
  lv_obj_set_width(s_mTitle, 524);
  lv_label_set_long_mode(s_mTitle, LV_LABEL_LONG_SCROLL_CIRCULAR);
  s_mArtist = label(scr, "", th.font->f20, th.muted);
  lv_obj_set_pos(s_mArtist, 252, 128);
  lv_obj_set_width(s_mArtist, 524);
  lv_label_set_long_mode(s_mArtist, LV_LABEL_LONG_DOT);
  s_mAlbum = label(scr, "", th.font->f14, th.muted);
  lv_obj_set_pos(s_mAlbum, 252, 160);
  lv_obj_set_width(s_mAlbum, 524);
  lv_label_set_long_mode(s_mAlbum, LV_LABEL_LONG_DOT);
  // progress
  s_mBar = lv_bar_create(scr);
  lv_obj_set_pos(s_mBar, 252, 212);
  lv_obj_set_size(s_mBar, 524, 6);
  lv_obj_set_style_bg_color(s_mBar, lv_color_hex(0x4D4D4D), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(s_mBar, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(s_mBar, th.text, LV_PART_INDICATOR);
  lv_bar_set_range(s_mBar, 0, 1000);
  s_mPos = label(scr, "", th.font->f14, th.muted);
  lv_obj_set_pos(s_mPos, 252, 228);
  s_mDur = label(scr, "", th.font->f14, th.muted);
  lv_obj_align(s_mDur, LV_ALIGN_TOP_RIGHT, -24, 228);

  struct Ctl { int cx; const char *icon; const char *what; };
  static const Ctl ctls[] = {{180, "shuffle", "shuffle"}, {290, "skip-back", "PREV"},
                             {510, "skip-forward", "NEXT"}, {620, "repeat", "repeat"}};
  for (const Ctl &c : ctls) {
    lv_obj_t *b = tapBox(scr, c.cx - 40, 300, 80, 80, th.surface, 40);
    lv_obj_add_event_cb(b, onMediaButton, LV_EVENT_CLICKED, (void *)c.what);
    lv_obj_t *ic = label(b, iconGlyph(c.icon), &icon_34, th.text);
    lv_obj_center(ic);
    if (!strcmp(c.what, "shuffle")) s_mShuffle = ic;
    if (!strcmp(c.what, "repeat")) s_mRepeat = ic;
  }
  lv_obj_t *play = tapBox(scr, 400 - 54, 340 - 54, 108, 108, th.accent, 54);
  lv_obj_add_event_cb(play, onMediaButton, LV_EVENT_CLICKED, (void *)"PLAY_PAUSE");
  s_mPlayIcon = label(play, iconGlyph("play"), &icon_52, lv_color_black());
  lv_obj_center(s_mPlayIcon);

  struct Pill { int x; const char *icon; const char *text; const char *what; };
  static const Pill pills[] = {{159, "volume-1", "Vol -", "VOL_DOWN"}, {325, "volume-x", "Mute", "MUTE"},
                               {491, "volume-2", "Vol +", "VOL_UP"}};
  for (const Pill &p : pills) {
    lv_obj_t *b = tapBox(scr, p.x, 410, 150, 52, th.surface, 26);
    lv_obj_add_event_cb(b, onMediaButton, LV_EVENT_CLICKED, (void *)p.what);
    lv_obj_t *ic = label(b, iconGlyph(p.icon), &icon_24, th.text);
    lv_obj_align(ic, LV_ALIGN_LEFT_MID, 28, 0);
    lv_obj_t *l = label(b, p.text, th.font->f18, th.text);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 62, 0);
  }
  updateMediaWidgets();
}

// ------------------------------------------------------------------ Home
static void onHomeTile(lv_event_t *e) {
  int di = (int)(uintptr_t)lv_event_get_user_data(e);
  JsonObjectConst d = deck(di);
  if (helperConnected()) {
    JsonDocument m;
    m["t"] = "open"; m["deck"] = d["id"];
    sendToHelper(m);
  }
  s_home = false;
  s_deck = di;
  requestRebuild();
}

static void onHomeExtra(lv_event_t *e) {
  const char *what = (const char *)lv_event_get_user_data(e);
  if (!strcmp(what, "settings")) { s_settings = true; requestRebuild(); return; }
  toast("Add decks in panels.json on your PC");
}

static void buildHome(lv_obj_t *scr) {
  Theme th = homeTheme();
  statusBar(scr, th, "");
  int n = deckCount();
  int slot = 0;
  for (int i = 0; i < n && slot < 10; i++) {
    JsonObjectConst d = deck(i);
    if (isHidden(d["id"] | "")) continue;
    Theme dt = themeOf(d);
    int x = GX + (slot % 4) * (GW + GAP), y = GY + (slot / 4) * (GH + GAP);
    lv_obj_t *t = tapBox(scr, x, y, GW, GH, dt.bg, 16);
    lv_obj_set_style_border_color(t, dt.accent, 0);
    lv_obj_set_style_border_width(t, 2, 0);
    lv_obj_add_event_cb(t, onHomeTile, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
    const LogoEntry *lg = logoOf(d["id"] | "");
    if (lg) {
      lv_obj_t *img = lv_img_create(t);
      lv_img_set_src(img, lg->icon);
      lv_obj_center(img);
    } else {
      lv_obj_t *l = label(t, d["name"] | "", dt.font->f20, dt.text);
      lv_obj_center(l);
    }
    if (isRunning(d["id"] | "")) {
      lv_obj_t *dot = box(t, GW - 23, 13, 10, 10, lv_color_hex(0x2ECC71), 5);
      (void)dot;
    }
    slot++;
  }
  const char *icons[] = {"plus", "settings"};
  static const char *msgs[] = {"add", "settings"};
  for (int j = 0; j < 2 && slot < 12; j++, slot++) {
    int x = GX + (slot % 4) * (GW + GAP), y = GY + (slot / 4) * (GH + GAP);
    lv_obj_t *t = tapBox(scr, x, y, GW, GH, th.bg, 16);
    lv_obj_set_style_border_color(t, th.muted, 0);
    lv_obj_set_style_border_width(t, 2, 0);
    lv_obj_set_style_border_opa(t, LV_OPA_50, 0);
    lv_obj_add_event_cb(t, onHomeExtra, LV_EVENT_CLICKED, (void *)msgs[j]);
    lv_obj_t *ic = label(t, iconGlyph(icons[j]), &icon_34, th.muted);
    lv_obj_center(ic);
  }
}

// ------------------------------------------------------------------ idle
static void wake() {
  s_idle = false;
  lv_disp_trig_activity(nullptr);
  requestRebuild();
}

static bool touchDown() {
  lv_indev_t *in = lv_indev_get_next(nullptr);
  return in && in->proc.state == LV_INDEV_STATE_PRESSED;
}

// Decks you can swipe through: the visible ones, plus the current one even if hidden
static int swipeList(int *out, int cap) {
  int k = 0;
  for (int i = 0; i < deckCount() && k < cap; i++)
    if (i == s_deck || !isHidden(deck(i)["id"] | "")) out[k++] = i;
  return k;
}

static void onIdleGesture(lv_event_t *) {
  if (s_gestureLatch) return;   // the new screen can report the same swipe again
  lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_get_act());
  int list[32];
  int n = swipeList(list, 32);
  if (n == 0) return;
  int pos = 0;
  for (int i = 0; i < n; i++) if (list[i] == s_deck) pos = i;
  if (dir == LV_DIR_LEFT)  s_deck = list[(pos + 1) % n];
  else if (dir == LV_DIR_RIGHT) s_deck = list[(pos + n - 1) % n];
  else return;
  s_lastGesture = millis();
  s_gestureLatch = true;
  requestRebuild();
}

static void onIdleClick(lv_event_t *) {
  if (s_gestureLatch || millis() - s_lastGesture < 300) return;  // end of a swipe, not a tap
  wake();
}

static void buildIdle(lv_obj_t *scr, int di) {
  JsonObjectConst d = deck(di);
  Theme th = themeOf(d);
  lv_obj_add_flag(scr, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(scr, onIdleGesture, LV_EVENT_GESTURE, nullptr);
  lv_obj_add_event_cb(scr, onIdleClick, LV_EVENT_CLICKED, nullptr);

  const LogoEntry *lg = logoOf(d["id"] | "");
  bool showName = true;
  if (lg) {
    lv_obj_t *img = lv_img_create(scr);
    lv_img_set_src(img, lg->full);
    lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(img, LV_ALIGN_CENTER, 0, lg->wordmark ? -30 : -60);
    showName = !lg->wordmark;
  }
  if (showName) {
    lv_obj_t *n = label(scr, d["name"] | "", th.font->f32, th.text);
    lv_obj_align(n, LV_ALIGN_TOP_MID, 0, lg ? 318 : 200);
  }
  int list[32];
  int n = swipeList(list, 32);
  const int sp = 18;
  int x0 = W / 2 - (n - 1) * sp / 2;
  for (int i = 0; i < n; i++) {
    bool cur = (list[i] == di);
    int r = cur ? 5 : 4;
    lv_obj_t *dot = box(scr, x0 + i * sp - r, 398 - r, 2 * r, 2 * r, cur ? th.accent : th.muted, r);
    if (!cur) lv_obj_set_style_bg_opa(dot, LV_OPA_50, 0);
  }
  lv_obj_t *hint = label(scr, "Tap to wake  \xC2\xB7  Swipe for other decks", th.font->f14, th.muted);
  lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 432);
  s_lblClock = label(scr, s_clock, th.font->f18, th.muted);
  lv_obj_align(s_lblClock, LV_ALIGN_TOP_RIGHT, -16, 16);
  s_lblUsb = nullptr;
}

static void buildSettings(lv_obj_t *scr);

// ------------------------------------------------------------------ screen management
static void buildNow() {
  s_dirty = false;
  lv_obj_t *old = lv_scr_act();
  lv_obj_t *scr = lv_obj_create(nullptr);
  lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  if (s_toast) lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
  s_lblClock = s_lblUsb = nullptr;
  s_chip = s_chipDot = s_chipText = nullptr;
  s_mTitle = s_mArtist = s_mAlbum = s_mBar = s_mPos = s_mDur = s_mPlayIcon = s_mShuffle = s_mRepeat = nullptr;
  s_mArt = s_mArtIcon = nullptr;

  int n = deckCount();
  if (n == 0) {
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x15171C), 0);
    lv_obj_t *l = label(scr, "No decks in config", &font_inter_20, lv_color_white());
    lv_obj_center(l);
  } else {
    if (s_deck >= n) s_deck = 0;
    if (s_settings && !s_idle) {
      lv_obj_set_style_bg_color(scr, homeTheme().bg, 0);
      buildSettings(scr);
    } else if (s_home && !s_idle) {
      lv_obj_set_style_bg_color(scr, homeTheme().bg, 0);
      buildHome(scr);
    } else {
      JsonObjectConst d = deck(s_deck);
      lv_obj_set_style_bg_color(scr, themeOf(d).bg, 0);
      const char *tpl = d["template"] | "grid";
      if (s_idle)                     buildIdle(scr, s_deck);
      else if (!strcmp(tpl, "meeting")) buildMeeting(scr, s_deck);
      else if (!strcmp(tpl, "media"))   buildMedia(scr, s_deck);
      else                              buildGrid(scr, s_deck);
    }
  }
  lv_scr_load(scr);
  if (old && old != scr) lv_obj_del(old);
}

void begin(JsonDocument *config, const DeckSettings &saved) {
  s_cfg = config;
  s_set = saved;
  s_running.to<JsonArray>();
  s_idleMs = idleMsNow();
  applyBrightness();
  buildNow();
}

void reloadConfig() {
  s_idleMs = idleMsNow();
  requestRebuild();
}

void setHelperVersion(const char *v) {
  strlcpy(s_helperVer, v ? v : "", sizeof s_helperVer);
  if (s_settings && !s_idle) requestRebuild();
}

void showDeck(const char *id) {
  int i = deckIndex(id);
  if (i < 0) {
    const char *fb = (*s_cfg)["fallback"] | "";
    i = deckIndex(fb);
    if (i < 0) return;
  }
  if (s_settings) { s_deck = i; return; }   // don't yank you out of Settings
  if (i == s_deck && !s_home) return;
  s_deck = i;
  s_home = false;
  requestRebuild();
}

void goHome() {
  s_home = true;
  s_settings = false;
  s_idle = false;
  requestRebuild();
}

static void askTick();
static void callTick();
static void mediaTick();
static bool overlayShowing();

void tick() {
  if (s_gestureLatch && !touchDown()) s_gestureLatch = false;
  askTick();
  callTick();
  mediaTick();
  if (overlayShowing()) lv_disp_trig_activity(nullptr);   // never go idle under a question or call
  if (!s_idle && s_idleMs && lv_disp_get_inactive_time(nullptr) > s_idleMs) {
    s_idle = true;
    s_home = false;
    s_settings = false;
    requestRebuild();
  }
  if (s_dirty) buildNow();
  bool hc = helperConnected();
  if (hc != s_helperWas) {
    s_helperWas = hc;
    if (!hc) { s_clock[0] = 0; if (s_lblClock) lv_label_set_text(s_lblClock, ""); }
  }
}

void setClock(const char *hm) {
  strlcpy(s_clock, hm, sizeof(s_clock));
  if (s_lblClock) lv_label_set_text(s_lblClock, s_clock);
}

void setRunning(JsonArrayConst ids) {
  s_running.set(ids);
  if (s_home && !s_idle) requestRebuild();
}

void setUsb(bool mounted) {
  if (mounted == s_usb) return;
  s_usb = mounted;
  if (s_lblUsb) lv_obj_set_style_text_color(s_lblUsb, mounted ? lv_color_hex(0x2ECC71) : lv_color_hex(0x888888), 0);
}

void helperSeen() { s_helperSeenAt = millis(); if (!s_helperWas) s_helperWas = true; }
bool helperConnected() { return s_helperSeenAt && millis() - s_helperSeenAt < 75000; }


// ================================================================== Milestone B: live data
static void fmtTime(char *out, size_t n, int sec) {
  if (sec < 0) sec = 0;
  snprintf(out, n, "%d:%02d", sec / 60, sec % 60);
}

static int mediaPosNow() {
  int p = s_media.pos;
  if (s_media.playing) p += (int)((millis() - s_media.at) / 1000);
  if (s_media.dur > 0 && p > s_media.dur) p = s_media.dur;
  return p;
}

static void updateMediaWidgets() {
  if (!s_mTitle) return;  // Spotify screen not showing
  lv_label_set_text(s_mTitle, s_media.has ? s_media.title : "Nothing playing");
  lv_label_set_text(s_mArtist, s_media.has ? s_media.artist : "Start something in Spotify");
  lv_label_set_text(s_mAlbum, s_media.has ? s_media.album : "");
  lv_label_set_text(s_mPlayIcon, iconGlyph(s_media.playing ? "pause" : "play"));
  int deckI = deckIndex("spotify");
  lv_color_t accent = deckI >= 0 ? themeOf(deck(deckI)).accent : lv_color_hex(0x1DB954);
  lv_color_t text = deckI >= 0 ? themeOf(deck(deckI)).text : lv_color_white();
  lv_obj_set_style_text_color(s_mShuffle, s_media.shuffle ? accent : text, 0);
  lv_label_set_text(s_mRepeat, iconGlyph(s_media.repeat == 1 ? "repeat-1" : "repeat"));
  lv_obj_set_style_text_color(s_mRepeat, s_media.repeat ? accent : text, 0);
  if (s_artValid) {
    lv_img_set_src(s_mArt, &s_artDsc);
    lv_obj_add_flag(s_mArtIcon, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_mArt, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(s_mArt, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_mArtIcon, LV_OBJ_FLAG_HIDDEN);
  }
  int p = mediaPosNow();
  char b[12];
  fmtTime(b, sizeof b, p);           lv_label_set_text(s_mPos, s_media.dur ? b : "");
  fmtTime(b, sizeof b, s_media.dur); lv_label_set_text(s_mDur, s_media.dur ? b : "");
  lv_bar_set_value(s_mBar, s_media.dur ? p * 1000 / s_media.dur : 0, LV_ANIM_OFF);
}

static void mediaTick() {
  static uint32_t last = 0;
  if (!s_mBar || !s_media.playing || millis() - last < 500) return;
  last = millis();
  int p = mediaPosNow();
  char b[12];
  fmtTime(b, sizeof b, p);
  lv_label_set_text(s_mPos, s_media.dur ? b : "");
  lv_bar_set_value(s_mBar, s_media.dur ? p * 1000 / s_media.dur : 0, LV_ANIM_OFF);
}

void setMedia(JsonObjectConst m) {
  s_media.has = m["title"].is<const char *>() && strlen(m["title"] | "") > 0;
  strlcpy(s_media.title, m["title"] | "", sizeof s_media.title);
  strlcpy(s_media.artist, m["artist"] | "", sizeof s_media.artist);
  strlcpy(s_media.album, m["album"] | "", sizeof s_media.album);
  s_media.pos = m["pos"] | 0;
  s_media.dur = m["dur"] | 0;
  s_media.playing = m["playing"] | false;
  s_media.shuffle = m["shuffle"] | false;
  s_media.repeat = m["repeat"] | 0;
  s_media.at = millis();
  if (m["noart"] | false) s_artValid = false;
  updateMediaWidgets();
}

// Album art arrives as {"t":"art","id":7,"w":200,"h":200,"i":0,"n":27,"d":"<base64 of 3072 bytes>"}
void artChunk(JsonObjectConst m) {
  int id = m["id"] | -1, i = m["i"] | -1, n = m["n"] | 0, w = m["w"] | 0, h = m["h"] | 0;
  const char *data = m["d"] | "";
  if (id < 0 || i < 0 || n <= 0 || w <= 0 || h <= 0 || w > 240 || h > 240) return;
  const size_t total = (size_t)w * h * 2;
  if (i == 0 || id != s_artNextId) {
    if (i != 0) return;  // missed the start of this picture
    if (s_artNext) heap_caps_free(s_artNext);
    s_artNext = (uint8_t *)heap_caps_malloc(total, MALLOC_CAP_SPIRAM);
    if (!s_artNext) return;
    s_artNextId = id; s_artGot = 0; s_artW = w; s_artH = h;
  }
  if (i != s_artGot) { s_artNextId = -1; return; }  // a piece went missing: drop this picture
  const size_t off = (size_t)i * 3072;
  if (off >= total) return;
  size_t olen = 0;
  if (mbedtls_base64_decode(s_artNext + off, total - off, &olen, (const unsigned char *)data, strlen(data)) != 0) {
    s_artNextId = -1; return;
  }
  s_artGot++;
  if (s_artGot == n) {  // complete: swap it in
    uint8_t *old = s_artBuf;
    s_artBuf = s_artNext; s_artNext = nullptr; s_artNextId = -1;
    memset(&s_artDsc, 0, sizeof s_artDsc);
    s_artDsc.header.cf = LV_IMG_CF_TRUE_COLOR;
    s_artDsc.header.w = s_artW;
    s_artDsc.header.h = s_artH;
    s_artDsc.data_size = total;
    s_artDsc.data = s_artBuf;
    s_artValid = true;
    lv_img_cache_invalidate_src(&s_artDsc);
    updateMediaWidgets();
    if (old) heap_caps_free(old);
  }
}

void setClaudeState(const char *state) {
  strlcpy(s_claudeState, state ? state : "", sizeof s_claudeState);
  chipStyle();
}

// ------------------------------------------------------------------ approval / question overlay
static void sendAnswer(int choice) {
  if (s_askId < 0) return;
  JsonDocument m;
  m["t"] = "answer"; m["id"] = s_askId; m["choice"] = choice;
  sendToHelper(m);
}

static void onAskChoice(lv_event_t *e) {
  int choice = (int)(intptr_t)lv_event_get_user_data(e);
  if (!s_askIsNotice) sendAnswer(choice);
  s_askCloseReq = true;  // closed in tick(), never inside this event
}

static void destroyAsk() {
  if (s_ask) lv_obj_del(s_ask);
  s_ask = s_askBar = nullptr;
  s_askId = -1;
  s_askCloseReq = false;
}

static void askTick() {
  if (!s_ask) return;
  if (s_askCloseReq) { destroyAsk(); return; }
  if (s_askUntil && (int32_t)(millis() - s_askUntil) > 0) {   // nobody tapped: let the terminal handle it
    if (!s_askIsNotice) sendAnswer(-1);
    destroyAsk();
    return;
  }
}

static lv_obj_t *askButton(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t fill, lv_color_t fg,
                           const char *icon, const char *text, const lv_font_t *font, int choice) {
  lv_obj_t *b = tapBox(parent, x, y, w, h, fill, 18);
  lv_obj_add_event_cb(b, onAskChoice, LV_EVENT_CLICKED, (void *)(intptr_t)choice);
  if (icon) {
    lv_obj_t *ic = label(b, iconGlyph(icon), &icon_34, fg);
    lv_obj_align(ic, LV_ALIGN_LEFT_MID, 24, 0);
    lv_obj_t *l = label(b, text, font, fg);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 72, 0);
  } else {
    lv_obj_t *l = label(b, text, font, fg);
    lv_obj_set_width(l, w - 24);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(l);
  }
  return b;
}

void showAsk(JsonObjectConst m) {
  destroyAsk();
  int di = deckIndex("claude");
  Theme th = di >= 0 ? themeOf(deck(di)) : homeTheme();
  const char *kind = m["kind"] | "notice";
  s_askIsNotice = !strcmp(kind, "notice");
  s_askId = m["id"] | -1;
  int timeout = m["timeout"] | 30;
  s_askUntil = millis() + (uint32_t)(s_askIsNotice ? 8 : timeout + 2) * 1000;
  lv_disp_trig_activity(nullptr);   // counts as activity: no idle while asking

  s_ask = box(lv_layer_top(), 0, 0, W, H, th.bg, 0);
  lv_obj_add_flag(s_ask, LV_OBJ_FLAG_CLICKABLE);   // swallow taps meant for the panel below

  // header
  lv_obj_t *hdr = box(s_ask, 0, 0, W, BAR + 6, th.bar, 0);
  const LogoEntry *lg = logoOf("claude");
  int tx = 20;
  if (lg) {
    lv_obj_t *img = lv_img_create(hdr);
    lv_img_set_src(img, lg->icon);
    lv_img_set_zoom(img, 96);   // ~32 px
    lv_obj_align(img, LV_ALIGN_LEFT_MID, -14, 0);
    tx = 60;
  }
  const char *title = !strcmp(kind, "permission") ? "Claude needs your approval"
                    : !strcmp(kind, "question")   ? "Claude is asking"
                                                  : "Claude";
  lv_obj_t *t = label(hdr, title, th.font->f20, th.accent);
  lv_obj_align(t, LV_ALIGN_LEFT_MID, tx, 0);

  // countdown bar (shrinks to zero at the timeout)
  if (!s_askIsNotice) {
    s_askBar = lv_bar_create(s_ask);
    lv_obj_set_pos(s_askBar, 0, BAR + 6);
    lv_obj_set_size(s_askBar, W, 4);
    lv_obj_set_style_radius(s_askBar, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_askBar, 0, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_askBar, th.surface, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_askBar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_askBar, th.accent, LV_PART_INDICATOR);
    lv_bar_set_range(s_askBar, 0, 1000);
    lv_bar_set_value(s_askBar, 1000, LV_ANIM_OFF);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_askBar);
    lv_anim_set_values(&a, 1000, 0);
    lv_anim_set_time(&a, (uint32_t)timeout * 1000);
    lv_anim_set_exec_cb(&a, [](void *o, int32_t v) { lv_bar_set_value((lv_obj_t *)o, v, LV_ANIM_OFF); });
    lv_anim_start(&a);
  }

  if (!strcmp(kind, "permission")) {
    lv_obj_t *tool = box(s_ask, 20, 82, 0, 0, th.surface, 13);
    lv_obj_set_size(tool, LV_SIZE_CONTENT, 30);
    lv_obj_set_style_pad_hor(tool, 14, 0);
    lv_obj_t *tl = label(tool, m["tool"] | "Tool", th.font->f14, th.text);
    lv_obj_center(tl);
    lv_obj_t *det = box(s_ask, 20, 124, W - 40, 150, th.surface, 14);
    lv_obj_t *dl = label(det, m["detail"] | "", th.font->f18, th.text);
    lv_obj_set_width(dl, W - 72);
    lv_label_set_long_mode(dl, LV_LABEL_LONG_WRAP);
    lv_obj_set_pos(dl, 16, 14);
    askButton(s_ask, 20, 300, 370, 110, th.danger, lv_color_white(), "x", "Deny", th.font->f26, 1);
    askButton(s_ask, 410, 300, 370, 110, th.confirm, textOn(th.confirm), "check", "Approve", th.font->f26, 0);
    lv_obj_t *term = tapBox(s_ask, 250, 424, 300, 44, th.bg, 22);
    lv_obj_add_event_cb(term, onAskChoice, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
    lv_obj_t *tt = label(term, "Answer in terminal instead", th.font->f14, th.muted);
    lv_obj_center(tt);
  } else if (!strcmp(kind, "question")) {
    lv_obj_t *q = label(s_ask, m["question"] | "", th.font->f26, th.text);
    lv_obj_set_width(q, W - 40);
    lv_label_set_long_mode(q, LV_LABEL_LONG_WRAP);
    lv_obj_set_pos(q, 20, 84);
    JsonArrayConst opts = m["options"].as<JsonArrayConst>();
    int n = opts.size();
    if (n > 4) n = 4;
    for (int i = 0; i < n; i++) {
      int col = i % 2, row = i / 2;
      int bw = (n == 1) ? W - 40 : 370;
      int x = 20 + col * 390, y = 210 + row * 104;
      askButton(s_ask, x, y, bw, 92, i == 0 ? th.accent : th.surface,
                i == 0 ? textOn(th.accent) : th.text, nullptr, opts[i] | "", th.font->f20, i);
    }
    lv_obj_t *term = tapBox(s_ask, 250, 424, 300, 44, th.bg, 22);
    lv_obj_add_event_cb(term, onAskChoice, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
    lv_obj_t *tt = label(term, "Answer in terminal instead", th.font->f14, th.muted);
    lv_obj_center(tt);
  } else {  // notice: guardrail said "too long", tap anywhere to close
    lv_obj_add_event_cb(s_ask, onAskChoice, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
    lv_obj_t *ic = label(s_ask, iconGlyph(m["icon"] | "info"), &icon_72, th.accent);
    lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 120);
    lv_obj_t *msg = label(s_ask, m["text"] | "Check the terminal", th.font->f26, th.text);
    lv_obj_set_width(msg, W - 80);
    lv_obj_set_style_text_align(msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(msg, LV_LABEL_LONG_WRAP);
    lv_obj_align(msg, LV_ALIGN_TOP_MID, 0, 230);
    lv_obj_t *hint = label(s_ask, "Tap to close", th.font->f14, th.muted);
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 420);
  }
}

void closeAsk(int id) {
  if (s_ask && (id < 0 || id == s_askId)) s_askCloseReq = true;
}

// ================================================================== Milestone C: Settings
static lv_obj_t *s_brightLbl = nullptr;

static lv_obj_t *card(lv_obj_t *scr, int x, int y, int w, int h, const Theme &th, const char *title) {
  lv_obj_t *c = box(scr, x, y, w, h, th.surface, 16);
  lv_obj_t *t = label(c, title, th.font->f20, th.text);
  lv_obj_set_pos(t, 18, 14);
  return c;
}

static void onBrightness(lv_event_t *e) {
  lv_obj_t *sl = lv_event_get_target(e);
  s_set.brightness = lv_slider_get_value(sl);
  applyBrightness();
  if (s_brightLbl) lv_label_set_text_fmt(s_brightLbl, "%d %%", s_set.brightness);
  if (lv_event_get_code(e) == LV_EVENT_RELEASED) storeSettings(s_set);
}

static const int IDLE_CHOICES[] = {15, 30, 60, 300, 0};
static const char *IDLE_NAMES[] = {"15 s", "30 s", "1 min", "5 min", "Never"};

static void onIdleChoice(lv_event_t *e) {
  s_set.idleSec = IDLE_CHOICES[(int)(intptr_t)lv_event_get_user_data(e)];
  s_idleMs = idleMsNow();
  storeSettings(s_set);
  requestRebuild();
}

static void onDeckToggle(lv_event_t *e) {
  int di = (int)(intptr_t)lv_event_get_user_data(e);
  const char *id = deck(di)["id"] | "";
  setHidden(id, !isHidden(id));
  storeSettings(s_set);
  requestRebuild();
}

static void buildSettings(lv_obj_t *scr) {
  Theme th = homeTheme();
  statusBar(scr, th, "Settings");

  // --- brightness
  lv_obj_t *c1 = card(scr, 16, 64, 376, 128, th, "Brightness");
  s_brightLbl = label(c1, "", th.font->f18, th.muted);
  lv_label_set_text_fmt(s_brightLbl, "%d %%", s_set.brightness);
  lv_obj_align(s_brightLbl, LV_ALIGN_TOP_RIGHT, -18, 16);
  lv_obj_t *lo = label(c1, iconGlyph("sun"), &icon_24, th.muted);
  lv_obj_set_pos(lo, 18, 72);
  lv_obj_set_style_text_opa(lo, LV_OPA_50, 0);
  lv_obj_t *hi = label(c1, iconGlyph("sun"), &icon_34, th.text);
  lv_obj_set_pos(hi, 322, 66);
  lv_obj_t *sl = lv_slider_create(c1);
  lv_obj_set_pos(sl, 62, 80);
  lv_obj_set_size(sl, 244, 10);
  lv_slider_set_range(sl, 10, 100);
  lv_slider_set_value(sl, s_set.brightness, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(sl, lv_color_hex(0x3A3E4A), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(sl, th.accent, LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(sl, lv_color_white(), LV_PART_KNOB);
  lv_obj_set_style_pad_all(sl, 9, LV_PART_KNOB);
  lv_obj_set_ext_click_area(sl, 24);
  lv_obj_add_event_cb(sl, onBrightness, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_add_event_cb(sl, onBrightness, LV_EVENT_RELEASED, nullptr);

  // --- idle time
  lv_obj_t *c2 = card(scr, 16, 204, 376, 130, th, "Go idle after");
  int cur = s_set.idleSec >= 0 ? s_set.idleSec : (int)((*s_cfg)["idle_seconds"] | 30);
  for (int i = 0; i < 5; i++) {
    bool on = (IDLE_CHOICES[i] == cur);
    lv_obj_t *b = tapBox(c2, 16 + i * 69, 58, 62, 54, on ? th.accent : th.bg, 12);
    lv_obj_add_event_cb(b, onIdleChoice, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    lv_obj_t *l = label(b, IDLE_NAMES[i], th.font->f14, on ? textOn(th.accent) : th.text);
    lv_obj_center(l);
  }

  // --- about
  lv_obj_t *c3 = card(scr, 16, 346, 376, 120, th, "About");
  char line[64];
  snprintf(line, sizeof line, "Deck firmware %s", DECK_FW);
  lv_obj_t *l1 = label(c3, line, th.font->f14, th.muted);
  lv_obj_set_pos(l1, 18, 50);
  if (helperConnected()) snprintf(line, sizeof line, "PC helper %s", s_helperVer[0] ? s_helperVer : "(older version)");
  else snprintf(line, sizeof line, "PC helper not running");
  lv_obj_t *l2 = label(c3, line, th.font->f14, th.muted);
  lv_obj_set_pos(l2, 18, 72);
  lv_obj_t *l3 = label(c3, s_usb ? "USB connected" : "USB not connected", th.font->f14, th.muted);
  lv_obj_set_pos(l3, 18, 94);

  // --- decks on Home
  lv_obj_t *c4 = card(scr, 408, 64, 376, 402, th, "Show on Home");
  lv_obj_t *sub = label(c4, "Tap a deck to hide or show it", th.font->f14, th.muted);
  lv_obj_set_pos(sub, 18, 42);
  int n = deckCount();
  for (int i = 0, slot = 0; i < n && slot < 9; i++, slot++) {
    JsonObjectConst d = deck(i);
    Theme dt = themeOf(d);
    bool hidden = isHidden(d["id"] | "");
    int x = 16 + (slot % 3) * 118, y = 74 + (slot / 3) * 106;
    lv_obj_t *t = tapBox(c4, x, y, 108, 96, dt.bg, 14);
    lv_obj_set_style_border_color(t, hidden ? th.muted : dt.accent, 0);
    lv_obj_set_style_border_width(t, 2, 0);
    lv_obj_add_event_cb(t, onDeckToggle, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    const LogoEntry *lg = logoOf(d["id"] | "");
    lv_obj_t *content;
    if (lg) {
      content = lv_img_create(t);
      lv_img_set_src(content, lg->icon);
      lv_img_set_zoom(content, 140);          // 84 px icon -> ~46 px
      lv_obj_align(content, LV_ALIGN_CENTER, 0, -10);
    } else {
      content = label(t, iconGlyph("layout-grid"), &icon_34, dt.text);
      lv_obj_align(content, LV_ALIGN_CENTER, 0, -10);
    }
    lv_obj_t *nm = label(t, d["name"] | "", th.font->f12, dt.text);
    lv_obj_set_width(nm, 96);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(nm, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(nm, LV_ALIGN_BOTTOM_MID, 0, -8);
    box(t, 108 - 22, 8, 14, 14, hidden ? th.muted : lv_color_hex(0x2ECC71), 7);   // green = on Home
    if (hidden) {
      lv_obj_set_style_opa(content, LV_OPA_30, 0);
      lv_obj_set_style_opa(nm, LV_OPA_40, 0);
    }
  }
}

// ================================================================== Milestone C: incoming call
static lv_obj_t *s_call = nullptr;
static int s_callId = -1;
static uint32_t s_callUntil = 0;
static bool s_callCloseReq = false;

static bool overlayShowing() { return s_ask != nullptr || s_call != nullptr; }

static void destroyCall() {
  if (s_call) lv_obj_del(s_call);   // also stops its animations
  s_call = nullptr;
  s_callId = -1;
  s_callCloseReq = false;
}

static void callTick() {
  if (!s_call) return;
  if (s_callCloseReq || (s_callUntil && (int32_t)(millis() - s_callUntil) > 0)) destroyCall();
}

static void onCallAction(lv_event_t *e) {
  const char *action = (const char *)lv_event_get_user_data(e);
  if (s_callId >= 0) {
    JsonDocument m;
    m["t"] = "call_action"; m["id"] = s_callId; m["action"] = action;
    sendToHelper(m);
  }
  s_callCloseReq = true;   // closed in tick(), never inside this event
}

static void ringAnim(void *o, int32_t v) {
  lv_obj_set_style_border_opa((lv_obj_t *)o, (lv_opa_t)v, 0);
}

static void initials(const char *name, char *out) {
  int k = 0;
  bool start = true;
  for (const char *p = name; *p && k < 2; p++) {
    if (*p == ' ' || *p == '-' || *p == '.') { start = true; continue; }
    if (start && isalpha((unsigned char)*p)) out[k++] = (char)toupper((unsigned char)*p);
    start = false;
  }
  out[k] = 0;
}

void showCall(JsonObjectConst m) {
  destroyCall();
  int di = deckIndex("teams");
  Theme th = di >= 0 ? themeOf(deck(di)) : homeTheme();
  s_callId = m["id"] | -1;
  int ring = m["ring"] | 60;
  s_callUntil = millis() + (uint32_t)(ring + 2) * 1000;
  lv_disp_trig_activity(nullptr);

  s_call = box(lv_layer_top(), 0, 0, W, H, th.bg, 0);
  lv_obj_add_flag(s_call, LV_OBJ_FLAG_CLICKABLE);   // swallow taps meant for the screen below

  // header
  lv_obj_t *hdr = box(s_call, 0, 0, W, BAR + 6, th.bar, 0);
  const LogoEntry *lg = logoOf("teams");
  int tx = 20;
  if (lg) {
    lv_obj_t *img = lv_img_create(hdr);
    lv_img_set_src(img, lg->icon);
    lv_img_set_zoom(img, 96);
    lv_obj_align(img, LV_ALIGN_LEFT_MID, -14, 0);
    tx = 60;
  }
  lv_obj_t *t = label(hdr, m["title"] | "Incoming Teams call", th.font->f20, th.text);
  lv_obj_align(t, LV_ALIGN_LEFT_MID, tx, 0);
  lv_obj_t *clk = label(hdr, s_clock, th.font->f18, th.muted);
  lv_obj_align(clk, LV_ALIGN_RIGHT_MID, -16, 0);

  // caller, with pulsing rings
  const int cx = 400, cy = 150;
  for (int r = 0; r < 2; r++) {
    int rad = r ? 88 : 76;
    lv_obj_t *ring_o = box(s_call, cx - rad, cy - rad, 2 * rad, 2 * rad, th.bg, rad);
    lv_obj_set_style_bg_opa(ring_o, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(ring_o, th.accent, 0);
    lv_obj_set_style_border_width(ring_o, 3, 0);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, ring_o);
    lv_anim_set_values(&a, r ? 20 : 70, r ? 90 : 160);
    lv_anim_set_time(&a, 700);
    lv_anim_set_playback_time(&a, 700);
    lv_anim_set_delay(&a, r ? 250 : 0);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_exec_cb(&a, ringAnim);
    lv_anim_start(&a);
  }
  lv_obj_t *av = box(s_call, cx - 64, cy - 64, 128, 128, th.surface, 64);
  lv_obj_set_style_border_color(av, th.accent, 0);
  lv_obj_set_style_border_width(av, 3, 0);
  const char *from = m["from"] | "";
  char ini[3];
  initials(from, ini);
  lv_obj_t *il = ini[0] ? label(av, ini, th.font->f32, th.text) : label(av, iconGlyph("user"), &icon_52, th.text);
  lv_obj_center(il);
  lv_obj_t *nm = label(s_call, *from ? from : "Someone is calling", th.font->f32, th.text);
  lv_obj_set_width(nm, W - 80);
  lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
  lv_obj_set_style_text_align(nm, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(nm, LV_ALIGN_TOP_MID, 0, 238);
  lv_obj_t *kind = label(s_call, m["sub"] | "Microsoft Teams", th.font->f18, th.muted);
  lv_obj_align(kind, LV_ALIGN_TOP_MID, 0, 282);

  struct Btn { int x; const char *icon, *text, *action; uint32_t fill; };
  const Btn btns[] = {{16, "phone-off", "Decline", "decline", 0xC42B1C},
                      {276, "phone", "Audio only", "audio", 0},
                      {536, "video", "Video", "video", 0x2E9E4F}};
  JsonObjectConst hints = m["hints"];
  for (const Btn &b : btns) {
    lv_color_t fill = b.fill ? lv_color_hex(b.fill) : th.surface;
    lv_obj_t *o = tapBox(s_call, b.x, 326, 248, 138, fill, 20);
    lv_obj_add_event_cb(o, onCallAction, LV_EVENT_CLICKED, (void *)b.action);
    lv_obj_t *ic = label(o, iconGlyph(b.icon), &icon_34, lv_color_white());
    lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 24);
    lv_obj_t *l = label(o, b.text, th.font->f20, lv_color_white());
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 74);
    const char *h = hints[b.action] | "";
    if (*h) {
      lv_obj_t *hl = label(o, h, th.font->f12, lv_color_white());
      lv_obj_set_style_text_opa(hl, LV_OPA_70, 0);
      lv_obj_align(hl, LV_ALIGN_TOP_MID, 0, 106);
    }
  }
}

void endCall(int id) {
  if (s_call && (id < 0 || id == s_callId)) s_callCloseReq = true;
}

}  // namespace ui

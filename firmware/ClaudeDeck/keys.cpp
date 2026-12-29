// keys.cpp - USB keyboard / media key helpers
#include "keys.h"
#include "USB.h"
#include "USBHIDKeyboard.h"
#include "USBHIDConsumerControl.h"

USBHIDKeyboard Keyboard;
USBHIDConsumerControl Consumer;

namespace keys {

static volatile bool s_caps = false;

static void ledEvent(void *, esp_event_base_t base, int32_t id, void *data) {
  if (base != ARDUINO_USB_HID_KEYBOARD_EVENTS || id != ARDUINO_USB_HID_KEYBOARD_LED_EVENT) return;
  auto *e = (arduino_usb_hid_keyboard_event_data_t *)data;
  s_caps = e->capslock;
}

void begin() {
  Keyboard.onEvent(ARDUINO_USB_HID_KEYBOARD_LED_EVENT, ledEvent);
  Keyboard.begin();
  Consumer.begin();
}

bool capsLock() { return s_caps; }

struct Named { const char *name; uint8_t code; };
static const Named NAMED[] = {
  {"CTRL", KEY_LEFT_CTRL}, {"CONTROL", KEY_LEFT_CTRL}, {"SHIFT", KEY_LEFT_SHIFT}, {"ALT", KEY_LEFT_ALT},
  {"GUI", KEY_LEFT_GUI}, {"WIN", KEY_LEFT_GUI}, {"ESC", KEY_ESC}, {"ENTER", KEY_RETURN}, {"RETURN", KEY_RETURN},
  {"TAB", KEY_TAB}, {"SPACE", ' '}, {"BACKSPACE", KEY_BACKSPACE}, {"DELETE", KEY_DELETE}, {"DEL", KEY_DELETE},
  {"UP", KEY_UP_ARROW}, {"DOWN", KEY_DOWN_ARROW}, {"LEFT", KEY_LEFT_ARROW}, {"RIGHT", KEY_RIGHT_ARROW},
  {"HOME", KEY_HOME}, {"END", KEY_END}, {"PGUP", KEY_PAGE_UP}, {"PGDN", KEY_PAGE_DOWN},
  {"F1", KEY_F1}, {"F2", KEY_F2}, {"F3", KEY_F3}, {"F4", KEY_F4}, {"F5", KEY_F5}, {"F6", KEY_F6},
  {"F7", KEY_F7}, {"F8", KEY_F8}, {"F9", KEY_F9}, {"F10", KEY_F10}, {"F11", KEY_F11}, {"F12", KEY_F12},
};

// One token ("CTRL", "P", ";") -> key code. Returns 0 if unknown.
static uint8_t tokenCode(const char *tok, size_t len) {
  if (len == 1) {
    char c = tok[0];
    if (c >= 'A' && c <= 'Z') c = c - 'A' + 'a';  // letters: plain key, Shift only if asked for
    return (uint8_t)c;
  }
  for (const Named &n : NAMED) {
    if (strlen(n.name) == len && strncasecmp(n.name, tok, len) == 0) return n.code;
  }
  return 0;
}

// Press one combo like "CTRL+SHIFT+P"
static bool pressCombo(const char *s, size_t len) {
  size_t start = 0;
  bool any = false;
  for (size_t i = 0; i <= len; i++) {
    // '+' separates keys, except a lone "+" key at the end ("CTRL++")
    if (i == len || (s[i] == '+' && i > start)) {
      uint8_t code = tokenCode(s + start, i - start);
      if (code) { Keyboard.press(code); any = true; }
      start = i + 1;
    }
  }
  delay(20);
  Keyboard.releaseAll();
  delay(20);
  return any;
}

bool sendCombo(const char *spec) {
  if (!spec || !*spec) return false;
  bool ok = true;
  const char *p = spec;
  while (*p) {
    const char *comma = strchr(p, ',');
    // a combo ending in ',' as the key itself ("CTRL+,") is not supported; use "COMMA" later if needed
    size_t len = comma ? (size_t)(comma - p) : strlen(p);
    ok &= pressCombo(p, len);
    if (!comma) break;
    p = comma + 1;
    delay(40);
  }
  return ok;
}

void typeText(const char *text) {
  for (const char *p = text; *p; p++) {
    char c = *p;
    if (s_caps) {  // Caps Lock flips letters, so pre-flip them
      if (c >= 'a' && c <= 'z') c = c - 'a' + 'A';
      else if (c >= 'A' && c <= 'Z') c = c - 'A' + 'a';
    }
    Keyboard.write((uint8_t)c);
    delay(4);
  }
}

bool sendMedia(const char *name) {
  uint16_t code = 0;
  if      (!strcmp(name, "VOL_UP"))     code = CONSUMER_CONTROL_VOLUME_INCREMENT;
  else if (!strcmp(name, "VOL_DOWN"))   code = CONSUMER_CONTROL_VOLUME_DECREMENT;
  else if (!strcmp(name, "MUTE"))       code = CONSUMER_CONTROL_MUTE;
  else if (!strcmp(name, "PLAY_PAUSE")) code = CONSUMER_CONTROL_PLAY_PAUSE;
  else if (!strcmp(name, "NEXT"))       code = CONSUMER_CONTROL_SCAN_NEXT;
  else if (!strcmp(name, "PREV"))       code = CONSUMER_CONTROL_SCAN_PREVIOUS;
  if (!code) return false;
  Consumer.press(code);
  delay(20);
  Consumer.release();
  return true;
}

}  // namespace keys

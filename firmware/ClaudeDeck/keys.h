// keys.h - turns text like "CTRL+SHIFT+P" or "ESC,ESC" into USB key presses
#pragma once
#include <Arduino.h>

namespace keys {
void begin();                       // registers the Caps Lock listener
bool sendCombo(const char *spec);   // "CTRL+SHIFT+P", "GUI+D", "CTRL+K,S" (comma = next combo)
void typeText(const char *text);    // types text; fixes case when Caps Lock is on
bool sendMedia(const char *name);   // VOL_UP, VOL_DOWN, MUTE, PLAY_PAUSE, NEXT, PREV
bool capsLock();
}

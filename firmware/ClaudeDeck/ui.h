// ui.h - screens: grid / meeting / media panels, Home, Settings, idle, overlays
#pragma once
#include <Arduino.h>
#include "ArduinoJson.h"

namespace ui {

// Settings you change on the deck itself (saved in the deck's flash, survive restarts)
struct DeckSettings {
  int brightness = 100;     // 10..100 %
  int idleSec = -1;         // -1 = use idle_seconds from panels.json, 0 = never
  char hidden[160] = "";    // deck ids hidden from Home and swipe, comma separated
};

void begin(JsonDocument *config, const DeckSettings &saved);  // config must stay alive
void reloadConfig();               // rebuild after the helper sent a new config

void showDeck(const char *id);     // switch deck (keeps idle/active state)
void goHome();
void tick();                       // call from loop(): idle timer, helper timeout

void setClock(const char *hm);
void setRunning(JsonArrayConst ids);
void setUsb(bool mounted);
void helperSeen();                 // any message from the helper
bool helperConnected();
void setHelperVersion(const char *v);
void toast(const char *msg);

// Milestone B: live data from the helper
void setClaudeState(const char *state);   // ready | working | waiting | approval
void setMedia(JsonObjectConst m);         // Spotify: title, artist, album, pos, dur, playing, shuffle, repeat
void artChunk(JsonObjectConst m);         // album art, RGB565, sent in base64 pieces
void showAsk(JsonObjectConst m);          // Claude permission / question / notice overlay
void closeAsk(int id);

// Milestone C: incoming call screen
void showCall(JsonObjectConst m);         // {"id":3,"app":"teams","from":"Dana Lee","ring":60}
void endCall(int id);

}  // namespace ui

// Implemented in deck.cpp
void sendToHelper(JsonDocument &msg);              // one JSON line to the PC helper
void storeSettings(const ui::DeckSettings &s);     // save to flash
extern const char *const DECK_FW;                  // firmware version text

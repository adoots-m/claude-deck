// ClaudeDeck.ino - Claude Deck firmware v0.4 (Milestone B: Spotify live + Claude hooks)
// Board: Waveshare ESP32-S3-Touch-LCD-5 (800x480), Arduino-ESP32 core 3.0.7, LVGL 8.4.0
//
// Arduino IDE > Tools settings (unchanged from v0.2):
//   Board: ESP32S3 Dev Module        USB Mode: USB-OTG (TinyUSB)
//   USB CDC On Boot: Enabled          Flash Size: 16MB (128Mb)
//   PSRAM: OPI PSRAM                  Partition Scheme: 16M Flash (3MB APP/9.9MB FATFS)
//
// Files:
//   deck.cpp   setup/loop, helper protocol      ui.cpp     all screens
//   keys.cpp   USB keyboard + media keys        board.cpp  screen, touch, expander
//   font_*.c, icon_*.c, logo_*.c, assets.h, icons_map.h, panels_default.h
//              generated assets (fonts, icons, your logos, built-in panels.json)
//   ArduinoJson.h  bundled JSON library (MIT), no install needed

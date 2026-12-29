# Claude Deck firmware

Arduino sketch for the **Waveshare ESP32-S3-Touch-LCD-5** (5", 800×480, GT911 touch,
16 MB flash, 8 MB PSRAM). Current version: **v0.5** (works with helper v1.x).

## One-time setup

1. Install **Arduino IDE 2**.
2. *Boards Manager*: install **esp32 by Espressif Systems, version 3.0.7**.
   Newer 3.x versions may work but haven't been tested.
3. *Library Manager*: install **lvgl version 8.4.0** (not 9.x).
   If it isn't listed, download `lvgl-8.4.0.zip` from the
   [LVGL releases](https://github.com/lvgl/lvgl/releases/tag/v8.4.0) and use
   *Sketch → Include Library → Add .ZIP Library*.
4. Copy [`lv_conf.h`](lv_conf.h) into your Arduino `libraries` folder, next to the
   `lvgl` folder (usually `Documents\Arduino\libraries\lv_conf.h`).

## Tools menu settings

| Setting | Value |
|---|---|
| Board | ESP32S3 Dev Module |
| USB CDC On Boot | Enabled |
| Flash Size | 16MB (128Mb) |
| Partition Scheme | 16M Flash (3MB APP/9.9MB FATFS) |
| PSRAM | OPI PSRAM |
| USB Mode | USB-OTG (TinyUSB) |
| Upload Mode | UART0 / Hardware CDC |
| Flash Mode | QIO 80MHz |

## Upload

1. Quit the Claude Deck app (tray icon → *Quit*), or choose
   *Pause (to update the deck's firmware)*, so the USB port is free.
2. Open `ClaudeDeck/ClaudeDeck.ino`.
3. Put the board in download mode: hold **BOOT**, press and release **RESET**,
   release **BOOT**. Select the port that appears (*ESP32 Family Device*).
4. Click **Upload**. Expect "Sketch uses ~2,290,000 bytes (72%)".
5. Press **RESET**. The deck starts, then the app connects to it on its own.

## What's in the folder

| File | Purpose |
|---|---|
| `deck.cpp` | setup/loop, USB, protocol with the PC app, saved settings |
| `ui.cpp` / `ui.h` | every screen: panels, Home, Settings, idle, Claude and call overlays |
| `board.cpp` / `board.h` | display, touch (GT911) and I/O expander (CH422G) |
| `keys.cpp` / `keys.h` | USB keyboard and media keys |
| `panels_default.h` | built-in copy of `panels.json`, used until the app sends yours |
| `font_*.c`, `icon_*.c`, `logo_*.c`, `assets.h`, `icons_map.h` | generated fonts, icons and logos |
| `ArduinoJson.h` | bundled ArduinoJson 7 |

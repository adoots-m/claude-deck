// board.h - Hardware layer for the Waveshare ESP32-S3-Touch-LCD-5 (800x480)
//
// Talks to three things:
//   1. CH422G I/O expander (I2C)  -> backlight, LCD reset, touch reset, SD CS, DI0/DI1
//   2. ST7262 RGB LCD panel       -> esp_lcd RGB driver, frame buffer in PSRAM
//   3. GT911 touch controller     -> I2C, up to 5 points (we use the first)
//
// Pin numbers and LCD timings come from Waveshare's docs and the
// ESP32_Display_Panel board file for this exact board.
#pragma once
#include <Arduino.h>
#include "esp_lcd_panel_ops.h"

namespace board {

constexpr int LCD_W = 800;
constexpr int LCD_H = 480;

// Bring up I2C, expander, LCD and touch. Returns false if something failed;
// lastError() then says what.
bool begin();
const char *lastError();

// The RGB panel handle, used by the LVGL flush callback.
esp_lcd_panel_handle_t panel();

// Backlight on/off (CH422G EXIO2). Brightness control comes later.
void setBacklight(bool on);

// Read the first touch point. Returns true while a finger is down.
bool readTouch(uint16_t &x, uint16_t &y);

}  // namespace board

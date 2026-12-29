// board.cpp - Hardware layer for the Waveshare ESP32-S3-Touch-LCD-5 (800x480)
#include "board.h"
#include <Wire.h>
#include "esp_lcd_panel_rgb.h"

namespace board {

// ---------------------------------------------------------------- pins
constexpr int PIN_SDA = 8;
constexpr int PIN_SCL = 9;
constexpr int PIN_TP_INT = 4;

// ---------------------------------------------------------------- CH422G
// The CH422G has no register map: each "register" is its own I2C address,
// and you write one byte to it.
constexpr uint8_t CH_WR_SET = 0x24;  // mode: bit0 = IO0..7 are outputs
constexpr uint8_t CH_WR_IO  = 0x38;  // output levels of IO0..7 (EXIO0..7)
constexpr uint8_t CH_RD_IO  = 0x26;  // input levels of IO0..7

// EXIO bit numbers on this board
constexpr uint8_t EX_DI0     = 0;  // isolated digital input 0 (used later for buttons)
constexpr uint8_t EX_TP_RST  = 1;  // touch reset (active low)
constexpr uint8_t EX_BL      = 2;  // backlight enable (active high)
constexpr uint8_t EX_LCD_RST = 3;  // LCD reset (active low)
constexpr uint8_t EX_SD_CS   = 4;  // SD card chip select (active low, keep high)
constexpr uint8_t EX_DI1     = 5;  // isolated digital input 1

static uint8_t s_exio = 0xFF;  // shadow copy of the output register
static const char *s_err = "ok";
static esp_lcd_panel_handle_t s_panel = nullptr;

static bool chWrite(uint8_t addr, uint8_t val) {
  Wire.beginTransmission(addr);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

static bool exioSet(uint8_t bit, bool level) {
  if (level) s_exio |= (1 << bit);
  else       s_exio &= ~(1 << bit);
  return chWrite(CH_WR_IO, s_exio);
}

void setBacklight(bool on) { exioSet(EX_BL, on); }

// ---------------------------------------------------------------- GT911
static uint8_t s_gtAddr = 0x5D;

static bool gtRead(uint16_t reg, uint8_t *buf, size_t len) {
  Wire.beginTransmission(s_gtAddr);
  Wire.write(reg >> 8);
  Wire.write(reg & 0xFF);
  if (Wire.endTransmission() != 0) return false;
  if (Wire.requestFrom((int)s_gtAddr, (int)len) != (int)len) return false;
  for (size_t i = 0; i < len; i++) buf[i] = Wire.read();
  return true;
}

static bool gtWrite8(uint16_t reg, uint8_t val) {
  Wire.beginTransmission(s_gtAddr);
  Wire.write(reg >> 8);
  Wire.write(reg & 0xFF);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

static bool i2cPresent(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

bool readTouch(uint16_t &x, uint16_t &y) {
  static bool last = false;
  static uint16_t lx = 0, ly = 0;
  uint8_t status;
  if (!gtRead(0x814E, &status, 1)) return last;
  if (!(status & 0x80)) {        // no new data yet: keep last state
    x = lx; y = ly;
    return last;
  }
  uint8_t n = status & 0x0F;
  if (n > 0 && n <= 5) {
    uint8_t p[8];
    if (gtRead(0x814F, p, 8)) {  // track id, xL, xH, yL, yH, sizeL, sizeH, res
      lx = p[1] | (p[2] << 8);
      ly = p[3] | (p[4] << 8);
      if (lx >= LCD_W) lx = LCD_W - 1;
      if (ly >= LCD_H) ly = LCD_H - 1;
    }
    last = true;
  } else {
    last = false;
  }
  gtWrite8(0x814E, 0);           // tell GT911 we read the buffer
  x = lx; y = ly;
  return last;
}

// ---------------------------------------------------------------- LCD
static bool lcdBegin() {
  esp_lcd_rgb_panel_config_t cfg = {};
  cfg.clk_src = LCD_CLK_SRC_DEFAULT;
  cfg.timings.pclk_hz = 16 * 1000 * 1000;
  cfg.timings.h_res = LCD_W;
  cfg.timings.v_res = LCD_H;
  cfg.timings.hsync_pulse_width = 4;
  cfg.timings.hsync_back_porch = 8;
  cfg.timings.hsync_front_porch = 8;
  cfg.timings.vsync_pulse_width = 4;
  cfg.timings.vsync_back_porch = 8;
  cfg.timings.vsync_front_porch = 8;
  cfg.timings.flags.pclk_active_neg = 1;
  cfg.data_width = 16;                  // RGB565 over 16 data lines
  cfg.bits_per_pixel = 16;
  cfg.num_fbs = 1;
  cfg.bounce_buffer_size_px = LCD_W * 10;  // keeps PSRAM bandwidth from causing drift
  cfg.sram_trans_align = 8;
  cfg.psram_trans_align = 64;
  cfg.hsync_gpio_num = 46;
  cfg.vsync_gpio_num = 3;
  cfg.de_gpio_num = 5;
  cfg.pclk_gpio_num = 7;
  cfg.disp_gpio_num = -1;
  // Data lines D0..D15 = B3..B7, G2..G7, R3..R7
  const int data[16] = {14, 38, 18, 17, 10, 39, 0, 45, 48, 47, 21, 1, 2, 42, 41, 40};
  for (int i = 0; i < 16; i++) cfg.data_gpio_nums[i] = data[i];
  cfg.flags.fb_in_psram = 1;

  if (esp_lcd_new_rgb_panel(&cfg, &s_panel) != ESP_OK) return false;
  if (esp_lcd_panel_reset(s_panel) != ESP_OK) return false;
  if (esp_lcd_panel_init(s_panel) != ESP_OK) return false;
  return true;
}

esp_lcd_panel_handle_t panel() { return s_panel; }

// ---------------------------------------------------------------- begin
bool begin() {
  Wire.begin(PIN_SDA, PIN_SCL, 400000);

  // 1. Expander: all EXIO pins as outputs, everything high (inactive)
  if (!chWrite(CH_WR_SET, 0x01)) { s_err = "CH422G expander not responding"; return false; }
  s_exio = 0xFF;
  s_exio &= ~(1 << EX_BL);           // backlight off until the screen has content
  chWrite(CH_WR_IO, s_exio);

  // 2. Reset the LCD
  exioSet(EX_LCD_RST, 0); delay(10);
  exioSet(EX_LCD_RST, 1); delay(100);

  // 3. Reset the touch controller. Holding INT low during reset selects
  //    I2C address 0x5D.
  pinMode(PIN_TP_INT, OUTPUT);
  digitalWrite(PIN_TP_INT, LOW);
  delay(10);
  exioSet(EX_TP_RST, 0); delay(100);
  exioSet(EX_TP_RST, 1); delay(200);
  pinMode(PIN_TP_INT, INPUT);
  delay(50);
  if (i2cPresent(0x5D))      s_gtAddr = 0x5D;
  else if (i2cPresent(0x14)) s_gtAddr = 0x14;
  else { s_err = "GT911 touch not found"; }  // keep going: screen still useful

  // 4. Start the RGB panel
  if (!lcdBegin()) { s_err = "RGB LCD init failed"; return false; }
  return true;
}

const char *lastError() { return s_err; }

}  // namespace board

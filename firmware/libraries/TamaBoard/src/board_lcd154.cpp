#include "board_lcd154.h"

#ifdef TAMA_BOARD_LCD154
#include <driver/gpio.h>

#include <algorithm>

#include "TamaBoard.h"
#include "board_loading.h"

namespace {
constexpr int LCD_W = 240, LCD_H = 240, SHRINK = 2;
constexpr int32_t LCD_SPI_HZ = 40000000;  // a whole picture is ~23 ms at this rate (Waveshare's examples run it so)
constexpr uint32_t BACKLIGHT_HZ = 20000;  // above hearing
constexpr uint8_t BACKLIGHT_BITS = 8;

// Its controller has room for 240x320: turned 180 degrees the picture starts 80 rows further down (row offset 2).
class Panel : public Arduino_ST7789 {
 public:
  using Arduino_ST7789::Arduino_ST7789;

 protected:
  void tftInit() override {
    if (!boardPanelKeepPicture())  // the loading screen stays up through a switch, as on the 2.16 (board_panel.h)
      Arduino_ST7789::tftInit();
  }
};

Arduino_DataBus *bus = new Arduino_ESP32SPI(LCD_DC, LCD_CS, LCD_SCLK, LCD_MOSI, GFX_NOT_DEFINED, FSPI);
Panel *lcd = new Panel(bus, LCD_RESET, 0, true /* colours inverted, as Waveshare's examples */, LCD_W, LCD_H, 0, 0, 0, 80);
constexpr int PUSH_ROWS = 8;  // LCD rows collected before one push (each push costs an address-window setup)
uint16_t rows[LCD_W * PUSH_ROWS];
}  // namespace

bool Lcd154Panel::begin(int32_t) {
  ledcAttach(LCD_BL, BACKLIGHT_HZ, BACKLIGHT_BITS);
  // Dark until the app sets its brightness: whatever the LCD holds at power-on is not shown. With a loading screen kept through a restart
  // the light goes on as it was (boardLoadingBeforeRestart may hold the pin on until here).
  level = boardPanelKeepPicture() ? boardLoadingState.light : 0;
  applyLight();
  delay(1);  // the PWM runs before the pin is let go
  gpio_hold_dis((gpio_num_t)LCD_BL);
  if (!lcd->begin(LCD_SPI_HZ))
    return false;
  lcd->setTextWrap(false);
  return true;
}

void Lcd154Panel::displayOn() {
  // Without the driver's own waits (240 ms): the LCD takes commands 5 ms after sleep-out.
  bus->sendCommand(ST7789_SLPOUT);
  delay(5);
  bus->sendCommand(ST7789_DISPON);
  asleep = false;
  applyLight();
}

void Lcd154Panel::applyLight() {
  ledcWrite(LCD_BL, asleep || allBlack ? 0 : level);
}

void Lcd154Panel::lightOutWhileBlack() {
  allBlack = true;
  applyLight();
}

// Something was drawn: after lightOutWhileBlack the light comes back unless it was black too.
void Lcd154Panel::drawn(bool black) {
  if (allBlack && !black) {
    allBlack = false;
    applyLight();
  }
}

void Lcd154Panel::displayOff() {
  ledcWrite(LCD_BL, 0);
  asleep = true;
  bus->sendCommand(ST7789_DISPOFF);
  bus->sendCommand(ST7789_SLPIN);
}

void Lcd154Panel::setBrightness(uint8_t value) {
  level = value;
  applyLight();
}

void Lcd154Panel::setFlipped(bool flipped) {
  lcd->setRotation(flipped ? 0 : 2);  // the default way up is the controller's rotation 2 (the first flash was upside down)
}

void Lcd154Panel::applyDirection() {
  setFlipped(boardRotationFlipped());
}

void Lcd154Panel::pushPixels(int x, int y, int w, int h, const uint16_t *pixels) {
  lcd->draw16bitRGBBitmap(x, y, (uint16_t *)pixels, w, h);
  if (allBlack)
    drawn(std::all_of(pixels, pixels + w * h, [](uint16_t c) { return c == 0; }));
}

void Lcd154Panel::fillScreen(uint16_t colour) {
  lcd->fillScreen(colour);
  drawn(colour == 0);
}

// Every LCD pixel the rectangle touches.
void Lcd154Panel::fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t colour) {
  if (w <= 0 || h <= 0)
    return;
  const int x0 = max(0, x / SHRINK), x1 = min(LCD_W - 1, (x + w - 1) / SHRINK);
  const int y0 = max(0, y / SHRINK), y1 = min(LCD_H - 1, (y + h - 1) / SHRINK);
  if (x0 <= x1 && y0 <= y1) {
    lcd->fillRect(x0, y0, x1 - x0 + 1, y1 - y0 + 1, colour);
    drawn(colour == 0);
  }
}

// Each LCD pixel the bitmap touches gets the average of the panel pixels of its 2x2 block that the bitmap covers.
void Lcd154Panel::draw16bitRGBBitmap(int16_t x, int16_t y, const uint16_t *bitmap, int16_t w, int16_t h) {
  if (w <= 0 || h <= 0)
    return;
  const int tx0 = max(0, x / SHRINK), tx1 = min(LCD_W - 1, (x + w - 1) / SHRINK);
  const int ty0 = max(0, y / SHRINK), ty1 = min(LCD_H - 1, (y + h - 1) / SHRINK);
  if (tx0 > tx1 || ty0 > ty1)
    return;
  const int n = tx1 - tx0 + 1;
  int pushTop = ty0, filled = 0;  // rows waiting in `rows`, starting at LCD row pushTop
  for (int ty = ty0; ty <= ty1; ty++) {
    const int ry0 = max(ty * SHRINK, (int)y), ry1 = min(ty * SHRINK + SHRINK, y + h);
    uint16_t *out = rows + filled * n;
    for (int tx = tx0; tx <= tx1; tx++) {
      const int rx0 = max(tx * SHRINK, (int)x), rx1 = min(tx * SHRINK + SHRINK, x + w);
      uint32_t r = 0, g = 0, b = 0, count = 0;
      for (int py = ry0; py < ry1; py++) {
        const uint16_t *p = bitmap + (size_t)(py - y) * w + (rx0 - x);
        for (int i = 0; i < rx1 - rx0; i++) {
          const uint16_t c = p[i];
          r += c >> 11;
          g += (c >> 5) & 0x3F;
          b += c & 0x1F;
          count++;
        }
      }
      *out++ = (uint16_t)(((r / count) << 11) | ((g / count) << 5) | (b / count));
    }
    if (++filled == PUSH_ROWS || ty == ty1) {
      lcd->draw16bitRGBBitmap(tx0, pushTop, rows, n, filled);
      if (allBlack)
        drawn(std::all_of(rows, rows + n * filled, [](uint16_t c) { return c == 0; }));
      pushTop = ty + 1;
      filled = 0;
    }
  }
}

void Lcd154Panel::setCursor(int16_t x, int16_t y) {
  lcd->setCursor(x / SHRINK, y / SHRINK);
}
void Lcd154Panel::setTextColor(uint16_t colour) {
  lcd->setTextColor(colour);
}
void Lcd154Panel::setTextSize(uint8_t size) {
  lcd->setTextSize(size > 1 ? size / SHRINK : 1);
}
size_t Lcd154Panel::write(uint8_t c) {
  drawn(false);
  return lcd->write(c);
}
#endif

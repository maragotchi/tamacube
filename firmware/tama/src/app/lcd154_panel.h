// The Waveshare ESP32-S3-Touch-LCD-1.54's screen (TAMA_BOARD_LCD154): a 240x240 ST7789 LCD with a backlight on a PWM pin.
//
// The rest of the app keeps drawing for the 2.16's 480x480 panel. This class takes those drawing calls and halves them: each LCD pixel
// is the average of a 2x2 block. Everything the app draws already starts on an even row and column with an even size (the 2.16's panel
// writes 2 x 2 pixels and ignores anything else), so blocks are always whole. Text from print() is drawn in the LCD's own font at half
// the asked size. The brightness is the backlight's: an LCD keeps its backlight on while it shows black, so display off also puts it out.
#pragma once
#ifdef TAMA_BOARD_LCD154
#include <Arduino_GFX_Library.h>

class Lcd154Panel : public Print {
 public:
  bool begin();
  void displayOn();   // out of sleep, backlight back at the brightness last set
  void displayOff();  // backlight out, then the LCD asleep
  void setBrightness(uint8_t level);
  void setFlipped(bool flipped);  // the picture turned 180 degrees
  int16_t width() const { return 480; }
  void fillScreen(uint16_t colour);
  void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t colour);
  void draw16bitRGBBitmap(int16_t x, int16_t y, const uint16_t *bitmap, int16_t w, int16_t h);
  void setCursor(int16_t x, int16_t y);
  void setTextColor(uint16_t colour);
  void setTextSize(uint8_t size);
  size_t write(uint8_t c) override;

 private:
  uint8_t level = 0;
  bool asleep = false;
};
#endif

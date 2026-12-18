#pragma once
#include "Arduino.h"

class LiquidCrystal_I2C {
  uint8_t addr, col = 0, row = 0;
 public:
  LiquidCrystal_I2C(uint8_t a, uint8_t, uint8_t) : addr(a) {}
  void init() { clear(); }
  void backlight() {}
  void clear() { memset(sim().lcd, ' ', sizeof sim().lcd); col = row = 0; }
  void createChar(uint8_t i, uint8_t m[]) { memcpy(sim().cgram[i & 7], m, 8); }
  void setCursor(uint8_t c, uint8_t r) { col = c; row = r; }
  size_t write(uint8_t ch) {
    sim().us += 1800;  // ~one character over a 100 kHz PCF8574
    if (row < 2 && col < 16) sim().lcd[row][col] = ch;
    col++;
    return 1;
  }
};

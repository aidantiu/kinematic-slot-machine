// I2C bus with an LCD backpack (acks only; drawing goes through the LCD mock)
// and an AT24C256 at 0x50: page writes, 5 ms write cycle with NACK while busy.
#pragma once
#include "Arduino.h"
#include <vector>

struct WireMock {
  uint8_t addr = 0;
  std::vector<uint8_t> tx;
  std::vector<uint8_t> rx;
  size_t rxPos = 0;
  uint16_t ptr = 0;

  void begin() {}
  void setClock(long) {}
  bool extReady() { return sim().mem->extPresent && sim().us >= sim().extBusyUntil; }
  void beginTransmission(uint8_t a) { addr = a; tx.clear(); }
  size_t write(uint8_t b) { tx.push_back(b); return 1; }
  size_t write(const uint8_t *b, size_t n) { tx.insert(tx.end(), b, b + n); return n; }
  uint8_t endTransmission() {
    sim().us += 100 * (tx.size() + 1);  // 100 kHz bus
    if (addr == 0x50) {
      if (!extReady()) return 2;
      if (tx.size() >= 2) ptr = (uint16_t)((tx[0] << 8) | tx[1]) & 0x7FFF;
      if (tx.size() > 2) {
        uint16_t page = ptr & ~63;
        for (size_t i = 2; i < tx.size(); i++) {
          sim().spendWrite();
          sim().mem->ext[page | ((ptr + i - 2) & 63)] = tx[i];
          sim().extBytesWritten++;
        }
        sim().extBusyUntil = sim().us + 5000;
      }
      return 0;
    }
    if (sim().lcdPresent && addr == sim().lcdAddr) return 0;
    return 2;
  }
  uint8_t requestFrom(uint8_t a, uint8_t n) {
    rx.clear();
    rxPos = 0;
    if (a != 0x50 || !extReady()) return 0;
    sim().us += 100 * (n + 1);
    for (uint8_t i = 0; i < n; i++) rx.push_back(sim().mem->ext[(ptr++) & 0x7FFF]);
    return n;
  }
  int available() { return (int)(rx.size() - rxPos); }
  int read() { return rxPos < rx.size() ? rx[rxPos++] : -1; }
};
inline WireMock Wire;

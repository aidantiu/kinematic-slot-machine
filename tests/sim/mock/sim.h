// Simulated hardware shared by the mocks. EEPROM contents live in shared
// memory so they survive a simulated power cut (the board runs in a forked child).
#pragma once
#include <cstdint>
#include <deque>
#include <string>
#include <stdexcept>

struct PowerCut : std::runtime_error { PowerCut() : std::runtime_error("power cut") {} };

struct Memories {
  uint8_t eeprom[1024];
  uint8_t ext[32768];
  bool extPresent;
};

struct Sim {
  uint64_t us = 0;
  int lever = 0;
  uint8_t pins[20] = {0};
  unsigned lastTone = 0, toneCount = 0;
  std::deque<char> serialIn;
  std::string serialOut;
  std::deque<std::pair<char, uint8_t>> keyEvents;  // key, 1 = pressed, 2 = hold
  uint8_t lcd[2][16];
  uint8_t cgram[8][8];
  bool lcdPresent = true;
  uint8_t lcdAddr = 0x27;
  Memories *mem = nullptr;
  long writeBudget = -1;   // bytes the EEPROMs may still write before power is cut; -1 = unlimited
  uint64_t extBusyUntil = 0;
  uint32_t extBytesWritten = 0, intBytesWritten = 0;

  void spendWrite() {
    if (writeBudget == 0) throw PowerCut();
    if (writeBudget > 0) writeBudget--;
  }
};
inline Sim &sim() { static Sim s; return s; }

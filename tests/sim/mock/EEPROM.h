#pragma once
#include "Arduino.h"

struct EEPROMMock {
  uint8_t read(int a) { return sim().mem->eeprom[a]; }
  void write(int a, uint8_t v) {
    sim().spendWrite();
    sim().us += 3300;  // ATmega328P EEPROM byte write
    sim().mem->eeprom[a] = v;
    sim().intBytesWritten++;
  }
  void update(int a, uint8_t v) { if (read(a) != v) write(a, v); }
};
inline EEPROMMock EEPROM;

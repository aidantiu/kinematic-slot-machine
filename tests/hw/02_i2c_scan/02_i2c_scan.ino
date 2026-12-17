// Build step 3: I2C scan. Expect the LCD at 0x27 or 0x3F and the AT24C256 at
// 0x50. When 0x50 answers, a 16-byte write/read-back test runs on the last
// page of the chip (the firmware does not use it).
#include <Wire.h>

const uint8_t EXT_ADDR = 0x50;
const uint16_t TEST_ADDR = 0x8000 - 16;

bool present(uint8_t a) {
  Wire.beginTransmission(a);
  return Wire.endTransmission() == 0;
}

void eepromTest() {
  uint8_t out[16], in[16];
  for (uint8_t i = 0; i < 16; i++) out[i] = (uint8_t)(micros() >> 2) + i * 37;
  Wire.beginTransmission(EXT_ADDR);
  Wire.write((uint8_t)(TEST_ADDR >> 8));
  Wire.write((uint8_t)TEST_ADDR);
  Wire.write(out, 16);
  Wire.endTransmission();
  uint32_t t0 = millis();
  while (!present(EXT_ADDR) && millis() - t0 < 20) {}
  Wire.beginTransmission(EXT_ADDR);
  Wire.write((uint8_t)(TEST_ADDR >> 8));
  Wire.write((uint8_t)TEST_ADDR);
  Wire.endTransmission();
  Wire.requestFrom(EXT_ADDR, (uint8_t)16);
  for (uint8_t i = 0; i < 16; i++) in[i] = Wire.available() ? Wire.read() : ~out[i];
  Serial.println(memcmp(in, out, 16) == 0 ? F("AT24C256 read-back OK") : F("AT24C256 read-back FAILED"));
}

void setup() {
  Serial.begin(115200);
  Wire.begin();
  delay(200);
  Serial.println(F("Scanning I2C..."));
  uint8_t found = 0;
  for (uint8_t a = 1; a < 127; a++) {
    if (!present(a)) continue;
    found++;
    Serial.print(F("  0x")); Serial.print(a, HEX);
    if (a == 0x27 || a == 0x3F) Serial.print(F("  <- LCD backpack"));
    if (a == EXT_ADDR) Serial.print(F("  <- AT24C256"));
    Serial.println();
  }
  if (!found) Serial.println(F("  nothing found: check SDA=A4, SCL=A5, 5V and GND"));
  if (present(EXT_ADDR)) eepromTest();
  else Serial.println(F("AT24C256 missing: check its A0-A2 jumpers are all low (address 0x50)"));
}

void loop() {}

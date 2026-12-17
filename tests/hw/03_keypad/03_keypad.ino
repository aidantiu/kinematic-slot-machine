// Build step 4: keypad. Press every key; each should print the label printed on
// it. If labels come out shuffled, reorder ROW_PINS / COL_PINS here until they
// match, then copy the same arrays into SlotMachine.ino.
#include <Keypad.h>

byte ROW_PINS[4] = {2, 3, 4, 5};
byte COL_PINS[4] = {6, 7, 8, 9};
char KEYMAP[4][4] = {
  {'1', '2', '3', 'A'},
  {'4', '5', '6', 'B'},
  {'7', '8', '9', 'C'},
  {'*', '0', '#', 'D'},
};
Keypad keypad(makeKeymap(KEYMAP), ROW_PINS, COL_PINS, 4, 4);
uint16_t seen = 0;

void setup() {
  Serial.begin(115200);
  Serial.println(F("Press all 16 keys"));
}

void loop() {
  char k = keypad.getKey();
  if (!k) return;
  for (uint8_t r = 0; r < 4; r++)
    for (uint8_t c = 0; c < 4; c++)
      if (KEYMAP[r][c] == k) {
        seen |= 1u << (r * 4 + c);
        Serial.print(F("key ")); Serial.print(k);
        Serial.print(F("  row pin D")); Serial.print(ROW_PINS[r]);
        Serial.print(F("  col pin D")); Serial.println(COL_PINS[c]);
      }
  if (seen == 0xFFFF) { Serial.println(F("All 16 keys seen.")); seen = 0; }
}

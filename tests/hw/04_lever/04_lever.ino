// Build step 5: lever potentiometer. Prints raw reading, distance from rest and
// a bar graph. With the lever at rest at reset, pull slowly then fast:
//  - the reading must RISE when pulled (otherwise set LEVER_INVERT = true),
//  - note the largest "delta" a full pull reaches; set LEVER_END_DELTA in
//    SlotMachine.ino to about 80 % of it,
//  - the printed speed (counts/s) for slow and fast pulls sets SPEED_MIN/MAX.
const uint8_t PIN_LEVER = A0;
const int START_DELTA = 60;
const int END_DELTA = 400; // keep equal to LEVER_END_DELTA in the firmware

int rest;
int peak = 0;
bool moving = false;
uint32_t t0;

int readLever() {
  int v = 0;
  for (uint8_t i = 0; i < 4; i++) v += analogRead(PIN_LEVER);
  return v >> 2;
}

void setup() {
  Serial.begin(115200);
  long sum = 0;
  for (uint8_t i = 0; i < 32; i++) sum += readLever();
  rest = sum / 32;
  Serial.print(F("rest = ")); Serial.println(rest);
}

void loop() {
  static uint32_t printAt = 0;
  int v = readLever();
  int d = v - rest;
  if (d > peak) peak = d;
  if (!moving && d > START_DELTA) { moving = true; t0 = micros(); }
  if (moving && d >= END_DELTA) {
    float speed = (END_DELTA - START_DELTA) * 1e6f / (micros() - t0);
    Serial.print(F(">>> full pull, speed = ")); Serial.print(speed, 0); Serial.println(F(" counts/s"));
    moving = false;
  }
  if (moving && d < START_DELTA / 2) {
    Serial.print(F(">>> pull stopped short, peak delta = ")); Serial.println(peak);
    moving = false;
  }
  if (d < 20) peak = 0;
  if (millis() >= printAt) {
    printAt = millis() + 100;
    Serial.print(F("raw ")); Serial.print(v);
    Serial.print(F("  delta ")); Serial.print(d);
    Serial.print(F("  |"));
    for (int i = 0; i < v / 32; i++) Serial.print('#');
    Serial.println();
  }
}

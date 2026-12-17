// Build step 2: LEDs and buzzer. Green and red blink alternately and the buzzer
// plays a rising beep each cycle. Nothing happens? Check LED polarity (long leg
// to the resistor side of the pin) and the buzzer ground.
const uint8_t PIN_BUZZER = 10, PIN_LED_GREEN = 11, PIN_LED_RED = 12;

void setup() {
  pinMode(PIN_LED_GREEN, OUTPUT);
  pinMode(PIN_LED_RED, OUTPUT);
  Serial.begin(115200);
  Serial.println(F("LED + buzzer test: green, red, beep"));
}

void loop() {
  static uint16_t f = 400;
  digitalWrite(PIN_LED_GREEN, HIGH);
  digitalWrite(PIN_LED_RED, LOW);
  Serial.println(F("green"));
  delay(500);
  digitalWrite(PIN_LED_GREEN, LOW);
  digitalWrite(PIN_LED_RED, HIGH);
  Serial.println(F("red"));
  delay(500);
  digitalWrite(PIN_LED_RED, LOW);
  tone(PIN_BUZZER, f, 200);
  Serial.print(F("beep ")); Serial.println(f);
  f = f >= 2000 ? 400 : f + 200;
  delay(500);
}

/*
  Kinematic Arduino Slot Machine - firmware v3
  CMPE 403, Activity 12. Arduino Uno R3.

  Libraries: Keypad (Mark Stanley, Alexander Brevig), LiquidCrystal I2C (Frank de Brabander).

  Pinout
    A0      lever potentiometer wiper
    A1      floating (RNG noise)
    A4/A5   I2C: LCD backpack (0x27 or 0x3F, auto-detected) + AT24C256 (0x50)
    D2..D5  keypad rows      D6..D9 keypad columns
    D10     passive buzzer   D11 green LED   D12 red LED
    D0/D1   Serial logging, 115200 baud

  Keys
    0-9  digits        *  delete / mute (playing) / no      #  enter / yes
    A    bet 10        B  bet 50        C  bet 100          D  quit (two confirmations)
    hold # on the playing screen: 100-spin diagnostic, CSV on Serial

  Serial commands (newline terminated): help, diag [n], dump, bench [n],
  stress, lever, resetpw <id>, wipe YES
*/
#include <stdarg.h>
#include <Wire.h>
#include <EEPROM.h>
#include <Keypad.h>
#include <LiquidCrystal_I2C.h>
#include "game.h"
#include "types.h"

// ================================================================ configuration
const uint8_t PIN_LEVER = A0;
const uint8_t PIN_NOISE = A1;
const uint8_t PIN_BUZZER = 10;
const uint8_t PIN_LED_GREEN = 11;
const uint8_t PIN_LED_RED = 12;

// Keypad ribbon order differs between keypads: if keys come out wrong,
// reorder these two arrays (tests/hw/03_keypad prints what each key reads as).
byte ROW_PINS[4] = {2, 3, 4, 5};
byte COL_PINS[4] = {6, 7, 8, 9};
char KEYMAP[4][4] = {
  {'1', '2', '3', 'A'},
  {'4', '5', '6', 'B'},
  {'7', '8', '9', 'C'},
  {'*', '0', '#', 'D'},
};

// Lever tuning (tests/hw/04_lever shows the live numbers to pick these).
const bool     LEVER_INVERT      = false; // true if the reading falls when pulled
const int      LEVER_START_DELTA = 60;    // counts above rest where timing starts
const int      LEVER_END_DELTA   = 400;   // counts above rest that count as a full pull (sensitivity)
const int      LEVER_ARM_DELTA   = 30;    // lever must return this close to rest to re-arm
const uint16_t LEVER_TIMEOUT_MS  = 1500;  // slower than this is "PULL HARDER"
const float    SPEED_MIN = 300.0f;        // counts/s; below this is "PULL HARDER"
const float    SPEED_MAX = 4000.0f;       // counts/s; at or above this the reels start at V0_MAX
const float    V0_MIN = 12.0f;            // reel start speed, symbols/s
const float    V0_MAX = 40.0f;
const float    FRICTION = 11.0f;          // symbols/s^2 for the left reel
const float    FRICTION_STEP = 0.2f;      // each reel to the right has 20 % less friction, so they lock left to right

// Game
const uint8_t  MAX_USERS = 16;            // 16 x 16-byte records
const uint32_t START_CREDITS = 1000;
const uint32_t REFILL_CREDITS = 1000;     // granted when a player cannot cover the smallest bet; 0 disables
const uint32_t MAX_CREDITS = 9999999;     // fits the LCD
const uint16_t BET_A = 10, BET_B = 50, BET_C = 100;
const uint8_t  MAX_TRIES = 3;
const uint16_t LOCKOUT_MS = 15000;
const uint16_t DIAG_SPINS = 100;
const uint16_t STRESS_ID = 9999;          // account used by the power-cut stress test

const uint8_t  EXT_ADDR = 0x50;
const uint16_t BENCH_INT_ADDR = 1024 - 16;   // scratch record, clear of user slots
const uint16_t BENCH_EXT_ADDR = 0x8000 - 16;

// ================================================================ hardware objects
Keypad keypad(makeKeymap(KEYMAP), ROW_PINS, COL_PINS, 4, 4);
LiquidCrystal_I2C lcd27(0x27, 16, 2);
LiquidCrystal_I2C lcd3F(0x3F, 16, 2);
LiquidCrystal_I2C *lcd = nullptr;
bool extOk = false;
Rng rng;

// ================================================================ custom characters
enum : uint8_t { CH_BULB_ON = 5, CH_BULB_OFF = 6, CH_HEART = 7 };
// Index 0..4 match Symbol: Seven, Diamond, Bell, Cherry, Bar.
const uint8_t GLYPHS[8][8] PROGMEM = {
  {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08, 0x00}, // seven
  {0x00, 0x04, 0x0E, 0x1F, 0x0E, 0x04, 0x00, 0x00}, // diamond
  {0x04, 0x0E, 0x0E, 0x0E, 0x1F, 0x00, 0x04, 0x00}, // bell
  {0x01, 0x02, 0x05, 0x09, 0x1B, 0x1B, 0x00, 0x00}, // cherry
  {0x00, 0x1F, 0x1F, 0x00, 0x1F, 0x1F, 0x00, 0x00}, // bar
  {0x0E, 0x1F, 0x1F, 0x1F, 0x0E, 0x04, 0x00, 0x00}, // bulb on
  {0x0E, 0x11, 0x11, 0x11, 0x0E, 0x04, 0x00, 0x00}, // bulb off
  {0x00, 0x0A, 0x1F, 0x1F, 0x0E, 0x04, 0x00, 0x00}, // heart
};
const char *const SYMBOL_NAME[SYM_COUNT] = {"SEVEN", "DIAMOND", "BELL", "CHERRY", "BAR"};

// ================================================================ LCD frame buffer
// Screens draw into fb; lcdFlush() sends only the cells that changed, which
// keeps I2C traffic low enough for smooth reel animation.
char fb[2][16];
char shown[2][16];

void fbClear() { memset(fb, ' ', sizeof fb); }

void fbPut(uint8_t col, uint8_t row, const char *s) {
  while (*s && col < 16) fb[row][col++] = *s++;
}

// printf-style line from a PSTR format; pads (or centers) to 16 columns.
void fbLine(uint8_t row, bool center, PGM_P fmt, ...) {
  char buf[17];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf_P(buf, sizeof buf, fmt, ap);
  va_end(ap);
  uint8_t len = strlen(buf);
  memset(fb[row], ' ', 16);
  fbPut(center ? (16 - len) / 2 : 0, row, buf);
}

void lcdFlush() {
  if (!lcd) return;
  for (uint8_t r = 0; r < 2; r++) {
    int8_t cursor = -1;
    for (uint8_t c = 0; c < 16; c++) {
      if (fb[r][c] == shown[r][c]) continue;
      if (cursor != (int8_t)c) lcd->setCursor(c, r);
      lcd->write((uint8_t)fb[r][c]);
      shown[r][c] = fb[r][c];
      cursor = c + 1;
    }
  }
}

// ================================================================ sound
const Note TUNE_LOGIN[] PROGMEM = {
  {659, 300}, {784, 300}, {1047, 600}, {0, 200}, {880, 300}, {784, 300}, {659, 600}, {0, 200},
  {587, 300}, {659, 300}, {784, 300}, {659, 300}, {523, 600}, {0, 1500},
};
const Note TUNE_PLAY[] PROGMEM = {
  {523, 120}, {659, 120}, {784, 120}, {1047, 120}, {784, 120}, {659, 120}, {0, 120},
  {587, 120}, {698, 120}, {880, 120}, {1175, 120}, {880, 120}, {698, 120}, {0, 120},
  {659, 120}, {784, 120}, {1047, 240}, {784, 120}, {1047, 240}, {0, 1200},
};
const Note JINGLE_WIN[] PROGMEM = {{523, 100}, {659, 100}, {784, 100}, {1047, 300}};
const Note JINGLE_JACKPOT[] PROGMEM = {
  {784, 90}, {1047, 90}, {784, 90}, {1047, 90}, {1319, 90}, {1568, 90}, {1319, 90}, {1568, 90}, {2093, 500},
};
const Note JINGLE_LOSE[] PROGMEM = {{392, 200}, {330, 200}, {262, 400}};
#define TRACK(t) t, (uint8_t)(sizeof(t) / sizeof(Note))

struct Player {
  const Note *track = nullptr;
  uint8_t len = 0, idx = 0;
  bool loop = false, active = false;
  uint32_t nextAt = 0;
} music;
uint32_t sfxUntil = 0;
bool muted = false;

void musicPlay(const Note *track, uint8_t len, bool loop) {
  music.track = track;
  music.len = len;
  music.idx = 0;
  music.loop = loop;
  music.active = true;
  music.nextAt = millis();
}
void musicStop() {
  music.active = false;
  noTone(PIN_BUZZER);
}
void sfx(uint16_t f, uint16_t ms) {
  if (muted) return;
  tone(PIN_BUZZER, f, ms);
  sfxUntil = millis() + ms;
}
void soundUpdate(uint32_t now) {
  if (!music.active || (int32_t)(now - sfxUntil) < 0 || (int32_t)(now - music.nextAt) < 0) return;
  if (music.idx >= music.len) {
    if (!music.loop) { music.active = false; return; }
    music.idx = 0;
  }
  uint16_t f = pgm_read_word(&music.track[music.idx].f);
  uint16_t ms = pgm_read_word(&music.track[music.idx].ms);
  if (f && !muted) tone(PIN_BUZZER, f, ms * 9 / 10);
  else noTone(PIN_BUZZER);
  music.nextAt = now + ms;
  music.idx++;
}

// ================================================================ LEDs
LedMode ledMode = LED_OFF;
uint32_t ledUntil = 0;

void ledSet(LedMode m, uint16_t ms) {
  ledMode = m;
  ledUntil = millis() + ms;
}
void ledUpdate(uint32_t now) {
  if (ledMode != LED_OFF && (int32_t)(now - ledUntil) >= 0) ledMode = LED_OFF;
  bool phase = (now / 125) & 1;
  digitalWrite(PIN_LED_GREEN, (ledMode == LED_GREEN_BLINK && phase) || (ledMode == LED_ALTERNATE && phase));
  digitalWrite(PIN_LED_RED, (ledMode == LED_RED_BLINK && phase) || (ledMode == LED_ALTERNATE && !phase));
}

// ================================================================ memory (internal EEPROM + AT24C256)
bool extProbe() {
  Wire.beginTransmission(EXT_ADDR);
  return Wire.endTransmission() == 0;
}
bool extRead(uint16_t addr, uint8_t *buf, uint8_t n) {
  Wire.beginTransmission(EXT_ADDR);
  Wire.write((uint8_t)(addr >> 8));
  Wire.write((uint8_t)addr);
  if (Wire.endTransmission() != 0) return false;
  if (Wire.requestFrom(EXT_ADDR, n) != n) return false;
  for (uint8_t i = 0; i < n; i++) buf[i] = Wire.read();
  return true;
}
// n <= 16 and addr 16-byte aligned, so a write never crosses a 64-byte page.
bool extWrite(uint16_t addr, const uint8_t *buf, uint8_t n) {
  Wire.beginTransmission(EXT_ADDR);
  Wire.write((uint8_t)(addr >> 8));
  Wire.write((uint8_t)addr);
  Wire.write(buf, n);
  if (Wire.endTransmission() != 0) return false;
  uint32_t t0 = millis();
  while (!extProbe()) {          // ACK polling: the chip NACKs until its write cycle ends
    if (millis() - t0 > 20) return false;
  }
  return true;
}
void intRead(uint16_t addr, uint8_t *buf, uint8_t n) {
  for (uint8_t i = 0; i < n; i++) buf[i] = EEPROM.read(addr + i);
}
void intWrite(uint16_t addr, const uint8_t *buf, uint8_t n) {
  for (uint8_t i = 0; i < n; i++) EEPROM.update(addr + i, buf[i]);
}

bool readCopy(uint8_t slot, bool external, UserRecord &r) {
  uint16_t addr = slot * sizeof(UserRecord);
  if (external) {
    if (!extOk || !extRead(addr, (uint8_t *)&r, sizeof r)) return false;
  } else {
    intRead(addr, (uint8_t *)&r, sizeof r);
  }
  return recordValid(r);
}
bool readBest(uint8_t slot, UserRecord &r) {
  UserRecord a, b;
  bool va = readCopy(slot, false, a);
  bool vb = readCopy(slot, true, b);
  if (va && (!vb || !counterNewer(b.counter, a.counter))) { r = a; return true; }
  if (vb) { r = b; return true; }
  return false;
}

// Internal copy first, external second: a power cut tears at most one copy,
// and the other still passes its checksum on the next boot.
void writeSlot(uint8_t slot, UserRecord &r, bool log) {
  r.magic = RECORD_MAGIC;
  r.counter++;
  r.checksum = recordChecksum(r);
  uint16_t addr = slot * sizeof(UserRecord);
  uint32_t t0 = micros();
  intWrite(addr, (const uint8_t *)&r, sizeof r);
  uint32_t t1 = micros();
  bool ok = extOk && extWrite(addr, (const uint8_t *)&r, sizeof r);
  uint32_t t2 = micros();
  if (!log) return;
  Serial.print(F("SAVE,")); Serial.print(slot);
  Serial.print(','); Serial.print(r.id);
  Serial.print(','); Serial.print(r.counter);
  Serial.print(','); Serial.print(t1 - t0);
  Serial.print(','); Serial.print(ok ? (long)(t2 - t1) : -1L);
  Serial.println();
}

// Boot: compare both copies of every slot; the newer valid one repairs the other.
void syncMemories() {
  Serial.println(F("BOOT,slot,id,int_valid,ext_valid,int_counter,ext_counter,action"));
  for (uint8_t s = 0; s < MAX_USERS; s++) {
    UserRecord a, b;
    bool va = readCopy(s, false, a);
    bool vb = readCopy(s, true, b);
    if (!va && !vb) continue;
    uint16_t addr = s * sizeof(UserRecord);
    const __FlashStringHelper *action = F("OK");
    if (va && (!vb || counterNewer(a.counter, b.counter))) {
      if (extOk) { extWrite(addr, (const uint8_t *)&a, sizeof a); action = F("INT->EXT"); }
      else action = F("NO_EXT");
    } else if (vb && (!va || counterNewer(b.counter, a.counter))) {
      intWrite(addr, (const uint8_t *)&b, sizeof b);
      action = F("EXT->INT");
    } else if (memcmp(&a, &b, sizeof a) != 0) {
      extWrite(addr, (const uint8_t *)&a, sizeof a); // same counter, different data: keep internal
      action = F("INT->EXT");
    }
    const UserRecord &w = va ? a : b;
    Serial.print(F("BOOT,")); Serial.print(s);
    Serial.print(','); Serial.print(w.id);
    Serial.print(','); Serial.print(va);
    Serial.print(','); Serial.print(vb);
    Serial.print(','); Serial.print(va ? (long)a.counter : -1L);
    Serial.print(','); Serial.print(vb ? (long)b.counter : -1L);
    Serial.print(','); Serial.println(action);
  }
}

// Returns the slot holding id, or -1; freeSlot receives the first empty slot (or -1).
int8_t findUser(uint16_t id, int8_t &freeSlot, UserRecord &out) {
  freeSlot = -1;
  for (uint8_t s = 0; s < MAX_USERS; s++) {
    UserRecord r;
    if (readBest(s, r)) {
      if (r.id == id) { out = r; return s; }
    } else if (freeSlot < 0) {
      freeSlot = s;
    }
  }
  return -1;
}

// ================================================================ lever
int leverRest = 0;
int leverEnd = LEVER_END_DELTA;     // effective end delta after clamping to the ADC range
LeverPhase leverPhase = LP_WAIT_RETURN;
uint32_t leverT0 = 0, leverSampleAt = 0, leverDriftAt = 0;
float pullSpeed = 0;               // counts per second of the last pull
uint16_t pullMs = 0;               // time between the start and end thresholds
bool leverStream = false;

int leverRaw() {
  int v = 0;
  for (uint8_t i = 0; i < 4; i++) v += analogRead(PIN_LEVER);
  v >>= 2;
  return LEVER_INVERT ? 1023 - v : v;
}

void leverCalibrate() {
  long sum = 0;
  for (uint8_t i = 0; i < 32; i++) sum += leverRaw();
  leverRest = sum / 32;
  leverEnd = min(LEVER_END_DELTA, 1015 - leverRest);
  Serial.print(F("LEVER,rest,")); Serial.print(leverRest);
  Serial.print(F(",end_delta,")); Serial.println(leverEnd);
  if (leverEnd < LEVER_START_DELTA + 50)
    Serial.println(F("WARN,lever rest is too close to the top of the range; flip LEVER_INVERT or re-mount the pot"));
  leverPhase = LP_WAIT_RETURN;
}

LeverEvent leverUpdate(uint32_t now) {
  if ((int32_t)(now - leverSampleAt) < 0) return LEV_NONE;
  leverSampleAt = now + 2;
  int v = leverRaw();
  int d = v - leverRest;
  if (leverStream) {
    Serial.print(F("LEVER,")); Serial.print(now);
    Serial.print(','); Serial.print(v);
    Serial.print(','); Serial.println(d);
  }
  switch (leverPhase) {
    case LP_WAIT_RETURN:
      if (d < LEVER_ARM_DELTA) leverPhase = LP_ARMED;
      break;
    case LP_ARMED:
      // Follow slow drift of the rest position: at most 1 count per 100 ms, so
      // even a very slow pull is never absorbed into the rest value.
      if (d > -8 && d < 8 && d != 0 && (int32_t)(now - leverDriftAt) >= 0) {
        leverRest += d > 0 ? 1 : -1;
        leverDriftAt = now + 100;
      }
      if (d > LEVER_START_DELTA) {
        leverT0 = micros();
        leverPhase = LP_MOVING;
      }
      break;
    case LP_MOVING: {
      uint32_t dt = micros() - leverT0;
      if (d >= leverEnd) {
        leverPhase = LP_WAIT_RETURN;
        pullMs = dt / 1000;
        pullSpeed = (leverEnd - LEVER_START_DELTA) * 1e6f / (float)dt;
        rng.mix(dt);
        return pullSpeed < SPEED_MIN ? LEV_WEAK : LEV_PULL;
      }
      if (d < LEVER_START_DELTA / 2 || dt > LEVER_TIMEOUT_MS * 1000UL) {
        leverPhase = LP_WAIT_RETURN;
        return LEV_WEAK;
      }
      break;
    }
  }
  return LEV_NONE;
}

// ================================================================ application state
AppState state = S_LOGIN_ID;
AppState msgNext = S_LOGIN_ID;
uint32_t stateAt = 0, msgUntil = 0, lockUntil = 0, noticeUntil = 0;

UserRecord user;
int8_t userSlot = -1;
uint16_t bet = 0;
uint8_t failCount = 0;
uint16_t pendingPin = 0;
char entry[5];
uint8_t entryLen = 0;
char notice[17];

// spin
ReelMotion reels[3];
uint8_t result[3];
uint8_t lastIdx[3];
bool reelLocked[3];
uint32_t spinAt = 0, spinDoneAt = 0, lastTickAt = 0;
uint32_t payout = 0;
uint16_t diagRtpX10 = 0;
bool stressOn = false;
int8_t stressSlot = -1;
UserRecord stressRec;

void enterState(AppState s);

void entryReset() { entryLen = 0; entry[0] = 0; }
uint16_t entryValue() { return (uint16_t)atoi(entry); }

void showEntry(uint8_t row, PGM_P label, bool mask) {
  char shownEntry[5];
  for (uint8_t i = 0; i < 4; i++) shownEntry[i] = i < entryLen ? (mask ? '*' : entry[i]) : '_';
  shownEntry[4] = 0;
  char lbl[12];
  strncpy_P(lbl, label, sizeof lbl - 1);
  lbl[sizeof lbl - 1] = 0;
  fbLine(row, false, PSTR("%-11s %s"), lbl, shownEntry);
}

void message(PGM_P l0, PGM_P l1, uint16_t ms, AppState next) {
  fbClear();
  fbLine(0, true, l0);
  fbLine(1, true, l1);
  msgUntil = millis() + ms;
  msgNext = next;
  state = S_MESSAGE;
  stateAt = millis();
}

void setNotice(PGM_P text, uint16_t ms) {
  strncpy_P(notice, text, sizeof notice - 1);
  notice[sizeof notice - 1] = 0;
  noticeUntil = millis() + ms;
}

void saveUser() {
  if (userSlot >= 0) writeSlot(userSlot, user, true);
}

// ---------------------------------------------------------------- spin
void startSpin() {
  rng.mix(micros());
  rng.mix((uint32_t)(pullSpeed * 16));
  for (uint8_t i = 0; i < 3; i++) {
    uint8_t target = rng.below(STRIP_LEN);
    result[i] = REEL_STRIP[target];
    float frac = (pullSpeed - SPEED_MIN) / (SPEED_MAX - SPEED_MIN);
    frac = constrain(frac, 0.0f, 1.0f);
    float v0 = V0_MIN + frac * (V0_MAX - V0_MIN);
    reels[i].begin(v0, FRICTION * (1.0f - FRICTION_STEP * i), target);
    lastIdx[i] = reels[i].start;
    reelLocked[i] = false;
  }
  payout = payoutFor(result, bet);
  // Settle and save before the animation, so a power cut mid-spin cannot undo a loss.
  user.credits = min(user.credits - bet + payout, MAX_CREDITS);
  saveUser();
  enterState(S_SPIN);
}

const uint8_t REEL_COL[3] = {2, 7, 12};
bool isReelCol(uint8_t c) {
  for (uint8_t i = 0; i < 3; i++) if (c == REEL_COL[i] || c == REEL_COL[i] + 1) return true;
  return false;
}

// Layout: BB RR BBB RR BBB RR BB on both rows. Bulbs chase around the ring.
void drawSpin(uint32_t t, uint32_t now) {
  uint8_t phase = t / 90;
  bool done = spinDoneAt != 0;
  bool flash = done && payout > bet / 2 && ((now / 150) & 1);
  uint8_t k = 0;
  for (int8_t pass = 0; pass < 2; pass++) {
    for (uint8_t i = 0; i < 16; i++) {
      uint8_t c = pass == 0 ? i : 15 - i;
      if (isReelCol(c)) continue;
      bool on = done ? flash : ((k + phase) % 4 == 0);
      fb[pass][c] = on ? CH_BULB_ON : CH_BULB_OFF;
      k++;
    }
  }
  for (uint8_t i = 0; i < 3; i++) {
    uint8_t idx = reels[i].indexAt(t);
    uint8_t c = REEL_COL[i];
    if (reelLocked[i]) {
      uint8_t s = REEL_STRIP[idx];
      fb[0][c] = fb[0][c + 1] = fb[1][c] = fb[1][c + 1] = s;
    } else {
      uint8_t top = REEL_STRIP[(idx + 1) % STRIP_LEN];  // next symbol scrolls down onto the payline
      uint8_t bot = REEL_STRIP[idx];
      fb[0][c] = fb[0][c + 1] = top;
      fb[1][c] = fb[1][c + 1] = bot;
    }
  }
}

void logSpin(uint32_t spinMs) {
  Serial.print(F("SPIN,")); Serial.print(user.id);
  Serial.print(','); Serial.print(bet);
  Serial.print(','); Serial.print(pullSpeed, 1);
  Serial.print(','); Serial.print(pullMs);
  Serial.print(','); Serial.print(reels[0].v0, 2);
  Serial.print(','); Serial.print(spinMs);
  for (uint8_t i = 0; i < 3; i++) { Serial.print(','); Serial.print(SYMBOL_NAME[result[i]]); }
  Serial.print(','); Serial.print(payout);
  Serial.print(','); Serial.println(user.credits);
}

void updateSpin(uint32_t now) {
  uint32_t t = now - spinAt;
  for (uint8_t i = 0; i < 3; i++) {
    if (reelLocked[i]) continue;
    uint8_t idx = reels[i].indexAt(t);
    if (reels[i].locked(t)) {
      reelLocked[i] = true;
      sfx(220, 60);
    } else if (idx != lastIdx[i] && now - lastTickAt > 12) {
      sfx(1800 + 200 * i, 4);
      lastTickAt = now;
    }
    lastIdx[i] = idx;
  }
  if (!spinDoneAt && reelLocked[0] && reelLocked[1] && reelLocked[2]) {
    spinDoneAt = now;
    logSpin(t);
    bool jackpot = payout && result[0] == SYM_SEVEN;
    if (payout > bet) {
      if (jackpot) musicPlay(TRACK(JINGLE_JACKPOT), false);
      else musicPlay(TRACK(JINGLE_WIN), false);
      ledSet(LED_GREEN_BLINK, 2500);
    } else {
      musicPlay(TRACK(JINGLE_LOSE), false);
      ledSet(LED_RED_BLINK, 1500);
    }
  }
  drawSpin(t, now);
  if (spinDoneAt && now - spinDoneAt > 1200) enterState(S_RESULT);
}

// ---------------------------------------------------------------- diagnostic
void runDiag(uint16_t n, bool rows) {
  rng.mix(micros());
  uint32_t counts[SYM_COUNT] = {0};
  uint32_t totalBet = 0, totalPay = 0;
  uint16_t three = 0, two = 0;
  if (rows) Serial.println(F("DIAG,spin,r1,r2,r3,bet,payout"));
  for (uint16_t i = 0; i < n; i++) {
    uint8_t r[3];
    for (uint8_t j = 0; j < 3; j++) { r[j] = REEL_STRIP[rng.below(STRIP_LEN)]; counts[r[j]]++; }
    uint32_t p = payoutFor(r, BET_A);
    totalBet += BET_A;
    totalPay += p;
    if (r[0] == r[1] && r[1] == r[2]) three++;
    else if (p) two++;
    if (rows) {
      Serial.print(F("DIAG,")); Serial.print(i + 1);
      for (uint8_t j = 0; j < 3; j++) { Serial.print(','); Serial.print(SYMBOL_NAME[r[j]]); }
      Serial.print(','); Serial.print(BET_A);
      Serial.print(','); Serial.println(p);
    }
  }
  Serial.println(F("DIAG_SYM,symbol,count,observed_pct,theory_pct"));
  for (uint8_t s = 0; s < SYM_COUNT; s++) {
    Serial.print(F("DIAG_SYM,")); Serial.print(SYMBOL_NAME[s]);
    Serial.print(','); Serial.print(counts[s]);
    Serial.print(','); Serial.print(counts[s] * 100.0f / (3.0f * n), 2);
    Serial.print(','); Serial.println(SYMBOL_WEIGHT[s] * 100.0f / STRIP_LEN, 2);
  }
  Serial.print(F("DIAG_HITS,three_kind,")); Serial.print(three);
  Serial.print(F(",two_kind,")); Serial.print(two);
  Serial.print(F(",none,")); Serial.println(n - three - two);
  Serial.print(F("DIAG_RTP,observed_pct,")); Serial.print(totalPay * 100.0f / totalBet, 2);
  Serial.println(F(",theory_pct,92.59"));
  diagRtpX10 = (uint16_t)(totalPay * 1000UL / totalBet);
}

// ---------------------------------------------------------------- state entry
void enterState(AppState s) {
  state = s;
  stateAt = millis();
  fbClear();
  switch (s) {
    case S_LOGIN_ID:
      userSlot = -1;
      bet = 0;
      entryReset();
      if (!music.active || music.track != TUNE_LOGIN) musicPlay(TRACK(TUNE_LOGIN), true);
      break;
    case S_LOGIN_PASS:
    case S_NEW_PASS:
    case S_CONFIRM_PASS:
      entryReset();
      break;
    case S_LOCKED:
      lockUntil = millis() + LOCKOUT_MS;
      ledSet(LED_RED_BLINK, LOCKOUT_MS);
      break;
    case S_PLAY:
      if (user.credits < BET_A && REFILL_CREDITS) {
        user.credits += REFILL_CREDITS;
        saveUser();
        setNotice(PSTR("BROKE! +1000 CR"), 2500);
      }
      if (bet > user.credits) bet = 0;
      leverPhase = LP_WAIT_RETURN;   // a lever still held down must not fire
      if (!music.active || music.track != TUNE_PLAY) musicPlay(TRACK(TUNE_PLAY), true);
      break;
    case S_SPIN:
      musicStop();
      spinAt = millis();
      spinDoneAt = 0;
      ledSet(LED_ALTERNATE, 30000);
      break;
    case S_RESULT: {
      uint8_t three = result[0] == result[1] && result[1] == result[2];
      if (payout > bet) {
        fbLine(0, true, three && result[0] == SYM_SEVEN ? PSTR("JACKPOT! +%lu") : PSTR("WIN! +%lu"), payout - bet);
      } else if (payout) {
        fbLine(0, true, PSTR("2 KIND: -%lu"), (uint32_t)(bet - payout));
      } else {
        fbLine(0, true, PSTR("LOST -%u"), bet);
      }
      fbLine(1, true, PSTR("CREDITS %lu"), user.credits);
      break;
    }
    case S_ASK_AGAIN:
      fbLine(0, true, PSTR("PLAY AGAIN?"));
      fbLine(1, true, PSTR("#=YES   D=QUIT"));
      break;
    case S_QUIT1:
      fbLine(0, true, PSTR("QUIT THE GAME?"));
      fbLine(1, true, PSTR("#=YES    *=NO"));
      break;
    case S_QUIT2:
      fbLine(1, true, PSTR("#=QUIT  *=STAY"));
      break;
    case S_DIAG:
      fbLine(0, true, PSTR("DIAG n=%u"), DIAG_SPINS);
      fbLine(1, true, PSTR("RTP %u.%u%% #=OK"), diagRtpX10 / 10, diagRtpX10 % 10);
      break;
    default:
      break;
  }
}

// ---------------------------------------------------------------- per-frame screen updates
void updateState(uint32_t now) {
  switch (state) {
    case S_LOGIN_ID:
      fbLine(0, false, PSTR("  SLOT MACHINE"));
      showEntry(1, PSTR("USER ID:"), false);
      break;
    case S_LOGIN_PASS:
      fbLine(0, false, PSTR("ID %04u  #=OK"), user.id);
      showEntry(1, PSTR("PASSWORD:"), true);
      break;
    case S_NEW_PASS:
      fbLine(0, false, PSTR("SET NEW PASSWORD"));
      showEntry(1, PSTR("NEW PASS:"), true);
      break;
    case S_CONFIRM_PASS:
      fbLine(0, false, PSTR("CONFIRM PASSWORD"));
      showEntry(1, PSTR("AGAIN:"), true);
      break;
    case S_LOCKED: {
      int32_t left = (int32_t)(lockUntil - now);
      if (left <= 0) { enterState(S_LOGIN_ID); break; }
      fbLine(0, true, PSTR("TOO MANY TRIES"));
      fbLine(1, true, PSTR("LOCKED %2lus"), (uint32_t)(left + 999) / 1000);
      break;
    }
    case S_MESSAGE:
      if ((int32_t)(now - msgUntil) >= 0) enterState(msgNext);
      break;
    case S_PLAY: {
      if (bet) fbLine(0, false, PSTR("CR:%-7lu B:%3u"), user.credits, bet);
      else fbLine(0, false, PSTR("CR:%-7lu B:---"), user.credits);
      if ((int32_t)(now - noticeUntil) < 0) fbLine(1, true, PSTR("%s"), notice);
      else if (bet && ((now - stateAt) / 1500) & 1) fbLine(1, true, PSTR("PULL THE LEVER!"));
      else fbLine(1, false, PSTR("A10 B50 C100 D:Q"));
      break;
    }
    case S_SPIN:
      updateSpin(now);
      break;
    case S_RESULT:
      if (now - stateAt > 2500) enterState(S_ASK_AGAIN);
      break;
    case S_QUIT2: {
      static const char T0[] PROGMEM = "\x07 7s ARE HOT \x07";
      static const char T1[] PROGMEM = "NEXT PULL: 100x?";
      static const char T2[] PROGMEM = "JACKPOT IS CLOSE";
      static PGM_P const TEMPT[3] = {T0, T1, T2};
      fbLine(0, true, TEMPT[((now - stateAt) / 1800) % 3]);
      break;
    }
    default:
      break;
  }
}

// ---------------------------------------------------------------- input
void onLever(LeverEvent ev) {
  if (state != S_PLAY || ev == LEV_NONE) return;
  if (ev == LEV_WEAK) {
    Serial.println(F("PULL,weak"));
    setNotice(PSTR("PULL HARDER!"), 1500);
    sfx(150, 120);
    return;
  }
  if (!bet) {
    setNotice(PSTR("PICK A BET FIRST"), 1500);
    sfx(150, 120);
    return;
  }
  startSpin();
}

bool handleDigitEntry(char k) {
  if (k >= '0' && k <= '9') {
    if (entryLen < 4) { entry[entryLen++] = k; entry[entryLen] = 0; }
    return true;
  }
  if (k == '*') {
    if (entryLen) entry[--entryLen] = 0;
    return true;
  }
  return false;
}

void submitLoginId() {
  uint16_t id = entryValue();
  int8_t freeSlot;
  userSlot = findUser(id, freeSlot, user);
  if (userSlot >= 0) { enterState(S_LOGIN_PASS); return; }
  if (freeSlot < 0) {
    message(PSTR("PLAYER LIST FULL"), PSTR("ASK ADMIN"), 2000, S_LOGIN_ID);
    return;
  }
  memset(&user, 0, sizeof user);
  user.id = id;
  user.pin = 0;
  user.credits = START_CREDITS;
  userSlot = freeSlot;
  saveUser();
  message(PSTR("NEW PLAYER"), PSTR("DEFAULT PW 0000"), 2000, S_LOGIN_PASS);
}

void submitPassword() {
  if (entryValue() != user.pin) {
    ledSet(LED_RED_BLINK, 800);
    sfx(150, 300);
    if (++failCount >= MAX_TRIES) {
      failCount = 0;
      Serial.print(F("LOCKOUT,")); Serial.println(user.id);
      enterState(S_LOCKED);
    } else if (failCount == MAX_TRIES - 1) {
      message(PSTR("WRONG PASSWORD"), PSTR("1 TRY LEFT"), 1500, S_LOGIN_PASS);
    } else {
      message(PSTR("WRONG PASSWORD"), PSTR("2 TRIES LEFT"), 1500, S_LOGIN_PASS);
    }
    return;
  }
  failCount = 0;
  Serial.print(F("LOGIN,")); Serial.println(user.id);
  if (user.pin == 0) message(PSTR("DEFAULT PASSWORD"), PSTR("MUST CHANGE IT"), 2000, S_NEW_PASS);
  else message(PSTR("WELCOME!"), PSTR("GOOD LUCK"), 1200, S_PLAY);
}

void onKey(char k) {
  if (state != S_SPIN) sfx(2000, 15);
  switch (state) {
    case S_LOGIN_ID:
      if (handleDigitEntry(k)) break;
      if (k == '#' && entryLen == 4) submitLoginId();
      break;
    case S_LOGIN_PASS:
      if (handleDigitEntry(k)) break;
      if (k == '#' && entryLen == 4) submitPassword();
      else if (k == 'D') enterState(S_LOGIN_ID);
      break;
    case S_NEW_PASS:
      if (handleDigitEntry(k)) break;
      if (k == '#' && entryLen == 4) {
        pendingPin = entryValue();
        if (pendingPin == 0) message(PSTR("CANNOT BE 0000"), PSTR("TRY ANOTHER"), 1500, S_NEW_PASS);
        else enterState(S_CONFIRM_PASS);
      }
      break;
    case S_CONFIRM_PASS:
      if (handleDigitEntry(k)) break;
      if (k == '#' && entryLen == 4) {
        if (entryValue() != pendingPin) {
          message(PSTR("DID NOT MATCH"), PSTR("START AGAIN"), 1500, S_NEW_PASS);
        } else {
          user.pin = pendingPin;
          saveUser();
          message(PSTR("PASSWORD SAVED"), PSTR("GOOD LUCK"), 1500, S_PLAY);
        }
      }
      break;
    case S_MESSAGE:
      if (k == '#') enterState(msgNext);
      break;
    case S_PLAY: {
      uint16_t want = k == 'A' ? BET_A : k == 'B' ? BET_B : k == 'C' ? BET_C : 0;
      if (want) {
        if (want > user.credits) setNotice(PSTR("NOT ENOUGH CR"), 1500);
        else bet = want;
      } else if (k == 'D') {
        enterState(S_QUIT1);
      } else if (k == '*') {
        muted = !muted;
        if (muted) noTone(PIN_BUZZER);
        setNotice(muted ? PSTR("SOUND OFF") : PSTR("SOUND ON"), 1000);
      }
      break;
    }
    case S_RESULT:
      if (k == '#') enterState(S_ASK_AGAIN);
      break;
    case S_ASK_AGAIN:
      if (k == '#') enterState(S_PLAY);
      else if (k == 'D') enterState(S_QUIT1);
      break;
    case S_QUIT1:
      if (k == '#') enterState(S_QUIT2);
      else if (k == '*') enterState(S_PLAY);
      break;
    case S_QUIT2:
      if (k == '#') {
        saveUser();
        Serial.print(F("LOGOUT,")); Serial.println(user.id);
        message(PSTR("THANKS FOR"), PSTR("PLAYING!"), 2000, S_LOGIN_ID);
      } else if (k == '*') {
        enterState(S_PLAY);
        setNotice(PSTR("GOOD CHOICE!"), 1500);
      }
      break;
    case S_DIAG:
      enterState(S_PLAY);
      break;
    default:
      break;
  }
}

void onHold(char k) {
  if (k == '#' && state == S_PLAY) {
    musicStop();
    runDiag(DIAG_SPINS, true);
    enterState(S_DIAG);
  }
}

void pollKeys() {
  if (!keypad.getKeys()) return;
  for (uint8_t i = 0; i < LIST_MAX; i++) {
    Key &key = keypad.key[i];
    if (!key.stateChanged) continue;
    if (key.kstate == PRESSED) onKey(key.kchar);
    else if (key.kstate == HOLD) onHold(key.kchar);
  }
}

// ================================================================ serial commands
char cmdBuf[24];
uint8_t cmdLen = 0;

void cmdDump() {
  Serial.println(F("DUMP,slot,copy,valid,id,pin_set,credits,counter"));
  for (uint8_t s = 0; s < MAX_USERS; s++) {
    for (uint8_t c = 0; c < 2; c++) {
      UserRecord r;
      memset(&r, 0, sizeof r);
      bool v = readCopy(s, c, r);
      if (!v && r.magic != RECORD_MAGIC) continue;
      Serial.print(F("DUMP,")); Serial.print(s);
      Serial.print(c ? F(",EXT,") : F(",INT,")); Serial.print(v);
      Serial.print(','); Serial.print(r.id);
      Serial.print(','); Serial.print(r.pin != 0);
      Serial.print(','); Serial.print(r.credits);
      Serial.print(','); Serial.println(r.counter);
    }
  }
}

// Full 16-byte writes (every byte changes) to scratch addresses.
void cmdBench(uint16_t n) {
  uint8_t buf[16];
  uint32_t sumInt = 0, sumExt = 0;
  Serial.println(F("BENCH,run,int_us,ext_us"));
  for (uint16_t i = 0; i < n; i++) {
    memset(buf, (i & 1) ? 0x00 : 0xFF, sizeof buf);
    uint32_t t0 = micros();
    for (uint8_t b = 0; b < 16; b++) EEPROM.write(BENCH_INT_ADDR + b, buf[b]);
    uint32_t t1 = micros();
    bool ok = extOk && extWrite(BENCH_EXT_ADDR, buf, 16);
    uint32_t t2 = micros();
    sumInt += t1 - t0;
    sumExt += t2 - t1;
    Serial.print(F("BENCH,")); Serial.print(i + 1);
    Serial.print(','); Serial.print(t1 - t0);
    Serial.print(','); Serial.println(ok ? (long)(t2 - t1) : -1L);
  }
  Serial.print(F("BENCH_AVG,int_us,")); Serial.print(sumInt / n);
  Serial.print(F(",ext_us,")); Serial.println(extOk ? (long)(sumExt / n) : -1L);
}

void cmdStress() {
  stressOn = !stressOn;
  if (!stressOn) { Serial.println(F("STRESS,off")); return; }
  int8_t freeSlot;
  stressSlot = findUser(STRESS_ID, freeSlot, stressRec);
  if (stressSlot < 0) {
    if (freeSlot < 0) { Serial.println(F("ERR,no free slot")); stressOn = false; return; }
    memset(&stressRec, 0, sizeof stressRec);
    stressRec.id = STRESS_ID;
    stressSlot = freeSlot;
  }
  Serial.println(F("STRESS,on,pull the USB cable now; the BOOT lines after reconnecting show which copies survived"));
}

void cmdResetPw(uint16_t id) {
  int8_t freeSlot;
  UserRecord r;
  int8_t s = findUser(id, freeSlot, r);
  if (s < 0) { Serial.println(F("ERR,no such user")); return; }
  r.pin = 0;
  writeSlot(s, r, true);
  Serial.println(F("OK,password reset to 0000"));
}

void cmdWipe() {
  UserRecord blank;
  memset(&blank, 0xFF, sizeof blank);
  for (uint8_t s = 0; s < MAX_USERS; s++) {
    uint16_t addr = s * sizeof(UserRecord);
    intWrite(addr, (const uint8_t *)&blank, sizeof blank);
    if (extOk) extWrite(addr, (const uint8_t *)&blank, sizeof blank);
  }
  Serial.println(F("OK,all accounts erased"));
  enterState(S_LOGIN_ID);
}

void runCommand(char *line) {
  char *arg = strchr(line, ' ');
  if (arg) *arg++ = 0;
  long n = arg ? atol(arg) : 0;
  if (!strcmp_P(line, PSTR("diag"))) {
    uint16_t spins = n > 0 ? (uint16_t)min(n, 10000L) : DIAG_SPINS;
    runDiag(spins, spins <= 1000);
  } else if (!strcmp_P(line, PSTR("dump"))) cmdDump();
  else if (!strcmp_P(line, PSTR("bench"))) cmdBench(n > 0 ? (uint16_t)min(n, 1000L) : 10);
  else if (!strcmp_P(line, PSTR("stress"))) cmdStress();
  else if (!strcmp_P(line, PSTR("lever"))) {
    leverStream = !leverStream;
    if (!leverStream) Serial.println(F("LEVER,stream off"));
  } else if (!strcmp_P(line, PSTR("resetpw")) && arg) cmdResetPw((uint16_t)n);
  else if (!strcmp_P(line, PSTR("wipe")) && arg && !strcmp_P(arg, PSTR("YES"))) cmdWipe();
  else Serial.println(F("CMDS: diag [n] | dump | bench [n] | stress | lever | resetpw <id> | wipe YES"));
}

void pollSerial() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      cmdBuf[cmdLen] = 0;
      if (cmdLen) runCommand(cmdBuf);
      cmdLen = 0;
    } else if (cmdLen < sizeof cmdBuf - 1) {
      cmdBuf[cmdLen++] = c;
    }
  }
}

void stressStep() {
  static uint16_t n = 0;
  stressRec.credits++;
  writeSlot(stressSlot, stressRec, false);
  if (++n % 25 == 0) { Serial.print(F("STRESS,")); Serial.println(stressRec.counter); }
}

// ================================================================ setup / loop
LiquidCrystal_I2C *detectLcd() {
  Wire.beginTransmission(0x27);
  if (Wire.endTransmission() == 0) return &lcd27;
  Wire.beginTransmission(0x3F);
  if (Wire.endTransmission() == 0) return &lcd3F;
  return nullptr;
}

void setup() {
  pinMode(PIN_LED_GREEN, OUTPUT);
  pinMode(PIN_LED_RED, OUTPUT);
  pinMode(PIN_BUZZER, OUTPUT);
  Serial.begin(115200);
  Serial.println(F("SLOT,firmware v3"));

  for (uint8_t i = 0; i < 64; i++) {
    rng.mix(((uint32_t)analogRead(PIN_NOISE) << 16) ^ micros());
    delayMicroseconds(37);
  }

  Wire.begin();
  lcd = detectLcd();
  if (lcd) {
    lcd->init();
    lcd->backlight();
    uint8_t glyph[8];
    for (uint8_t g = 0; g < 8; g++) {
      memcpy_P(glyph, GLYPHS[g], 8);
      lcd->createChar(g, glyph);
    }
    lcd->clear();
    Serial.println(lcd == &lcd27 ? F("LCD,0x27") : F("LCD,0x3F"));
  } else {
    Serial.println(F("WARN,no LCD at 0x27 or 0x3F; run tests/hw/02_i2c_scan"));
  }
  memset(shown, ' ', sizeof shown);

  extOk = extProbe();
  Serial.println(extOk ? F("EXT,0x50 ok") : F("WARN,AT24C256 not found; internal EEPROM only"));
  syncMemories();

  keypad.setHoldTime(1500);
  leverCalibrate();
  enterState(S_LOGIN_ID);
}

void loop() {
  uint32_t now = millis();
  pollSerial();
  pollKeys();
  LeverEvent ev = leverUpdate(now);
  onLever(ev);
  if (stressOn) stressStep();
  // Fresh timestamp: input handling may have just entered a state and stamped
  // it with a later millis(); a stale `now` would make elapsed time negative.
  now = millis();
  updateState(now);
  soundUpdate(now);
  ledUpdate(now);
  lcdFlush();
}

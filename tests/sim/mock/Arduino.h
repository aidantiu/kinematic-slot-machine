// Host mock of the parts of the Arduino core the firmware uses.
// Hardware state lives in Sim (sim.h); time is simulated.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <cmath>
#include <string>
#include <deque>
#include "sim.h"

typedef uint8_t byte;
class __FlashStringHelper;
#define F(s) (reinterpret_cast<const __FlashStringHelper *>(s))
#define PSTR(s) (s)
#define PROGMEM
typedef const char *PGM_P;
#define pgm_read_word(p) (*(const uint16_t *)(p))
#define memcpy_P memcpy
#define strncpy_P strncpy
#define strcmp_P strcmp
#define vsnprintf_P vsnprintf
#define HIGH 1
#define LOW 0
#define OUTPUT 1
#define INPUT 0
#define A0 14
#define A1 15
template <class A, class B> auto min(A a, B b) -> decltype(a < b ? a : b) { return a < b ? a : b; }
template <class A, class B> auto max(A a, B b) -> decltype(a > b ? a : b) { return a > b ? a : b; }
#define constrain(x, lo, hi) ((x) < (lo) ? (lo) : ((x) > (hi) ? (hi) : (x)))

inline uint32_t micros() { sim().us += 4; return (uint32_t)sim().us; }
inline uint32_t millis() { sim().us += 4; return (uint32_t)(sim().us / 1000); }
inline void delayMicroseconds(unsigned us) { sim().us += us; }
inline void delay(unsigned ms) { sim().us += ms * 1000ULL; }
inline void pinMode(uint8_t, uint8_t) {}
inline void digitalWrite(uint8_t pin, uint8_t v) { if (pin < 20) sim().pins[pin] = v; }
inline int analogRead(uint8_t pin) {
  sim().us += 112;  // ~ADC conversion time
  if (pin == A0) return sim().lever;
  return rand() & 1023;
}
inline void tone(uint8_t, unsigned f, unsigned long = 0) { sim().lastTone = f; sim().toneCount++; }
inline void noTone(uint8_t) {}

struct SerialMock {
  void begin(long) {}
  int available() { return (int)sim().serialIn.size(); }
  int read() { int c = sim().serialIn.front(); sim().serialIn.pop_front(); return c; }
  void out(const char *s) { sim().serialOut += s; }
  void print(const char *s) { out(s); }
  void print(const __FlashStringHelper *s) { out((const char *)s); }
  void print(char c) { char b[2] = {c, 0}; out(b); }
  void print(int v) { out(std::to_string(v).c_str()); }
  void print(unsigned v) { out(std::to_string(v).c_str()); }
  void print(long v) { out(std::to_string(v).c_str()); }
  void print(unsigned long v) { out(std::to_string(v).c_str()); }
  void print(double v, int d = 2) { char b[32]; snprintf(b, sizeof b, "%.*f", d, v); out(b); }
  void print(int v, int base) { char b[16]; snprintf(b, sizeof b, base == 16 ? "%X" : "%d", v); out(b); }
  template <class T> void println(T v) { print(v); out("\n"); }
  void println(double v, int d) { print(v, d); out("\n"); }
  void println() { out("\n"); }
};
inline SerialMock Serial;

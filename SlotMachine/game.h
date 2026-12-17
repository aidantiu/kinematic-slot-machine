// game.h - hardware-free game logic for the Kinematic Slot Machine.
// No Arduino dependencies: compiled by the sketch and by tests/native.
#pragma once
#include <stdint.h>
#include <math.h>

// ---------------------------------------------------------------- symbols
enum Symbol : uint8_t { SYM_SEVEN = 0, SYM_DIAMOND, SYM_BELL, SYM_CHERRY, SYM_BAR, SYM_COUNT };

// Weights 2/4/6/8/10 out of 30 give an exact RTP of 25/27 = 92.59 %.
static const uint8_t SYMBOL_WEIGHT[SYM_COUNT] = {2, 4, 6, 8, 10};
static const uint8_t SYMBOL_MULT[SYM_COUNT]   = {100, 40, 20, 10, 5};
static const uint8_t STRIP_LEN = 30;

// One physical reel strip. Each symbol appears SYMBOL_WEIGHT times, spread out
// so the scrolling looks mixed. Stopping on a uniformly random index therefore
// yields each symbol with probability weight / 30.
static const uint8_t REEL_STRIP[STRIP_LEN] = {
  4, 3, 2, 4, 1, 3, 4, 2, 0, 4,
  3, 2, 4, 3, 1, 4, 2, 3, 4, 1,
  3, 4, 2, 0, 4, 3, 2, 1, 3, 4,
};

// Total returned to the player (bet included) for a final reel line.
// Three of a kind: bet * multiplier. Exactly two of a kind: half the bet back.
static inline uint32_t payoutFor(const uint8_t r[3], uint16_t bet) {
  if (r[0] == r[1] && r[1] == r[2]) return (uint32_t)bet * SYMBOL_MULT[r[0]];
  if (r[0] == r[1] || r[1] == r[2] || r[0] == r[2]) return bet / 2;
  return 0;
}

// ---------------------------------------------------------------- RNG
// xorshift32 with entropy mixing. Seeded from floating-pin noise at boot and
// re-mixed with the microsecond timing of every lever pull.
struct Rng {
  uint32_t s = 0x9E3779B9u;
  void mix(uint32_t v) {
    s ^= v + 0x9E3779B9u + (s << 6) + (s >> 2);
    if (s == 0) s = 0x9E3779B9u;
    next();
  }
  uint32_t next() {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
  }
  // Unbiased integer in [0, n) by rejection sampling.
  uint32_t below(uint32_t n) {
    uint32_t limit = 0xFFFFFFFFu - (0xFFFFFFFFu % n);
    uint32_t v;
    do { v = next(); } while (v >= limit);
    return v % n;
  }
};

// ---------------------------------------------------------------- reel kinematics
// Each reel starts at v0 (symbols/s) and decelerates at a constant friction
// a (symbols/s^2): s(t) = v0*t - a*t^2/2, stopping after v0/a seconds having
// travelled v0^2/(2a) symbols. The start offset is chosen so the reel comes to
// rest exactly on the pre-drawn target index; the physics stays honest and the
// outcome keeps the exact strip probabilities.
struct ReelMotion {
  float v0;          // symbols per second at release
  float a;           // friction, symbols per second^2
  uint16_t steps;    // whole symbols travelled before locking
  uint8_t start;     // strip index shown at t = 0
  uint8_t target;    // strip index the reel locks on

  void begin(float v0_, float a_, uint8_t target_) {
    v0 = v0_;
    a = a_;
    target = target_;
    steps = (uint16_t)(v0 * v0 / (2.0f * a));
    start = (uint8_t)((target + STRIP_LEN - (steps % STRIP_LEN)) % STRIP_LEN);
  }
  float durationMs() const { return 1000.0f * v0 / a; }
  // Symbols travelled after tMs milliseconds, clamped to the lock position.
  uint16_t travelled(uint32_t tMs) const {
    float t = tMs / 1000.0f;
    float tStop = v0 / a;
    if (t >= tStop) return steps;
    float s = v0 * t - 0.5f * a * t * t;
    uint16_t n = (uint16_t)s;
    return n > steps ? steps : n;
  }
  bool locked(uint32_t tMs) const { return travelled(tMs) >= steps; }
  uint8_t indexAt(uint32_t tMs) const { return (uint8_t)((start + travelled(tMs)) % STRIP_LEN); }
};

// ---------------------------------------------------------------- persistent record
// 16 bytes; identical layout in the internal EEPROM and the AT24C256.
struct __attribute__((packed)) UserRecord {
  uint8_t  magic;      // RECORD_MAGIC when the slot holds a user
  uint16_t id;         // 4-digit user ID, 0..9999
  uint16_t pin;        // 4-digit password, 0..9999 (0 = default 0000)
  uint32_t credits;
  uint16_t counter;    // incremented on every save; newer copy wins
  uint8_t  reserved[4];
  uint8_t  checksum;   // XOR of bytes 0..14 seeded with CHECKSUM_SEED
};
static_assert(sizeof(UserRecord) == 16, "record must stay 16 bytes");

static const uint8_t RECORD_MAGIC  = 0x5A;
static const uint8_t CHECKSUM_SEED = 0xA5;

static inline uint8_t recordChecksum(const UserRecord &r) {
  const uint8_t *p = (const uint8_t *)&r;
  uint8_t x = CHECKSUM_SEED;
  for (uint8_t i = 0; i < sizeof(UserRecord) - 1; i++) x ^= p[i];
  return x;
}
static inline bool recordValid(const UserRecord &r) {
  return r.magic == RECORD_MAGIC && r.id <= 9999 && r.pin <= 9999 && r.checksum == recordChecksum(r);
}
// True when counter a is newer than b, tolerant of 16-bit wraparound.
static inline bool counterNewer(uint16_t a, uint16_t b) { return (int16_t)(a - b) > 0; }

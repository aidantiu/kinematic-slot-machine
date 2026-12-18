// Host-side checks of game.h (no Arduino needed):
//   c++ -std=c++17 -O2 -I../../SlotMachine test_game.cpp -o /tmp/test_game && /tmp/test_game
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "game.h"

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; std::printf("FAIL %s:%d ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static void testStripWeights() {
  int count[SYM_COUNT] = {0};
  for (uint8_t i = 0; i < STRIP_LEN; i++) count[REEL_STRIP[i]]++;
  for (int s = 0; s < SYM_COUNT; s++) CHECK(count[s] == SYMBOL_WEIGHT[s], "symbol %d appears %d times", s, count[s]);
}

// Exact RTP over every equally likely stop combination (30^3), per bet size.
static void testExactRtp() {
  const uint16_t bets[] = {10, 50, 100};
  for (uint16_t bet : bets) {
    uint64_t paid = 0, staked = 0;
    for (int a = 0; a < STRIP_LEN; a++)
      for (int b = 0; b < STRIP_LEN; b++)
        for (int c = 0; c < STRIP_LEN; c++) {
          uint8_t r[3] = {REEL_STRIP[a], REEL_STRIP[b], REEL_STRIP[c]};
          paid += payoutFor(r, bet);
          staked += bet;
        }
    double rtp = 100.0 * paid / staked;
    std::printf("bet %3u: exact RTP %.4f %%\n", bet, rtp);
    CHECK(std::fabs(rtp - 86.3704) < 0.001, "bet %u RTP %.4f", bet, rtp);
  }
}

static void testPayouts() {
  uint8_t sevens[3] = {SYM_SEVEN, SYM_SEVEN, SYM_SEVEN};
  uint8_t bars[3] = {SYM_BAR, SYM_BAR, SYM_BAR};
  uint8_t leftPair[3] = {SYM_BELL, SYM_BELL, SYM_CHERRY};
  uint8_t pairEnds[3] = {SYM_BELL, SYM_CHERRY, SYM_BELL};
  uint8_t rightPair[3] = {SYM_CHERRY, SYM_BELL, SYM_BELL};
  uint8_t none[3] = {SYM_BELL, SYM_CHERRY, SYM_BAR};
  CHECK(payoutFor(sevens, 100) == 15000, "seven jackpot");
  CHECK(payoutFor(bars, 10) == 60, "bar triple");
  CHECK(payoutFor(leftPair, 50) == 25, "left pair pays half");
  CHECK(payoutFor(pairEnds, 50) == 0, "outer pair pays nothing");
  CHECK(payoutFor(rightPair, 50) == 0, "right pair pays nothing");
  CHECK(payoutFor(none, 100) == 0, "no match");
}

// Every reel must lock exactly on its target for the whole tuning range.
static void testReelLanding() {
  for (float v0 = 12.0f; v0 <= 40.0f; v0 += 0.37f)
    for (int reel = 0; reel < 3; reel++)
      for (uint8_t target = 0; target < STRIP_LEN; target++) {
        ReelMotion m;
        m.begin(v0, 11.0f * (1.0f - 0.2f * reel), target);
        uint32_t end = (uint32_t)m.durationMs() + 1;
        CHECK(m.locked(end) && m.indexAt(end) == target, "v0 %.2f reel %d target %u lands on %u", v0, reel, target, m.indexAt(end));
        uint16_t prev = 0;
        for (uint32_t t = 0; t <= end; t += 5) {           // travel never goes backwards
          uint16_t s = m.travelled(t);
          CHECK(s >= prev, "travel decreased at %u ms", t);
          prev = s;
        }
      }
}

static void testLockOrderAndDuration() {
  ReelMotion slow[3], fast[3];
  for (int i = 0; i < 3; i++) {
    slow[i].begin(12.0f, 11.0f * (1.0f - 0.2f * i), 0);
    fast[i].begin(40.0f, 11.0f * (1.0f - 0.2f * i), 0);
  }
  CHECK(slow[0].durationMs() < slow[1].durationMs() && slow[1].durationMs() < slow[2].durationMs(), "reels lock left to right");
  CHECK(fast[2].durationMs() > slow[2].durationMs(), "faster pull spins longer");
  std::printf("spin duration: slow pull %.0f ms, fast pull %.0f ms\n", slow[2].durationMs(), fast[2].durationMs());
}

static void testRecordIntegrity() {
  UserRecord r;
  std::memset(&r, 0, sizeof r);
  r.magic = RECORD_MAGIC;
  r.id = 1234;
  r.pin = 4321;
  r.credits = 1000;
  r.counter = 7;
  r.checksum = recordChecksum(r);
  CHECK(recordValid(r), "fresh record valid");

  UserRecord erased;
  std::memset(&erased, 0xFF, sizeof erased);
  CHECK(!recordValid(erased), "erased EEPROM is not a record");

  // A save torn after any number of bytes (old -> new) must never validate as a mix.
  UserRecord next = r;
  next.credits = 990;
  next.counter = 8;
  next.checksum = recordChecksum(next);
  for (size_t cut = 1; cut < sizeof r; cut++) {
    UserRecord torn = r;
    std::memcpy(&torn, &next, cut);
    bool valid = recordValid(torn);
    bool isOld = std::memcmp(&torn, &r, sizeof r) == 0;
    bool isNew = std::memcmp(&torn, &next, sizeof r) == 0;
    CHECK(!valid || isOld || isNew, "torn write at byte %zu accepted", cut);
  }

  CHECK(counterNewer(8, 7) && !counterNewer(7, 8), "counter order");
  CHECK(counterNewer(2, 65534), "counter wraparound");
}

static void testRngUniform() {
  Rng rng;
  rng.mix(12345);
  int hist[STRIP_LEN] = {0};
  const int n = 300000;
  for (int i = 0; i < n; i++) hist[rng.below(STRIP_LEN)]++;
  double chi2 = 0, e = n / (double)STRIP_LEN;
  for (int i = 0; i < STRIP_LEN; i++) chi2 += (hist[i] - e) * (hist[i] - e) / e;
  std::printf("rng chi-square over 15 bins: %.1f (14 dof, 99.9%% cutoff 36.1)\n", chi2);
  CHECK(chi2 < 36.1, "rng not uniform, chi2 %.1f", chi2);
}

int main() {
  testStripWeights();
  testExactRtp();
  testPayouts();
  testReelLanding();
  testLockOrderAndDuration();
  testRecordIntegrity();
  testRngUniform();
  std::printf(failures ? "%d FAILURES\n" : "ALL PASS\n", failures);
  return failures != 0;
}

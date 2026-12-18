// Runs the real SlotMachine.ino on the host against simulated hardware and
// scripts every flow from the project plan. Each boot runs in a forked child;
// both EEPROMs live in shared memory, so power cuts and board swaps are real.
//
//   c++ -std=c++17 -O1 -I tests/sim/mock -I SlotMachine tests/sim/sim_test.cpp -o /tmp/sim_test && /tmp/sim_test
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include <functional>
#include <map>
#include <sstream>
#include <vector>
#include "Arduino.h"
#include "../../SlotMachine/SlotMachine.ino"

// ---------------------------------------------------------------- harness
static int childFailures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { childFailures++; std::printf("    FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n    screen: [%s]\n", screen().c_str()); } } while (0)

static std::string screen() {
  static const char glyph[8] = {'7', 'D', 'L', 'C', '=', 'o', '.', '+'};
  std::string s;
  for (int r = 0; r < 2; r++) {
    for (int c = 0; c < 16; c++) {
      uint8_t ch = sim().lcd[r][c];
      s += ch < 8 ? glyph[ch] : (char)ch;
    }
    if (r == 0) s += '|';
  }
  return s;
}

static void step(uint32_t ms) {
  uint64_t end = sim().us + ms * 1000ULL;
  while (sim().us < end) { loop(); sim().us += 300; }
}
static bool waitFor(const std::string &text, uint32_t ms) {
  uint64_t end = sim().us + ms * 1000ULL;
  while (sim().us < end) {
    if (screen().find(text) != std::string::npos) return true;
    loop();
    sim().us += 300;
  }
  return screen().find(text) != std::string::npos;
}
static void press(char k) { sim().keyEvents.push_back({k, 1}); step(60); }
static void hold(char k) { sim().keyEvents.push_back({k, 1}); sim().keyEvents.push_back({k, 2}); step(60); }
static void type(const char *s) { while (*s) press(*s++); }
static void serialCmd(const char *s) { while (*s) sim().serialIn.push_back(*s++); sim().serialIn.push_back('\n'); step(20); }

// Lever from rest to full travel in pullMs, then back.
static void pull(uint32_t pullMs, int top = 1023) {
  uint64_t start = sim().us;
  while (sim().us - start < pullMs * 1000ULL) {
    sim().lever = (int)(top * (double)(sim().us - start) / (pullMs * 1000.0));
    loop();
    sim().us += 300;
  }
  sim().lever = top;
  step(30);
  sim().lever = 0;
  step(30);
}

static std::vector<std::string> serialLines(const std::string &prefix) {
  std::vector<std::string> out;
  std::istringstream in(sim().serialOut);
  std::string line;
  while (std::getline(in, line)) if (line.rfind(prefix, 0) == 0) out.push_back(line);
  return out;
}
static std::vector<std::string> split(const std::string &s) {
  std::vector<std::string> f;
  std::stringstream ss(s);
  std::string x;
  while (std::getline(ss, x, ',')) f.push_back(x);
  return f;
}

static Memories *mem;
static int totalFailures = 0;

// Boot a fresh "board" (child process) with the current memories and run fn.
static bool boot(const char *name, const std::function<void()> &fn, int *exitCode = nullptr) {
  std::fflush(stdout);
  pid_t pid = fork();
  if (pid == 0) {
    sim().mem = mem;
    srand(getpid());
    try {
      setup();
      fn();
    } catch (const PowerCut &) {
      std::fflush(stdout);
      _exit(3);
    }
    std::fflush(stdout);
    _exit(childFailures ? 1 : 0);
  }
  int status = 0;
  waitpid(pid, &status, 0);
  int code = WIFEXITED(status) ? WEXITSTATUS(status) : 99;
  if (exitCode) *exitCode = code;
  bool ok = code == 0 || (exitCode && code == 3);
  if (!ok) totalFailures++;
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
  return ok;
}

static void eraseAll() {
  memset(mem->eeprom, 0xFF, sizeof mem->eeprom);
  memset(mem->ext, 0xFF, sizeof mem->ext);
  mem->extPresent = true;
}

static bool readBestRaw(uint8_t slot, UserRecord &r) {
  UserRecord a, b;
  memcpy(&a, mem->eeprom + slot * 16, 16);
  memcpy(&b, mem->ext + slot * 16, 16);
  bool va = recordValid(a), vb = mem->extPresent && recordValid(b);
  if (va && (!vb || !counterNewer(b.counter, a.counter))) { r = a; return true; }
  if (vb) { r = b; return true; }
  return false;
}

static void login(const char *id, const char *pw) {
  CHECK(waitFor("USER ID:", 3000), "login screen");
  type(id);
  press('#');
  CHECK(waitFor("PASSWORD:", 3000), "password screen for %s", id);
  type(pw);
  press('#');
}

static uint8_t symbolByName(const std::string &n) {
  for (uint8_t s = 0; s < SYM_COUNT; s++) if (n == SYMBOL_NAME[s]) return s;
  return 255;
}

// One spin from the playing screen: checks the reels shown, the ledger and the result screen.
static void spinOnce(uint32_t pullMs) {
  size_t before = serialLines("SPIN,").size();
  uint32_t creditsBefore = user.credits;
  uint16_t b = bet;
  pull(pullMs);
  CHECK(state == S_SPIN, "spin started (pull %u ms)", pullMs);
  uint64_t t0 = sim().us;
  while (serialLines("SPIN,").size() == before && sim().us - t0 < 15000000ULL) { loop(); sim().us += 300; }
  auto lines = serialLines("SPIN,");
  CHECK(lines.size() == before + 1, "SPIN line logged");
  if (lines.size() != before + 1) return;
  auto f = split(lines.back());
  uint8_t r[3] = {symbolByName(f[7]), symbolByName(f[8]), symbolByName(f[9])};
  uint32_t pay = std::stoul(f[10]);
  CHECK(pay == payoutFor(r, b), "payout matches symbols");
  CHECK(std::stoul(f[11]) == creditsBefore - b + pay, "ledger: %u - %u + %u != %s", creditsBefore, b, pay, f[11].c_str());
  step(50);
  // Locked reels on the LCD must show the logged symbols (bottom row of each reel block).
  for (int i = 0; i < 3; i++) CHECK(sim().lcd[1][REEL_COL[i]] == r[i] && sim().lcd[0][REEL_COL[i]] == r[i], "reel %d shows symbol %d", i, r[i]);
  UserRecord saved;
  CHECK(readBestRaw(userSlot, saved) && saved.credits == user.credits, "credits saved");
  bool won = pay > b;
  CHECK(waitFor(won ? "+" : "-", 3000), "result screen");
  CHECK(screen().find("CREDITS " + std::to_string(user.credits)) != std::string::npos, "result shows credits");
  CHECK(waitFor("PLAY AGAIN?", 4000), "play again prompt");
  press('#');
  CHECK(state == S_PLAY, "back to playing screen");
}

// ---------------------------------------------------------------- scenarios
int main() {
  mem = (Memories *)mmap(nullptr, sizeof(Memories), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
  eraseAll();

  boot("new player: default password forced change", [] {
    CHECK(serialLines("LCD,0x27").size() == 1, "LCD detected");
    CHECK(serialLines("EXT,0x50 ok").size() == 1, "AT24C256 detected");
    CHECK(waitFor("USER ID: 1234", 100) == false, "empty entry");
    type("12");
    CHECK(screen().find("USER ID:    12__") != std::string::npos, "partial entry shown");
    press('*');
    type("234");
    press('#');
    CHECK(waitFor("NEW PLAYER", 500), "new player message");
    CHECK(waitFor("PASSWORD:", 3000), "password screen");
    type("0000");
    CHECK(screen().find("****") != std::string::npos, "password masked");
    press('#');
    CHECK(waitFor("MUST CHANGE IT", 500), "forced change");
    CHECK(waitFor("NEW PASS:", 3000), "new pass screen");
    type("0000"); press('#');
    CHECK(waitFor("CANNOT BE 0000", 500), "0000 rejected");
    CHECK(waitFor("NEW PASS:", 3000), "back to new pass");
    type("5678"); press('#');
    CHECK(waitFor("AGAIN:", 500), "confirm screen");
    type("5670"); press('#');
    CHECK(waitFor("DID NOT MATCH", 500), "mismatch caught");
    CHECK(waitFor("NEW PASS:", 3000), "restart change");
    type("5678"); press('#'); type("5678"); press('#');
    CHECK(waitFor("PASSWORD SAVED", 500), "saved");
    CHECK(waitFor("CR:1000", 3000), "playing screen with 1000 credits");
    UserRecord r;
    CHECK(readBestRaw(0, r) && r.id == 1234 && r.pin == 5678 && r.credits == 1000, "record stored in both memories");
    CHECK(memcmp(mem->eeprom, mem->ext, 16) == 0, "copies identical");
  });

  boot("playing: bets, lever rules, spins, ledger", [] {
    login("1234", "5678");
    CHECK(waitFor("CR:1000", 3000), "logged in");
    CHECK(screen().find("A10 B50 C100 D:Q") != std::string::npos, "bet menu shown");
    pull(150);
    CHECK(waitFor("PICK A BET FIRST", 200), "lever needs a bet");
    press('C');
    CHECK(screen().find("B:100") != std::string::npos, "bet 100 shown");
    press('A');
    CHECK(screen().find("B: 10") != std::string::npos, "bet 10 shown");
    pull(6000);
    CHECK(serialLines("PULL,weak").size() == 1, "slow pull rejected");
    pull(400, 300);
    CHECK(serialLines("PULL,weak").size() == 2 && waitFor("PULL HARDER!", 200), "short pull rejected");
    CHECK(state == S_PLAY, "no spin from weak pulls");
    step(300);
    CHECK(waitFor("PULL THE LEVER!", 3000), "pull prompt alternates in");
    int wins = 0;
    for (int i = 0; i < 60 && state == S_PLAY; i++) {
      char k = "ABC"[i % 3];
      if (user.credits < (k == 'C' ? 100u : k == 'B' ? 50u : 10u)) k = 'A';
      press(k);
      uint32_t before = user.credits;
      spinOnce(i % 2 ? 60 : 500);
      if (user.credits > before) wins++;
    }
    std::printf("    60 spins, %d wins, credits now %u\n", wins, user.credits);
    // Lever speed must change spin duration (kinematics data).
    auto spins = serialLines("SPIN,");
    double fastMs = 0, slowMs = 0; int nf = 0, ns = 0;
    for (auto &l : spins) {
      auto f = split(l);
      (std::stoi(f[4]) < 100 ? (fastMs += std::stod(f[6]), nf++) : (slowMs += std::stod(f[6]), ns++));
    }
    std::printf("    mean spin: fast pulls %.0f ms, slow pulls %.0f ms\n", fastMs / nf, slowMs / ns);
    CHECK(nf && ns && fastMs / nf > slowMs / ns + 1000, "faster pulls spin longer");
  });

  boot("spin screen layout (ASCII dump)", [] {
    login("1234", "5678");
    waitFor("CR:", 3000);
    press('A');
    pull(80);
    step(400);
    std::printf("    mid-spin  [%s]\n", screen().c_str());
    std::string s = screen();
    CHECK(s.find(' ') == std::string::npos, "every cell filled with icons");
    waitFor("PLAY AGAIN?", 15000);
  });

  boot("quit needs two confirmations; logout", [] {
    login("1234", "5678");
    waitFor("CR:", 3000);
    press('D');
    CHECK(waitFor("QUIT THE GAME?", 200), "first confirm");
    press('*');
    CHECK(state == S_PLAY, "* cancels");
    press('D'); press('#');
    CHECK(waitFor("#=QUIT  *=STAY", 200), "second confirm");
    std::string tempt = screen();
    step(1900);
    CHECK(screen() != tempt, "tempting message rotates");
    press('*');
    CHECK(waitFor("GOOD CHOICE!", 200), "stay");
    press('D'); press('#'); press('#');
    CHECK(waitFor("THANKS FOR", 200), "goodbye");
    CHECK(waitFor("USER ID:", 3000), "back to login");
    CHECK(serialLines("LOGOUT,1234").size() == 1, "logout logged");
  });

  boot("3 wrong passwords lock login for 15 s", [] {
    login("1234", "1111");
    CHECK(waitFor("2 TRIES LEFT", 500), "first failure");
    waitFor("PASSWORD:", 3000);
    type("2222"); press('#');
    CHECK(waitFor("1 TRY LEFT", 500), "second failure");
    waitFor("PASSWORD:", 3000);
    type("3333"); press('#');
    CHECK(waitFor("LOCKED", 500), "locked");
    press('1');
    CHECK(state == S_LOCKED, "keys ignored while locked");
    step(14000);
    CHECK(state == S_LOCKED, "still locked at 14 s");
    CHECK(waitFor("USER ID:", 1500), "unlocked after 15 s");
    login("1234", "5678");
    CHECK(waitFor("CR:", 3000), "correct password works after lockout");
  });

  boot("diagnostic: hold # and serial diag", [] {
    login("1234", "5678");
    waitFor("CR:", 3000);
    uint32_t credits = user.credits;
    hold('#');
    CHECK(state == S_DIAG && waitFor("RTP", 100), "diag screen");
    CHECK(serialLines("DIAG,").size() == 101, "100 CSV rows + header");
    CHECK(serialLines("DIAG_SYM,").size() == 6, "symbol table");
    CHECK(user.credits == credits, "diag does not touch credits");
    press('1');
    CHECK(state == S_PLAY, "any key returns");
    sim().serialOut.clear();
    serialCmd("diag 10000");
    auto rtp = serialLines("DIAG_RTP");
    CHECK(rtp.size() == 1, "rtp line");
    double v = std::stod(split(rtp[0])[2]);
    std::printf("    10000-spin RTP %.2f %%\n", v);
    CHECK(v > 80 && v < 106, "RTP plausible");
    serialCmd("bench 5");
    std::printf("    %s\n", serialLines("BENCH_AVG").at(0).c_str());
    press('*');
    CHECK(waitFor("SOUND OFF", 100) && muted, "mute");
    unsigned tones = sim().toneCount;
    step(2000);
    CHECK(sim().toneCount == tones, "silent while muted");
    press('*');
    CHECK(!muted, "unmute");
  });

  // Power cut at every possible byte of a save, during real spins.
  int cuts = 0, survived = 0;
  for (long budget = 0; budget < 34; budget++) {
    UserRecord before;
    readBestRaw(0, before);
    int code = 0;
    boot(("power cut after " + std::to_string(budget) + " written bytes").c_str(), [budget] {
      login("1234", "5678");
      waitFor("CR:", 3000);
      press('A');
      sim().writeBudget = budget;
      pull(100);
      sim().writeBudget = -1;
    }, &code);
    if (code != 3) continue;
    cuts++;
    boot("  reboot after cut: repair and keep a whole account", [&] {
      auto bootLines = serialLines("BOOT,0,");
      CHECK(bootLines.size() == 1, "boot report for slot 0");
      UserRecord a, b;
      memcpy(&a, mem->eeprom, 16);
      memcpy(&b, mem->ext, 16);
      CHECK(recordValid(a) && recordValid(b) && memcmp(&a, &b, 16) == 0, "both copies valid and equal after boot");
      bool old = a.counter == before.counter && a.credits == before.credits;
      bool next = a.counter == (uint16_t)(before.counter + 1);
      CHECK(old || next, "account is the old or the new save, never a mix");
      login("1234", "5678");
      CHECK(waitFor("CR:" + std::to_string(a.credits), 3000), "login works with surviving credits");
    });
    survived += childFailures == 0;
  }
  std::printf("    %d power cuts landed inside a save\n", cuts);

  boot("broke player gets the refill", [] {
    UserRecord r;
    readBestRaw(0, r);
    r.credits = 5;
    r.counter++;
    r.checksum = recordChecksum(r);
    memcpy(mem->eeprom, &r, 16);
    memcpy(mem->ext, &r, 16);
    login("1234", "5678");
    CHECK(waitFor("BROKE! +1000 CR", 3000), "refill notice");
    CHECK(user.credits == 1005, "refill applied");
  });

  boot("bet larger than credits is refused", [] {
    UserRecord r;
    readBestRaw(0, r);
    r.credits = 60;
    r.counter++;
    r.checksum = recordChecksum(r);
    memcpy(mem->eeprom, &r, 16);
    memcpy(mem->ext, &r, 16);
    login("1234", "5678");
    waitFor("CR:", 3000);
    press('C');
    CHECK(waitFor("NOT ENOUGH CR", 100) && bet == 0, "bet 100 refused at 60 credits");
    press('B');
    CHECK(bet == 50, "bet 50 allowed");
  });

  {
    // Portability: move the AT24C256 to a brand-new Uno (blank internal EEPROM).
    memset(mem->eeprom, 0xFF, sizeof mem->eeprom);
    boot("portability: AT24C256 moved to a blank Uno", [] {
      CHECK(serialLines("BOOT,0,1234,0,1,-1,").size() == 1, "ext copy restores internal");
      login("1234", "5678");
      CHECK(waitFor("CR:60", 3000), "balance carried over");
      UserRecord a;
      memcpy(&a, mem->eeprom, 16);
      CHECK(recordValid(a), "internal repaired");
    });
  }

  {
    mem->extPresent = false;
    boot("AT24C256 missing: internal EEPROM only", [] {
      CHECK(serialLines("WARN,AT24C256").size() == 1, "warning printed");
      login("1234", "5678");
      CHECK(waitFor("CR:60", 3000), "plays from internal copy");
      press('A');
      spinOnce(100);
    });
    UserRecord stale;
    memcpy(&stale, mem->ext, 16);
    mem->extPresent = true;
    boot("AT24C256 reconnected: stale copy refreshed", [stale] {
      UserRecord a, b;
      memcpy(&a, mem->eeprom, 16);
      memcpy(&b, mem->ext, 16);
      CHECK(memcmp(&a, &b, 16) == 0 && a.counter != stale.counter, "external updated from newer internal");
    });
  }

  boot("LCD at 0x3F, serial admin commands", [] {
    CHECK(serialLines("LCD,0x27").size() == 1, "this boot used 0x27");
  });
  sim().lcdAddr = 0x3F;   // parent copy is inherited by the next child
  boot("LCD backpack at 0x3F detected", [] {
    CHECK(serialLines("LCD,0x3F").size() == 1, "0x3F detected");
    CHECK(waitFor("USER ID:", 500), "screen drawn");
    serialCmd("resetpw 1234");
    CHECK(serialLines("OK,password reset").size() == 1, "resetpw");
    login("1234", "0000");
    CHECK(waitFor("MUST CHANGE IT", 1000), "reset forces a new password");
    serialCmd("dump");
    CHECK(serialLines("DUMP,0,").size() == 2, "dump shows both copies");
    serialCmd("wipe YES");
    UserRecord r;
    CHECK(!readBestRaw(0, r), "wipe erased accounts");
    CHECK(state == S_LOGIN_ID, "wipe returns to login");
  });

  boot("players list full", [] {
    char id[5];
    for (int i = 0; i < MAX_USERS; i++) {
      snprintf(id, sizeof id, "%04d", 100 + i);
      waitFor("USER ID:", 3000);
      type(id); press('#');
      CHECK(waitFor("NEW PLAYER", 500), "player %d created", i);
      waitFor("PASSWORD:", 3000);
      press('D');
    }
    type("9998"); press('#');
    CHECK(waitFor("PLAYER LIST FULL", 500), "17th player refused");
  });

  std::printf(totalFailures ? "\n%d SCENARIOS FAILED\n" : "\nALL SCENARIOS PASS\n", totalFailures);
  return totalFailures != 0;
}

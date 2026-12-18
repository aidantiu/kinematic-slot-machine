#pragma once
#include "Arduino.h"

typedef enum { IDLE, PRESSED, HOLD, RELEASED } KeyState;
#define LIST_MAX 10
#define makeKeymap(x) ((char *)x)

struct Key {
  char kchar = 0;
  KeyState kstate = IDLE;
  bool stateChanged = false;
};

class Keypad {
 public:
  Key key[LIST_MAX];
  Keypad(char *, byte *, byte *, byte, byte) {}
  void setHoldTime(unsigned) {}
  bool getKeys() {
    for (auto &k : key) k.stateChanged = false;
    if (sim().keyEvents.empty()) return false;
    auto e = sim().keyEvents.front();
    sim().keyEvents.pop_front();
    key[0].kchar = e.first;
    key[0].kstate = e.second == 2 ? HOLD : PRESSED;
    key[0].stateChanged = true;
    return true;
  }
};

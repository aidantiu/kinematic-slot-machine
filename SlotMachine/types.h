// types.h - firmware types used in function signatures. They live in a header
// because the Arduino IDE inserts auto-generated prototypes above any type
// declared in the .ino itself.
#pragma once
#include <stdint.h>

struct Note { uint16_t f; uint16_t ms; };

enum LedMode : uint8_t { LED_OFF, LED_GREEN_BLINK, LED_RED_BLINK, LED_ALTERNATE };

enum LeverPhase : uint8_t { LP_WAIT_RETURN, LP_ARMED, LP_MOVING };
enum LeverEvent : uint8_t { LEV_NONE, LEV_PULL, LEV_WEAK };

enum AppState : uint8_t {
  S_LOGIN_ID, S_LOGIN_PASS, S_LOCKED, S_NEW_PASS, S_CONFIRM_PASS, S_MESSAGE,
  S_PLAY, S_SPIN, S_RESULT, S_ASK_AGAIN, S_QUIT1, S_QUIT2, S_DIAG,
};

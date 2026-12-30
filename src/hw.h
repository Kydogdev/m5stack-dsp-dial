// M5Dial hardware bits not covered by M5Unified: the rotary encoder and sleep / power-off.
//
// Pins (M5Unified board table + M5Stack docs):
//   G46 power HOLD (high = stay on when on battery)   G42 button (BtnA, active low)
//   G41 encoder A, G40 encoder B                      G14 touch INT (FT3267, active low)
//   G9  backlight PWM, G3 buzzer, G11/G12 internal I2C (touch, RTC8563, RFID)
#pragma once
#include <stdint.h>

namespace hw {

constexpr int PIN_HOLD = 46;
constexpr int PIN_BTN = 42;
constexpr int PIN_ENC_A = 41;
constexpr int PIN_ENC_B = 40;
constexpr int PIN_TOUCH_INT = 14;

void encoderBegin();
void encoderEnd();
void encoderConfigure(int countsPerDetent, bool reverse);
// Whole detents turned since the last call (+ = clockwise unless reverse).
int encoderTakeDetents();
void encoderDiscard();

enum class WakeCause : uint8_t { Button, Knob, Touch, Other };
// Cuts power if possible (battery: never returns). Otherwise light-sleeps until the
// button, knob or touch screen is used, then returns what woke it.
WakeCause sleepUntilInput(bool tryPowerOff);
void holdPower();

}  // namespace hw

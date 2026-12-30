// User settings. Edit, rebuild, flash. (Values the DSP protocol fixes live in lib/core.)
#pragma once
#include <stdint.h>

namespace cfg {

// ---- safety ---------------------------------------------------------------------------------
// Highest master volume the knob will set, in dB. 0 dB is the safe default; the DSP
// itself allows +6. A value already above this (set with the phone app) is not forced
// down, it just can't be raised further from the Dial.
constexpr int MASTER_MAX_DB = 0;
// Highest sub (CH9/CH10) gain the knob will set, in dB (DSP limit +6).
constexpr int SUB_MAX_DB = 6;
// A rise of more than this many dB within one knob burst waits for a press to confirm.
constexpr int JUMP_CONFIRM_DB = 6;
constexpr uint32_t JUMP_CONFIRM_TIMEOUT_MS = 5000;

// ---- sub channels (0-based: CH9 = 8, CH10 = 9) ----------------------------------------------
constexpr uint8_t SUB_CH_A = 8;
constexpr uint8_t SUB_CH_B = 9;

// ---- connect when used / power ---------------------------------------------------------------
// Car / USB power (this Dial has no battery): stay connected and never sleep; just turn the
// screen off when idle. The first touch, press or turn on a dark screen only wakes it.
// While the Dial holds the connection the phone app / PC tool can't connect: unplug the Dial,
// or set DISCONNECT_IDLE_MS (e.g. 30000) to free the DSP when idle ("connect when used").
constexpr uint32_t DISCONNECT_IDLE_MS = 0;      // 0 = stay connected
constexpr uint32_t SLEEP_IDLE_MS = 0;           // 0 = never sleep (counted from the last input)
constexpr uint32_t SCREEN_OFF_MS = 60000;       // turn the screen off after this idle time (0 = never)
constexpr uint32_t MODE_RETURN_MS = 10000;      // SUB / MEMORY go back to MASTER after this idle time
constexpr uint32_t SLEEP_HARD_MS = 120000;      // sleep even if a change is still being retried
constexpr uint32_t DIM_IDLE_MS = 20000;         // dim the backlight after this

// How to sleep:
//   SLEEP_AUTO   - try to cut power (HOLD/G46 low). On battery the Dial switches off
//                  completely (~2 uA) and only the WAKE button (or RTC) turns it on.
//                  On USB / car power that does nothing, so it falls back to light
//                  sleep, from which the button, knob or touch screen wake it.
//   SLEEP_LIGHT  - never cut power; always light sleep (wake by button, knob or touch;
//                  drains a battery in days rather than months).
enum SleepStyle { SLEEP_AUTO, SLEEP_LIGHT };
constexpr SleepStyle SLEEP_STYLE = SLEEP_AUTO;

// ---- display ---------------------------------------------------------------------------------
constexpr uint8_t BRIGHTNESS = 170;      // 0..255
constexpr uint8_t BRIGHTNESS_DIM = 40;
constexpr bool BEEP = true;              // short beeps on mute / confirm / load

// ---- input -----------------------------------------------------------------------------------
constexpr int ENCODER_COUNTS_PER_DETENT = 4;  // 64 pulses / 16 detents (M5 spec) - verify
constexpr bool ENCODER_REVERSE = true;        // flip if clockwise turns the volume down (true on this Dial)
constexpr uint32_t LONG_PRESS_MS = 700;
// TAP_CYCLES: one tap steps MASTER -> SUB -> MEMORY -> MASTER, instantly. In MEMORY, turn to
// another memory and tap twice to load it. false = the original 1/2/3-tap scheme.
constexpr bool TAP_CYCLES = true;
constexpr uint32_t TAP_GAP_MS = 350;  // only used when TAP_CYCLES is false
constexpr bool TOUCH_TAPS = true;  // touch-screen taps count like button presses
// Hold the button through power-on until "Forget DSP" shows to clear the saved address.
constexpr uint32_t FORGET_HOLD_MS = 4000;

// ---- BLE -------------------------------------------------------------------------------------
constexpr const char* DSP_NAME_PREFIX = "Car Music";  // advertises "Car Music(BLE)"
constexpr uint32_t SCAN_MS = 3000;
constexpr uint32_t BLE_CONNECT_TIMEOUT_MS = 7000;
constexpr uint32_t LINK_CONNECT_TIMEOUT_MS = 15000;  // whole attempt: scan + connect + CCCD

}  // namespace cfg

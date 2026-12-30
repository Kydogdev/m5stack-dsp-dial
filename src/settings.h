// Runtime-configurable settings persisted in NVS (Preferences) and edited via WebSerial.
#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <stdint.h>

#include "config.h"
#include "sixten_remote.h"

enum VoltagePos : uint8_t { VPOS_BOTTOM = 0, VPOS_TOP = 1, VPOS_UNDER = 2 };
enum VoltageSize : uint8_t { VSIZE_SMALL = 0, VSIZE_MEDIUM = 1, VSIZE_LARGE = 2 };
enum MediaTransport : uint8_t { MEDIA_USB = 0, MEDIA_BLE = 1, MEDIA_BOTH = 2 };

struct AppSettings {
  // ---- modes & features ----
  uint8_t enabledModes = sixten::MODE_MASTER | sixten::MODE_SUB | sixten::MODE_MEMORY;
  uint8_t modeOrder[4] = {0, 1, 2, 3};  // order of Mode values (0=Master,1=Sub,2=Memory,3=Media)
  uint16_t subChMask = (1u << cfg::SUB_CH_A) | (1u << cfg::SUB_CH_B);
  uint8_t mediaTransport = MEDIA_USB;  // 0 = USB HID only (no BLE), 1 = BLE HID, 2 = Both
  uint8_t mediaLongAction = (uint8_t)sixten::MediaLongAction::PlayPause;
  char bleName[24] = "SixTen Dial";

  // ---- audio & safety ----
  int8_t masterMaxDb = cfg::MASTER_MAX_DB;
  int8_t subMaxDb = cfg::SUB_MAX_DB;
  uint16_t stepCdb = 100;  // 50 (0.5 dB), 100 (1 dB), 200 (2 dB)
  uint8_t jumpConfirmDb = cfg::JUMP_CONFIRM_DB;  // 0 = disabled
  uint16_t jumpConfirmTimeoutMs = cfg::JUMP_CONFIRM_TIMEOUT_MS;

  // ---- screen & power ----
  uint32_t dimIdleMs = cfg::DIM_IDLE_MS;          // 0 = never dim
  uint32_t screenOffMs = cfg::SCREEN_OFF_MS;      // 0 = never turn off
  bool screenAlwaysOn = false;                    // overrides screenOffMs
  uint8_t brightness = cfg::BRIGHTNESS;           // 10..255
  uint8_t brightnessDim = cfg::BRIGHTNESS_DIM;    // 5..255
  uint32_t modeReturnMs = cfg::MODE_RETURN_MS;    // 0 = stay on chosen mode
  uint32_t disconnectIdleMs = cfg::DISCONNECT_IDLE_MS;  // 0 = stay connected
  uint32_t sleepIdleMs = cfg::SLEEP_IDLE_MS;      // 0 = never sleep
  uint8_t sleepStyle = (uint8_t)cfg::SLEEP_STYLE; // 0 = auto, 1 = light

  // ---- DSP voltage display ----
  bool voltageEnabled = true;
  uint8_t voltagePos = VPOS_BOTTOM;
  uint8_t voltageSize = VSIZE_SMALL;
  uint16_t voltageWarnCv = 1180;  // 11.80 V (0 = no warning)
  uint16_t voltagePollMs = 5000;

  // ---- display colors (RGB888 0xRRGGBB) ----
  uint32_t colBg = 0x000000;
  uint32_t colFg = 0xFFFFFF;
  uint32_t colTrack = 0x282828;
  uint32_t colMaster = 0x00FFFF;
  uint32_t colSub = 0xFF8C00;
  uint32_t colMem = 0xB800FF;
  uint32_t colMedia = 0x00E676;
  uint32_t colVoltage = 0x80D8FF;

  // ---- sound & input ----
  bool beep = cfg::BEEP;
  uint8_t beepVolume = 96;
  bool encoderReverse = cfg::ENCODER_REVERSE;
  uint8_t encoderCounts = cfg::ENCODER_COUNTS_PER_DETENT;
  bool touchTaps = cfg::TOUCH_TAPS;
  bool tapCycles = cfg::TAP_CYCLES;
  uint16_t tapGapMs = cfg::TAP_GAP_MS;
  uint16_t longPressMs = cfg::LONG_PRESS_MS;

  // ---- BLE / DSP ----
  char dspPrefix[24] = "Car Music";
  uint16_t allowedProid = sixten::PROID_SIXTEN;  // 0xF135 = SixTen, 0 = accept any ProId (e.g. Six12)
  uint16_t scanMs = cfg::SCAN_MS;
  uint16_t bleConnectTimeoutMs = cfg::BLE_CONNECT_TIMEOUT_MS;
  uint16_t linkConnectTimeoutMs = cfg::LINK_CONNECT_TIMEOUT_MS;

  // ---- custom memory preset names (appended at end for NVS migration; empty = use DSP name) ----
  char memNames[sixten::NUM_MEMORIES][sixten::PRESET_NAME_LEN + 1] = {"", "", "", "", "", ""};
  uint32_t colStatus = 0x00E640;  // "Connected" / "USB Ready" / "BLE Ready" / current memory color

  void resetDefaults();
  void clamp();
  void load(Preferences& prefs);
  void save(Preferences& prefs) const;
  sixten::RemoteConfig toRemoteConfig() const;

  // Lightweight JSON object serialization / partial update parsing (no external JSON lib).
  String toJson() const;
  bool applyJson(const String& json);

  static uint16_t rgb565(uint32_t rgb888) {
    uint8_t r = (uint8_t)((rgb888 >> 16) & 0xFF);
    uint8_t g = (uint8_t)((rgb888 >> 8) & 0xFF);
    uint8_t b = (uint8_t)(rgb888 & 0xFF);
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
  }
};

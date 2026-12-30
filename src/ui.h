// Round 240x240 screen: mode, big value with an arc, voltage overlay, media mode, connection state.
#pragma once
#include <stdint.h>

#include "settings.h"
#include "sixten_remote.h"

struct UiExtras {
  bool hidConnected = false;     // BLE HID connected
  bool usbHidConnected = false;  // USB HID mounted on host
  const char* hidName = "SixTen Dial";
  const char* mediaAction = nullptr;
  uint32_t mediaActionUntil = 0;
  int mediaPulseDir = 0;  // +1 vol up, -1 vol down, 0 idle
};

class Ui {
 public:
  void begin();
  // Redraws only when something visible changed (or every 400 ms for blinking items).
  void render(const sixten::Remote& r, const AppSettings& s, const UiExtras& ex, uint32_t now,
              int batteryPct, bool force = false);
  void splash(const char* line1, const char* line2 = nullptr, uint16_t color = 0xFFFF,
              const char* line3 = nullptr);
  void blank();

 private:
  void drawLevel(const sixten::Remote& r, const AppSettings& s, bool sub, uint32_t now);
  void drawMemory(const sixten::Remote& r, const AppSettings& s, uint32_t now);
  void drawMedia(const sixten::Remote& r, const AppSettings& s, const UiExtras& ex, uint32_t now);
  void drawVoltage(const sixten::Remote& r, const AppSettings& s, bool allowUnder);
  void drawStatus(const sixten::Remote& r, const AppSettings& s, uint32_t now, int batteryPct);
  uint32_t lastHash_ = 0;
  uint32_t lastDraw_ = 0;
  bool ok_ = false;
};

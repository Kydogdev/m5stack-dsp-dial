// Native ESP32-S3 USB HID Consumer Control (TinyUSB) for wired Android / PC media volume control.
// Coexists with USB CDC Serial (WebSerial config + logs) as a composite USB device.
#pragma once
#include <Arduino.h>
#include <stdint.h>

class UsbHid {
 public:
  static constexpr uint16_t KEY_VOL_UP = 0x00E9;
  static constexpr uint16_t KEY_VOL_DOWN = 0x00EA;
  static constexpr uint16_t KEY_MUTE = 0x00E2;
  static constexpr uint16_t KEY_PLAY_PAUSE = 0x00CD;
  static constexpr uint16_t KEY_NEXT = 0x00B5;
  static constexpr uint16_t KEY_PREV = 0x00B6;

  void begin();
  bool isConnected() const;  // true when mounted on a USB host (Android / PC), false on dumb charger
  void enqueue(uint16_t usageCode);
  void tick(uint32_t now);
  void clearQueue();

 private:
  static constexpr size_t QCAP = 24;
  uint16_t q_[QCAP] = {};
  uint8_t qHead_ = 0;
  uint8_t qTail_ = 0;
  bool keyDown_ = false;
  uint32_t nextAt_ = 0;
  bool started_ = false;
};

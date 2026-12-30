// BLE HID Consumer Control peripheral for Android media volume / playback control.
// Shares the NimBLE stack with BleTransport (dual-role: Central for DSP, Peripheral for Android).
#pragma once
#include <Arduino.h>
#include <stdint.h>

class NimBLEServer;
class NimBLEHIDDevice;
class NimBLECharacteristic;

class BleHid {
 public:
  // Consumer Control bitmasks (matches kHidReportMap)
  static constexpr uint8_t KEY_VOL_UP = 0x01;
  static constexpr uint8_t KEY_VOL_DOWN = 0x02;
  static constexpr uint8_t KEY_MUTE = 0x04;
  static constexpr uint8_t KEY_PLAY_PAUSE = 0x08;
  static constexpr uint8_t KEY_NEXT = 0x10;
  static constexpr uint8_t KEY_PREV = 0x20;

  // Starts the HID GATT server and begins advertising (assumes NimBLEDevice::init() already called).
  void begin(const char* deviceName);
  // Stops advertising and disconnects any connected Android host (e.g. entering Config Mode).
  void pause();
  // Resumes advertising when leaving Config Mode (if started).
  void resume();
  // Tears down references before NimBLEDevice::deinit().
  void end();

  // Queues a Consumer Control key press+release (non-blocking).
  void enqueue(uint8_t keyMask);
  // Drives press/release timing; call every loop.
  void tick(uint32_t now);

  bool isStarted() const { return started_; }
  bool isConnected() const { return connected_; }
  const char* deviceName() const { return name_; }

  static int bondCount();
  static void clearBonds();

  // Internal callbacks from NimBLEServerCallbacks
  void onPeerConnect(uint16_t connHandle);
  void onPeerDisconnect();

 private:
  void sendReport(uint8_t mask);

  bool started_ = false;
  bool paused_ = false;
  volatile bool connected_ = false;
  volatile uint16_t peerHandle_ = 0xFFFF;
  char name_[24] = "SixTen Dial";

  NimBLEServer* server_ = nullptr;
  NimBLEHIDDevice* hid_ = nullptr;
  NimBLECharacteristic* input_ = nullptr;

  // Simple ring queue of consumer keys to send with clean press/release spacing
  static constexpr size_t QCAP = 24;
  uint8_t q_[QCAP] = {};
  uint8_t qHead_ = 0;
  uint8_t qTail_ = 0;
  bool keyDown_ = false;
  uint32_t nextAt_ = 0;
};

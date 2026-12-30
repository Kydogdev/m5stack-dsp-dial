// NimBLE implementation of sixten::Transport, plus on-demand BLE scan & DSP test-connect
// used by the USB WebSerial config page.
//
// Only service AE30, its AE01 (write without response) and AE02 (notify + CCCD) are ever
// touched; services are discovered by UUID, so AE3A is never even enumerated.
//
// Threading: connecting (scan, connect, discovery, CCCD) runs on a worker task because
// those NimBLE calls block. Results and notifications are queued and handed to the Link
// from the Arduino loop via pump(), so the Link / Remote only ever run on one thread.
#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>

#include <string>
#include <vector>

#include "sixten_link.h"
#include "sixten_protocol.h"

class NimBLEClient;
class NimBLERemoteCharacteristic;

struct ScannedBleDevice {
  char name[36];
  char addr[20];
  uint8_t addrType;
  int rssi;
  bool hasAe30;
  bool nameMatch;
};

struct DspTestResult {
  bool ok = false;
  char error[64] = "";
  uint16_t proid = 0;
  uint8_t fw[3] = {0, 0, 0};
  bool voltageOk = false;
  uint16_t voltageCv = 0;
  bool masterOk = false;
  int16_t masterCdb = 0;
  bool masterMute = false;
  bool namesOk = false;
  char dspNames[sixten::NUM_MEMORIES][sixten::PRESET_NAME_LEN + 1] = {};
};

class BleTransport : public sixten::Transport {
 public:
  void begin(const char* deviceName = "SixTen Dial");  // NimBLE init + worker task
  void end();    // disconnect and de-init NimBLE (before sleeping / full restart)
  void pump(sixten::Link& link);  // deliver queued events; call every loop

  // runtime BLE settings
  void configure(const char* dspPrefix, uint16_t scanMs, uint16_t connectTimeoutMs);

  // remembered DSP (NVS is handled by the caller)
  void setSaved(const char* addr, uint8_t type);
  bool hasSaved() const { return savedValid_; }
  const char* savedAddress() const { return savedAddr_; }
  uint8_t savedType() const { return savedType_; }
  // address of the current connection, valid after onConnected
  const char* peerAddress() const { return peerAddr_; }
  uint8_t peerType() const { return peerType_; }

  // Config-mode helpers (call only while Link is closed / paused)
  void waitIdle(uint32_t maxMs = 8000);
  std::vector<ScannedBleDevice> scanNearby(uint32_t durationMs, bool includeAll);
  DspTestResult testConnectDsp(const char* addr, uint8_t addrType, uint16_t allowedProid,
                               uint32_t timeoutMs = 8000);

  // sixten::Transport
  void beginConnect(uint32_t session) override;
  bool write(const uint8_t* data, size_t n) override;
  void disconnect() override;

  // NimBLE callbacks (public for the callback shims)
  void onNotify(const uint8_t* data, size_t n);
  void onLinkDown();

 private:
  struct Ev {
    uint8_t type;
    uint8_t len;
    uint32_t session;
    uint8_t data[62];
  };
  enum : uint8_t { EV_CONNECTED, EV_FAILED, EV_DOWN, EV_NOTIFY };
  static void workerMain(void* arg);
  void doConnect(uint32_t session);
  void post(uint8_t type, uint32_t session, const uint8_t* d = nullptr, size_t n = 0);
  bool still(uint32_t session) const { return want_ == session; }
  bool nameMatches(const std::string& name) const;

  bool started_ = false;
  TaskHandle_t worker_ = nullptr;
  QueueHandle_t cmdQ_ = nullptr;
  QueueHandle_t evQ_ = nullptr;
  SemaphoreHandle_t mtx_ = nullptr;  // guards wr_ against concurrent teardown
  NimBLEClient* client_ = nullptr;
  NimBLERemoteCharacteristic* wr_ = nullptr;
  volatile uint32_t want_ = 0;  // session the worker should serve (0 = none)
  volatile uint32_t live_ = 0;  // session that is connected right now
  volatile bool busy_ = false;  // worker is inside doConnect
  char dspPrefix_[24] = "Car Music";
  uint16_t scanMs_ = 3000;
  uint16_t connectTimeoutMs_ = 7000;
  char savedAddr_[20] = "";
  uint8_t savedType_ = 0;
  bool savedValid_ = false;
  uint8_t directFails_ = 0;
  char peerAddr_[20] = "";
  uint8_t peerType_ = 0;

  // Temporary notify hook for config-mode testConnectDsp()
  volatile bool testing_ = false;
  sixten::FrameParser* testParser_ = nullptr;
};

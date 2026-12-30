// USB WebSerial JSON configuration interface.
// Lines sent from the browser: {"cmd":"hello"} / {"cmd":"set","settings":{...}} / etc.
// Responses are prefixed with "@CFG " so normal ESP32 debug logs never confuse the parser.
#pragma once
#include <Arduino.h>
#include <Preferences.h>

#include "ble_hid.h"
#include "ble_transport.h"
#include "settings.h"

class WebConfigCallbacks {
 public:
  virtual ~WebConfigCallbacks() {}
  virtual void onEnterConfig() = 0;
  virtual void onExitConfig(bool restartBle) = 0;
  virtual void onSettingsChanged(bool bleIdentityChanged) = 0;
  virtual void onConfigStatus(const char* line1, const char* line2) = 0;
};

class WebConfig {
 public:
  void begin(AppSettings* settings, Preferences* prefs, BleTransport* ble, WebConfigCallbacks* cb);
  void poll();
  bool active() const { return active_; }
  void forceExit();

 private:
  void handleLine(const String& line);
  void sendResp(const String& json);
  void sendHello(const char* cmdName);

  AppSettings* cfg_ = nullptr;
  Preferences* prefs_ = nullptr;
  BleTransport* ble_ = nullptr;
  WebConfigCallbacks* cb_ = nullptr;

  bool active_ = false;
  bool needBleRestart_ = false;
  String rxBuf_;
};

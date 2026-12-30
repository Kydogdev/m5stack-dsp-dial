// SixTen Dial: M5Stack Dial remote for the B2 Audio SixTen DSP over BLE, with optional
// dual-role Android BLE HID media volume control and USB WebSerial configuration.
#include <M5Unified.h>
#include <Preferences.h>

#include "ble_hid.h"
#include "ble_transport.h"
#include "config.h"
#include "hw.h"
#include "settings.h"
#include "sixten_link.h"
#include "sixten_remote.h"
#include "ui.h"
#include "usb_hid.h"
#include "web_config.h"

using namespace sixten;

static AppSettings g_cfg;
static BleTransport g_ble;
static BleHid g_hid;
static UsbHid g_usbHid;
static Remote g_remote;
static Link* g_link = nullptr;
static Ui g_ui;
static Gestures g_gest;
static Preferences g_prefs;
static WebConfig g_web;

static bool g_ignoreBtn = true;  // the press that powered us on / woke us is not a tap
static bool g_ignoreTouch = false;
static uint32_t g_ignoreKnobUntil = 0;
static LinkState g_lastState = LinkState::Disconnected;
static int g_battery = -1;
static uint32_t g_batteryAt = 0;
static uint8_t g_brightness = 0;
static bool g_screenOff = false;

static char g_mediaAct[20] = "";
static uint32_t g_mediaActUntil = 0;
static int g_mediaPulseDir = 0;

static void beep(uint16_t hz, uint32_t ms) {
  if (g_cfg.beep) M5.Speaker.tone(hz, ms);
}

static void setBrightness(uint8_t b) {
  if (b != g_brightness) {
    g_brightness = b;
    M5.Display.setBrightness(b);
  }
}

static bool wantsBleHid() {
  return (g_cfg.enabledModes & MODE_MEDIA) && g_cfg.mediaTransport != MEDIA_USB;
}

static bool wantsUsbHid() {
  return (g_cfg.enabledModes & MODE_MEDIA) && g_cfg.mediaTransport != MEDIA_BLE;
}

static UiExtras makeUiExtras(uint32_t now) {
  UiExtras ex;
  ex.hidConnected = g_hid.isConnected();
  ex.usbHidConnected = g_usbHid.isConnected();
  ex.hidName = g_cfg.bleName;
  if ((int32_t)(now - g_mediaActUntil) < 0) {
    ex.mediaAction = g_mediaAct;
    ex.mediaActionUntil = g_mediaActUntil;
    ex.mediaPulseDir = g_mediaPulseDir;
  }
  return ex;
}

static void showMediaFeedback(const char* txt, int dir, uint32_t now) {
  snprintf(g_mediaAct, sizeof g_mediaAct, "%s", txt);
  g_mediaActUntil = now + 900;
  g_mediaPulseDir = dir;
}

static void loadSavedDsp() {
  String addr = g_prefs.getString("addr", "");
  uint8_t type = g_prefs.getUChar("atype", 0);
  g_ble.setSaved(addr.c_str(), type);
  log_i("saved DSP: %s", addr.length() ? addr.c_str() : "(none, will scan)");
}

static void saveDspIfNew() {
  const char* a = g_ble.peerAddress();
  if (!a[0]) return;
  if (g_prefs.getString("addr", "") != a || g_prefs.getUChar("atype", 0) != g_ble.peerType()) {
    g_prefs.putString("addr", a);
    g_prefs.putUChar("atype", g_ble.peerType());
    g_ble.setSaved(a, g_ble.peerType());
    log_i("remembered DSP %s", a);
  }
}

// Hold the button through power-on to forget the remembered DSP.
static void checkForget() {
  if (!M5.BtnA.isPressed() && digitalRead(hw::PIN_BTN) != LOW) return;
  uint32_t t0 = millis();
  g_ui.splash("Keep holding", "to forget the DSP", 0xFE00);
  while (digitalRead(hw::PIN_BTN) == LOW) {
    if (millis() - t0 >= cfg::FORGET_HOLD_MS) {
      g_prefs.remove("addr");
      g_prefs.remove("atype");
      g_ui.splash("DSP forgotten", "will scan for it", 0x07E0);
      beep(2000, 120);
      while (digitalRead(hw::PIN_BTN) == LOW) delay(10);
      delay(800);
      return;
    }
    delay(10);
  }
}

static void applyRuntimeSettings() {
  hw::encoderConfigure(g_cfg.encoderCounts, g_cfg.encoderReverse);
  g_ble.configure(g_cfg.dspPrefix, g_cfg.scanMs, g_cfg.bleConnectTimeoutMs);
  g_gest.longPressMs = g_cfg.longPressMs;
  g_gest.tapGapMs = g_cfg.tapCycles ? 0 : g_cfg.tapGapMs;
  g_gest.maxTaps = (g_cfg.enabledModes & MODE_MEDIA) ? 4 : 3;
  M5.Speaker.setVolume(g_cfg.beep ? g_cfg.beepVolume : 0);
  if (g_link) {
    g_link->setConnectTimeout(g_cfg.linkConnectTimeoutMs);
    g_link->setAllowedProid(g_cfg.allowedProid);
  }
  g_remote.setConfig(g_cfg.toRemoteConfig());
}

static void startBleStack() {
  g_ble.begin(g_cfg.bleName);
  if (wantsBleHid()) {
    g_hid.begin(g_cfg.bleName);
  }
}

static void stopBleStack() {
  g_hid.end();
  g_ble.end();
}

static void wakeUp() {
  g_screenOff = false;
  g_ignoreBtn = true;
  g_ignoreTouch = true;
  g_ignoreKnobUntil = millis() + 300;  // the turn that woke us does not change anything
  g_gest.cancel();
  hw::encoderDiscard();
  setBrightness(g_cfg.brightness);
  g_remote.wake(millis());
  g_ui.render(g_remote, g_cfg, makeUiExtras(millis()), millis(), g_battery, true);
}

static void goToSleep() {
  log_i("idle: sleeping");
  g_remote.prepareSleep();
  uint32_t t0 = millis();
  while (millis() - t0 < 300) {  // let the disconnect go out
    g_ble.pump(*g_link);
    g_link->tick(millis());
    delay(5);
  }
  stopBleStack();
  setBrightness(0);
  M5.Display.sleep();
  M5.Display.waitDisplay();

  hw::WakeCause why = hw::sleepUntilInput(g_cfg.sleepStyle == 0);

  log_i("woke (cause %d)", (int)why);
  M5.Display.wakeup();
  setBrightness(g_cfg.brightness);
  startBleStack();
  wakeUp();
}

class ConfigHandler : public WebConfigCallbacks {
 public:
  void onEnterConfig() override {
    log_i("entering USB config mode; pausing BLE");
    g_screenOff = false;
    setBrightness(g_cfg.brightness);
    if (g_link) g_link->close();
    g_ble.waitIdle(4000);
    g_hid.pause();
    g_usbHid.clearQueue();
    g_ui.splash("CONFIG MODE", "USB Connected", 0x07FF, "Tap Dial to exit");
  }

  void onExitConfig(bool restartBle) override {
    log_i("exiting USB config mode (restartBle=%d)", (int)restartBle);
    applyRuntimeSettings();
    if (restartBle) {
      stopBleStack();
      delay(100);
      startBleStack();
    } else if (wantsBleHid()) {
      if (!g_hid.isStarted()) g_hid.begin(g_cfg.bleName);
      else g_hid.resume();
    } else {
      g_hid.pause();
    }
    wakeUp();
  }

  void onSettingsChanged(bool) override {
    applyRuntimeSettings();
    setBrightness(g_cfg.brightness);
    beep(3200, 20);
  }

  void onConfigStatus(const char* l1, const char* l2) override {
    g_ui.splash(l1, l2, 0x07FF, "Tap Dial to exit");
  }
};
static ConfigHandler g_cfgHandler;

void setup() {
  hw::holdPower();  // first thing: keep the power latch on when running from battery
  auto mc = M5.config();
  mc.serial_baudrate = 115200;
  mc.internal_spk = true;  // always init speaker so beep can be toggled at runtime
  mc.internal_mic = false;
  mc.internal_imu = false;
  mc.fallback_board = m5::board_t::board_M5Dial;
  M5.begin(mc);

  g_prefs.begin("sixten", false);
  g_cfg.load(g_prefs);

  setBrightness(g_cfg.brightness);
  M5.Speaker.setVolume(g_cfg.beep ? g_cfg.beepVolume : 0);
  g_ui.begin();
  g_ui.splash("SixTen Dial", "Starting...", AppSettings::rgb565(g_cfg.colMaster));

  checkForget();
  loadSavedDsp();

  hw::encoderBegin();
  applyRuntimeSettings();

  LinkConfig lc;
  lc.connectTimeoutMs = g_cfg.linkConnectTimeoutMs;
  lc.allowedProid = g_cfg.allowedProid;
  g_link = new Link(g_ble, g_remote, lc);
  g_remote.setLink(g_link);
  g_link->tick(millis());

  startBleStack();
  g_usbHid.begin();
  g_web.begin(&g_cfg, &g_prefs, &g_ble, &g_cfgHandler);
  wakeUp();
}

// The first touch, press or knob turn while the screen is black only turns it back on.
static void wakeScreenIfInput(uint32_t now) {
  if (!g_screenOff) return;
  bool touched = g_cfg.touchTaps && M5.Touch.getDetail().wasPressed();
  bool any = M5.BtnA.wasPressed() || touched || hw::encoderTakeDetents() != 0;
  if (!any) return;
  g_screenOff = false;
  setBrightness(g_cfg.brightness);
  g_ignoreBtn = true;
  g_ignoreTouch = true;
  g_ignoreKnobUntil = now + 300;
  g_gest.cancel();
  hw::encoderDiscard();
  g_remote.activity(now);
  g_ui.render(g_remote, g_cfg, makeUiExtras(now), now, g_battery, true);
}

void loop() {
  M5.update();
  uint32_t now = millis();

  // USB WebSerial config polling (always active)
  g_web.poll();
  if (g_web.active()) {
    // Allow physical button press to exit Config Mode if the browser closed unexpectedly
    if (g_ignoreBtn) {
      if (!M5.BtnA.isPressed()) g_ignoreBtn = false;
    } else if (M5.BtnA.wasPressed()) {
      g_web.forceExit();
    }
    hw::encoderDiscard();
    delay(5);
    return;
  }

  g_ble.pump(*g_link);
  g_hid.tick(now);
  g_usbHid.tick(now);
  wakeScreenIfInput(now);

  // ---- inputs ----
  if (g_ignoreBtn) {
    if (!M5.BtnA.isPressed()) g_ignoreBtn = false;
  } else {
    if (M5.BtnA.wasPressed()) g_gest.press(now);
    if (M5.BtnA.wasReleased()) g_gest.release(now);
  }
  if (g_cfg.touchTaps) {
    auto t = M5.Touch.getDetail();
    if (g_ignoreTouch) {
      if (!t.isPressed()) g_ignoreTouch = false;
    } else {
      if (t.wasPressed()) g_gest.press(now);
      if (t.wasReleased()) g_gest.release(now);
    }
  }
  int taps = 0;
  switch (g_gest.poll(now, taps)) {
    case Gestures::Taps:
      g_remote.taps(taps, now);
      beep(taps == 1 ? 3000 : 3600, 15);
      break;
    case Gestures::LongPress:
      g_remote.longPress(now);
      beep(g_remote.masterMuted() ? 1200 : 2400, 80);
      break;
    default:
      break;
  }
  int det = hw::encoderTakeDetents();
  if (det && (int32_t)(now - g_ignoreKnobUntil) >= 0) g_remote.knob(det, now);

  // ---- drain Android / PC HID media events (USB and/or BLE) ----
  int mSteps = g_remote.takeMediaSteps();
  if (mSteps != 0) {
    uint8_t bleKey = mSteps > 0 ? BleHid::KEY_VOL_UP : BleHid::KEY_VOL_DOWN;
    uint16_t usbKey = mSteps > 0 ? UsbHid::KEY_VOL_UP : UsbHid::KEY_VOL_DOWN;
    int n = mSteps > 0 ? mSteps : -mSteps;
    if (n > 10) n = 10;
    for (int i = 0; i < n; ++i) {
      if (wantsUsbHid()) g_usbHid.enqueue(usbKey);
      if (wantsBleHid()) g_hid.enqueue(bleKey);
    }
    showMediaFeedback(mSteps > 0 ? "VOL +" : "VOL -", mSteps > 0 ? 1 : -1, now);
  }
  if (g_remote.takeMediaPlayPause()) {
    if (wantsUsbHid()) g_usbHid.enqueue(UsbHid::KEY_PLAY_PAUSE);
    if (wantsBleHid()) g_hid.enqueue(BleHid::KEY_PLAY_PAUSE);
    showMediaFeedback("PLAY/PAUSE", 0, now);
  }
  if (g_remote.takeMediaMute()) {
    if (wantsUsbHid()) g_usbHid.enqueue(UsbHid::KEY_MUTE);
    if (wantsBleHid()) g_hid.enqueue(BleHid::KEY_MUTE);
    showMediaFeedback("MUTE", 0, now);
  }

  // ---- logic ----
  g_link->tick(now);
  g_remote.tick(now);
  LinkState st = g_link->state();
  if (st != g_lastState) {
    log_i("link: %s %s", linkStateName(st), g_link->detail());
    if (st == LinkState::Ready) saveDspIfNew();  // only after the handshake proved it's a SixTen
    g_lastState = st;
  }

  // ---- output ----
  if (now - g_batteryAt > 10000 || !g_batteryAt) {
    g_battery = M5.Power.getBatteryLevel();  // the Dial has no battery gauge: usually < 0
    g_batteryAt = now;
  }
  uint32_t idle = now - g_remote.lastInput();
  bool canBlack = !g_cfg.screenAlwaysOn && g_cfg.screenOffMs > 0;
  if (!g_screenOff && canBlack && idle > g_cfg.screenOffMs && !g_remote.hasUnsentWork()) {
    g_screenOff = true;
    setBrightness(0);
    g_ui.blank();
  }
  if (!g_screenOff) {
    bool dimmed = g_cfg.dimIdleMs > 0 && idle > g_cfg.dimIdleMs;
    setBrightness(dimmed ? g_cfg.brightnessDim : g_cfg.brightness);
    g_ui.render(g_remote, g_cfg, makeUiExtras(now), now, g_battery);
  }

  if (g_remote.wantSleep(now)) goToSleep();
  delay(2);
}

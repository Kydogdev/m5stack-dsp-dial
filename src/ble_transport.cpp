#include "ble_transport.h"

#include <NimBLEDevice.h>

#include <algorithm>
#include <string>

#include "config.h"

static const NimBLEUUID UUID_SVC("0000ae30-0000-1000-8000-00805f9b34fb");
static const NimBLEUUID UUID_WRITE("0000ae01-0000-1000-8000-00805f9b34fb");
static const NimBLEUUID UUID_NOTIFY("0000ae02-0000-1000-8000-00805f9b34fb");

static BleTransport* g_self = nullptr;

class ClientCb : public NimBLEClientCallbacks {
  void onDisconnect(NimBLEClient*, int reason) override {
    log_i("BLE disconnected, reason 0x%02X", reason);
    if (g_self) g_self->onLinkDown();
  }
};
static ClientCb g_clientCb;

void BleTransport::begin(const char* deviceName) {
  g_self = this;
  if (!cmdQ_) {
    cmdQ_ = xQueueCreate(4, sizeof(uint32_t));
    evQ_ = xQueueCreate(48, sizeof(Ev));
    mtx_ = xSemaphoreCreateMutex();
    xTaskCreatePinnedToCore(workerMain, "ble_conn", 6144, this, 2, &worker_, 0);
  }
  if (!NimBLEDevice::isInitialized()) {
    NimBLEDevice::init((deviceName && deviceName[0]) ? deviceName : "SixTen Dial");
    NimBLEDevice::setPower(9);  // dBm; the car cabin is small but metal
  }
  if (!client_) {
    client_ = NimBLEDevice::createClient();
    client_->setClientCallbacks(&g_clientCb, false);
  }
  client_->setConnectTimeout(connectTimeoutMs_);
  started_ = true;
}

void BleTransport::configure(const char* dspPrefix, uint16_t scanMs, uint16_t connectTimeoutMs) {
  snprintf(dspPrefix_, sizeof dspPrefix_, "%s", (dspPrefix && dspPrefix[0]) ? dspPrefix : "Car Music");
  scanMs_ = scanMs >= 1000 ? scanMs : 3000;
  connectTimeoutMs_ = connectTimeoutMs >= 2000 ? connectTimeoutMs : 7000;
  if (client_) client_->setConnectTimeout(connectTimeoutMs_);
}

void BleTransport::waitIdle(uint32_t maxMs) {
  for (uint32_t t0 = millis(); busy_ && millis() - t0 < maxMs;) delay(20);
}

void BleTransport::end() {
  disconnect();
  // never de-init NimBLE under a connect attempt that is still unwinding
  waitIdle(12000);
  delay(100);
  xSemaphoreTake(mtx_, portMAX_DELAY);
  wr_ = nullptr;
  xSemaphoreGive(mtx_);
  if (NimBLEDevice::isInitialized()) NimBLEDevice::deinit(true);  // also deletes client_
  client_ = nullptr;
  started_ = false;
  xQueueReset(evQ_);
}

void BleTransport::setSaved(const char* addr, uint8_t type) {
  snprintf(savedAddr_, sizeof savedAddr_, "%s", addr ? addr : "");
  savedType_ = type;
  savedValid_ = savedAddr_[0] != 0;
  directFails_ = 0;
}

// ---- Transport ------------------------------------------------------------------------------

void BleTransport::beginConnect(uint32_t session) {
  want_ = session;
  xQueueSend(cmdQ_, &session, 0);
}

bool BleTransport::write(const uint8_t* data, size_t n) {
  bool ok = false;
  xSemaphoreTake(mtx_, portMAX_DELAY);
  if (wr_ && client_ && client_->isConnected()) ok = wr_->writeValue(data, n, false);
  xSemaphoreGive(mtx_);
  return ok;
}

void BleTransport::disconnect() {
  want_ = 0;
  xSemaphoreTake(mtx_, portMAX_DELAY);
  wr_ = nullptr;
  xSemaphoreGive(mtx_);
  if (!started_ || !client_) return;
  if (NimBLEDevice::getScan()->isScanning()) NimBLEDevice::getScan()->stop();
  if (client_->isConnected()) client_->disconnect();
  else client_->cancelConnect();  // harmless if no connect is pending
}

// ---- events ---------------------------------------------------------------------------------

void BleTransport::post(uint8_t type, uint32_t session, const uint8_t* d, size_t n) {
  Ev e;
  e.type = type;
  e.session = session;
  e.len = (uint8_t)(n > sizeof e.data ? sizeof e.data : n);
  if (d && e.len) memcpy(e.data, d, e.len);
  if (xQueueSend(evQ_, &e, 0) != pdTRUE) log_w("BLE event queue full, dropped type %u", type);
}

void BleTransport::onNotify(const uint8_t* data, size_t n) {
  if (testing_ && testParser_) {
    xSemaphoreTake(mtx_, portMAX_DELAY);
    if (testing_ && testParser_) testParser_->feed(data, n);
    xSemaphoreGive(mtx_);
    return;
  }
  uint32_t s = live_;
  if (!s) return;
  while (n) {
    size_t k = n > sizeof(Ev::data) ? sizeof(Ev::data) : n;
    post(EV_NOTIFY, s, data, k);
    data += k;
    n -= k;
  }
}

void BleTransport::onLinkDown() {
  if (testing_) return;
  uint32_t s = live_;
  live_ = 0;
  if (s) post(EV_DOWN, s);
}

void BleTransport::pump(sixten::Link& link) {
  Ev e;
  while (xQueueReceive(evQ_, &e, 0) == pdTRUE) {
    switch (e.type) {
      case EV_CONNECTED: link.onConnected(e.session); break;
      case EV_FAILED: link.onConnectFailed(e.session, (sixten::ConnectFail)e.data[0]); break;
      case EV_DOWN: link.onDisconnected(e.session); break;
      case EV_NOTIFY: link.onData(e.data, e.len); break;
    }
  }
}

// ---- config-mode scan & test connect --------------------------------------------------------

bool BleTransport::nameMatches(const std::string& name) const {
  if (!dspPrefix_[0]) return false;
  return name.rfind(dspPrefix_, 0) == 0;
}

std::vector<ScannedBleDevice> BleTransport::scanNearby(uint32_t durationMs, bool includeAll) {
  std::vector<ScannedBleDevice> out;
  if (!started_ || !NimBLEDevice::isInitialized()) return out;
  disconnect();
  waitIdle(8000);

  NimBLEScan* scan = NimBLEDevice::getScan();
  scan->setActiveScan(true);
  scan->setInterval(60);
  scan->setWindow(50);
  if (durationMs < 1000) durationMs = 1000;
  if (durationMs > 10000) durationMs = 10000;
  NimBLEScanResults res = scan->getResults(durationMs, false);
  for (int i = 0; i < res.getCount(); ++i) {
    const NimBLEAdvertisedDevice* d = res.getDevice(i);
    std::string nm = d->getName();
    bool hasSvc = d->isAdvertisingService(UUID_SVC);
    bool nmMatch = nameMatches(nm);
    if (!includeAll && !hasSvc && !nmMatch) continue;
    ScannedBleDevice item{};
    snprintf(item.name, sizeof item.name, "%s", nm.c_str());
    snprintf(item.addr, sizeof item.addr, "%s", d->getAddress().toString().c_str());
    item.addrType = d->getAddress().getType();
    item.rssi = d->getRSSI();
    item.hasAe30 = hasSvc;
    item.nameMatch = nmMatch;
    out.push_back(item);
  }
  scan->clearResults();
  std::sort(out.begin(), out.end(), [](const ScannedBleDevice& a, const ScannedBleDevice& b) {
    bool am = a.hasAe30 || a.nameMatch;
    bool bm = b.hasAe30 || b.nameMatch;
    if (am != bm) return am > bm;
    return a.rssi > b.rssi;
  });
  return out;
}

DspTestResult BleTransport::testConnectDsp(const char* addr, uint8_t addrType,
                                           uint16_t allowedProid, uint32_t timeoutMs) {
  DspTestResult r;
  if (!started_ || !client_ || !addr || !addr[0]) {
    snprintf(r.error, sizeof r.error, "BLE not ready or no address");
    return r;
  }
  disconnect();
  waitIdle(8000);
  xQueueReset(evQ_);

  NimBLEAddress target(std::string(addr), addrType);
  client_->setConnectTimeout(timeoutMs);
  if (!client_->connect(target, true, false, false)) {
    client_->setConnectTimeout(connectTimeoutMs_);
    snprintf(r.error, sizeof r.error, "Connect failed (is phone app disconnected?)");
    return r;
  }

  auto cleanup = [&]() {
    xSemaphoreTake(mtx_, portMAX_DELAY);
    testing_ = false;
    testParser_ = nullptr;
    xSemaphoreGive(mtx_);
    if (client_->isConnected()) client_->disconnect();
    client_->setConnectTimeout(connectTimeoutMs_);
  };

  NimBLERemoteService* svc = client_->getService(UUID_SVC);
  if (!svc) {
    cleanup();
    snprintf(r.error, sizeof r.error, "No AE30 service on device");
    return r;
  }
  NimBLERemoteCharacteristic* wr = svc->getCharacteristic(UUID_WRITE);
  NimBLERemoteCharacteristic* nt = svc->getCharacteristic(UUID_NOTIFY);
  if (!wr || !nt || !wr->canWriteNoResponse()) {
    cleanup();
    snprintf(r.error, sizeof r.error, "AE01/AE02 characteristics missing");
    return r;
  }

  sixten::FrameParser parser;
  xSemaphoreTake(mtx_, portMAX_DELAY);
  testParser_ = &parser;
  testing_ = true;
  xSemaphoreGive(mtx_);

  bool sub = nt->subscribe(
      true, [](NimBLERemoteCharacteristic*, uint8_t* d, size_t n, bool) { if (g_self) g_self->onNotify(d, n); },
      true);
  if (!sub) {
    cleanup();
    snprintf(r.error, sizeof r.error, "CCCD subscribe failed");
    return r;
  }

  auto exchange = [&](uint16_t dst, uint16_t cmd, sixten::Frame& reply, uint32_t waitMs) -> bool {
    uint8_t buf[sixten::MAX_FRAME];
    size_t len = sixten::encodeFrame(dst, cmd, nullptr, 0, buf, sizeof buf);
    for (size_t off = 0; off < len; off += 20) {
      size_t k = (len - off > 20) ? 20 : (len - off);
      if (!wr->writeValue(buf + off, k, false)) return false;
      if (off + k < len) delay(15);
    }
    uint32_t t0 = millis();
    while (millis() - t0 < waitMs) {
      sixten::Frame f;
      bool got = false;
      xSemaphoreTake(mtx_, portMAX_DELAY);
      while (parser.next(f)) {
        if (f.cmd == cmd) {
          reply = f;
          got = true;
          break;
        }
      }
      xSemaphoreGive(mtx_);
      if (got) return true;
      delay(10);
    }
    return false;
  };

  sixten::Frame f;
  bool gotInfo = false;
  for (int tries = 0; tries < 3 && !gotInfo; ++tries) {
    gotInfo = exchange(sixten::BROADCAST, sixten::Cmd::DEV_INFO_GET, f, 1500);
  }
  if (!gotInfo) {
    cleanup();
    snprintf(r.error, sizeof r.error, "No SixTen handshake reply");
    return r;
  }

  sixten::DeviceInfo di;
  if (!sixten::decDeviceInfo(f.payload, f.len, di)) {
    cleanup();
    snprintf(r.error, sizeof r.error, "Bad device-info reply");
    return r;
  }
  r.proid = di.proid;
  memcpy(r.fw, di.fw, 3);
  bool proidOk = false;
  if (allowedProid == sixten::PROID_AUTO) proidOk = sixten::isKnownProid(di.proid);
  else if (allowedProid == 0) proidOk = (di.proid != 0 && di.proid != sixten::BROADCAST);
  else proidOk = (di.proid == allowedProid);
  if (!proidOk) {
    cleanup();
    if (allowedProid == sixten::PROID_AUTO)
      snprintf(r.error, sizeof r.error, "Unsupported ProId 0x%04X (expected F135 or F137)", (unsigned)di.proid);
    else
      snprintf(r.error, sizeof r.error, "Unsupported ProId 0x%04X (expected %04X)",
               (unsigned)di.proid, (unsigned)allowedProid);
    return r;
  }

  delay(30);
  if (exchange(di.proid, sixten::Cmd::VOLTAGE_GET, f, 1500)) {
    uint16_t cv = 0;
    if (sixten::decVoltage(f.payload, f.len, cv)) {
      r.voltageOk = true;
      r.voltageCv = cv;
    }
  }
  delay(30);
  if (exchange(di.proid, sixten::Cmd::MASTERVOL_GET, f, 1500)) {
    sixten::ChannelGain m;
    if (sixten::decMaster(f.payload, f.len, m)) {
      r.masterOk = true;
      r.masterCdb = m.gainCdb;
      r.masterMute = m.mute;
    }
  }
  delay(30);
  if (exchange(di.proid, sixten::Cmd::PRESET_NAME_MULTI_GET, f, 2500)) {
    sixten::PresetNames pn;
    if (sixten::decPresetNames(f.payload, f.len, pn)) {
      r.namesOk = true;
      for (int i = 0; i < sixten::NUM_MEMORIES; ++i) {
        int slot = sixten::FIRST_MEMORY_SLOT + i;
        if (pn.present[slot] && pn.names[slot][0]) {
          snprintf(r.dspNames[i], sizeof r.dspNames[i], "%s", pn.names[slot]);
        }
      }
    }
  }

  cleanup();
  r.ok = true;
  return r;
}

// ---- connect worker -------------------------------------------------------------------------

void BleTransport::workerMain(void* arg) {
  auto* self = static_cast<BleTransport*>(arg);
  for (;;) {
    uint32_t s;
    if (xQueueReceive(self->cmdQ_, &s, portMAX_DELAY) != pdTRUE) continue;
    // collapse queued requests: only the newest session matters
    uint32_t newer;
    while (xQueueReceive(self->cmdQ_, &newer, 0) == pdTRUE) s = newer;
    if (s && self->still(s) && self->started_) {
      self->busy_ = true;
      self->doConnect(s);
      self->busy_ = false;
    }
  }
}

void BleTransport::doConnect(uint32_t s) {
  using sixten::ConnectFail;
  uint8_t why;
  NimBLEAddress target;
  bool haveTarget = false;

  // 1. Remembered DSP: connect straight to it (twice), then fall back to scanning.
  if (savedValid_ && directFails_ < 2) {
    target = NimBLEAddress(std::string(savedAddr_), savedType_);
    haveTarget = true;
  } else {
    NimBLEScan* scan = NimBLEDevice::getScan();
    scan->setActiveScan(true);
    scan->setInterval(60);
    scan->setWindow(50);
    NimBLEScanResults res = scan->getResults(scanMs_, false);
    if (!still(s)) return;
    int best = -1000;
    for (int i = 0; i < res.getCount(); ++i) {
      const NimBLEAdvertisedDevice* d = res.getDevice(i);
      bool match;
      if (savedValid_) match = d->getAddress().toString() == std::string(savedAddr_);
      else match = nameMatches(d->getName()) || d->isAdvertisingService(UUID_SVC);
      if (match && d->getRSSI() > best) {
        best = d->getRSSI();
        target = d->getAddress();
        haveTarget = true;
      }
    }
    scan->clearResults();
    if (!haveTarget) {
      why = (uint8_t)ConnectFail::NotFound;
      post(EV_FAILED, s, &why, 1);
      return;
    }
    log_i("found DSP %s rssi %d", target.toString().c_str(), best);
    vTaskDelay(pdMS_TO_TICKS(300));  // gap between stopping the scan and connecting
    if (!still(s)) return;
  }

  // 2. Connect (no MTU exchange: the DSP sends 20-byte notifications regardless).
  bool direct = savedValid_ && directFails_ < 2;
  if (!client_->connect(target, true, false, false)) {
    if (direct) ++directFails_;
    why = (uint8_t)(direct ? ConnectFail::NotFound : ConnectFail::Error);
    if (still(s)) post(EV_FAILED, s, &why, 1);
    return;
  }
  auto fail = [&](ConnectFail f, const char* what) {
    log_w("connect: %s", what);
    client_->disconnect();
    uint8_t w = (uint8_t)f;
    if (still(s)) post(EV_FAILED, s, &w, 1);
  };
  if (!still(s)) {
    client_->disconnect();
    return;
  }
  // 3. Discover AE30 only, then its two characteristics.
  NimBLERemoteService* svc = client_->getService(UUID_SVC);
  if (!svc) return fail(ConnectFail::NoService, "no AE30 service");
  NimBLERemoteCharacteristic* wr = svc->getCharacteristic(UUID_WRITE);
  NimBLERemoteCharacteristic* nt = svc->getCharacteristic(UUID_NOTIFY);
  if (!wr || !nt) return fail(ConnectFail::NoService, "AE01/AE02 missing");
  if (!wr->canWriteNoResponse()) return fail(ConnectFail::NoService, "AE01 lacks write-without-response");
  // 4. Subscribe; returns only after the CCCD write is acknowledged (response = true).
  live_ = s;
  bool sub = nt->subscribe(
      true, [](NimBLERemoteCharacteristic*, uint8_t* d, size_t n, bool) { if (g_self) g_self->onNotify(d, n); },
      true);
  if (!sub) {
    live_ = 0;
    return fail(ConnectFail::Error, "CCCD write failed");
  }
  if (!still(s) || !client_->isConnected()) {
    live_ = 0;
    client_->disconnect();
    return;
  }
  directFails_ = 0;
  snprintf(peerAddr_, sizeof peerAddr_, "%s", target.toString().c_str());
  peerType_ = target.getType();
  xSemaphoreTake(mtx_, portMAX_DELAY);
  wr_ = wr;
  xSemaphoreGive(mtx_);
  log_i("connected to %s, AE02 subscribed", peerAddr_);
  post(EV_CONNECTED, s);
}

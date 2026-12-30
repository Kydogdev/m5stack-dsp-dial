#include "ble_hid.h"

#include <NimBLEDevice.h>
#include <NimBLEHIDDevice.h>

static BleHid* g_hid = nullptr;

// Pure Consumer Control descriptor (Report ID 1, 1 byte) so Android treats this as a
// media/volume controller without suppressing the on-screen soft keyboard.
static const uint8_t kHidReportMap[] = {
    0x05, 0x0C,  // Usage Page (Consumer)
    0x09, 0x01,  // Usage (Consumer Control)
    0xA1, 0x01,  // Collection (Application)
    0x85, 0x01,  //   Report ID (1)
    0x15, 0x00,  //   Logical Minimum (0)
    0x25, 0x01,  //   Logical Maximum (1)
    0x75, 0x01,  //   Report Size (1)
    0x95, 0x06,  //   Report Count (6)
    0x09, 0xE9,  //   Usage (Volume Increment)     0x01
    0x09, 0xEA,  //   Usage (Volume Decrement)     0x02
    0x09, 0xE2,  //   Usage (Mute)                 0x04
    0x09, 0xCD,  //   Usage (Play/Pause)           0x08
    0x09, 0xB5,  //   Usage (Scan Next Track)      0x10
    0x09, 0xB6,  //   Usage (Scan Previous Track)  0x20
    0x81, 0x02,  //   Input (Data,Var,Abs)
    0x75, 0x02,  //   Report Size (2)
    0x95, 0x01,  //   Report Count (1)
    0x81, 0x03,  //   Input (Const,Var,Abs) padding
    0xC0         // End Collection
};

class HidServerCb : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer*, NimBLEConnInfo& info) override {
    log_i("HID host connected: %s", info.getAddress().toString().c_str());
    if (g_hid) g_hid->onPeerConnect(info.getConnHandle());
  }
  void onDisconnect(NimBLEServer*, NimBLEConnInfo&, int reason) override {
    log_i("HID host disconnected (0x%02X)", reason);
    if (g_hid) g_hid->onPeerDisconnect();
  }
  void onAuthenticationComplete(NimBLEConnInfo& info) override {
    log_i("HID auth complete: enc=%d bonded=%d", info.isEncrypted(), info.isBonded());
  }
};
static HidServerCb g_hidCb;

void BleHid::begin(const char* deviceName) {
  g_hid = this;
  snprintf(name_, sizeof name_, "%s", (deviceName && deviceName[0]) ? deviceName : "SixTen Dial");
  if (!NimBLEDevice::isInitialized()) return;

  // Just Works bonding with Secure Connections for Android HID.
  // Does not force encryption on unencrypted Central connections (SixTen DSP).
  NimBLEDevice::setSecurityAuth(true, false, true);
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);

  if (!server_) {
    server_ = NimBLEDevice::createServer();
    server_->setCallbacks(&g_hidCb, false);
    server_->advertiseOnDisconnect(false);  // we control advertising explicitly

    hid_ = new NimBLEHIDDevice(server_);
    input_ = hid_->getInputReport(1);
    hid_->setManufacturer("SixTen Dial");
    hid_->setPnp(0x02, 0xE502, 0xA111, 0x0210);
    hid_->setHidInfo(0x00, 0x01);
    hid_->setReportMap((uint8_t*)kHidReportMap, sizeof(kHidReportMap));
    hid_->setBatteryLevel(100);
    server_->start();
  }

  started_ = true;
  paused_ = false;
  resume();
}

void BleHid::resume() {
  if (!started_ || !NimBLEDevice::isInitialized()) return;
  paused_ = false;
  if (connected_) return;
  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  if (!adv) return;
  adv->stop();
  adv->clearData();
  adv->setAppearance(GENERIC_HID);
  adv->addServiceUUID(hid_->getHidService()->getUUID());
  adv->setName(std::string(name_));
  adv->enableScanResponse(true);
  adv->setPreferredParams(0x06, 0x12);
  adv->start(0);
  log_i("HID advertising as '%s'", name_);
}

void BleHid::pause() {
  paused_ = true;
  if (!NimBLEDevice::isInitialized()) return;
  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  if (adv && adv->isAdvertising()) adv->stop();
  if (server_ && connected_ && peerHandle_ != 0xFFFF) {
    server_->disconnect(peerHandle_);
  }
  connected_ = false;
  peerHandle_ = 0xFFFF;
  qHead_ = qTail_ = 0;
  keyDown_ = false;
}

void BleHid::end() {
  pause();
  started_ = false;
  server_ = nullptr;
  delete hid_;
  hid_ = nullptr;
  input_ = nullptr;
}

void BleHid::onPeerConnect(uint16_t connHandle) {
  peerHandle_ = connHandle;
  connected_ = true;
}

void BleHid::onPeerDisconnect() {
  connected_ = false;
  peerHandle_ = 0xFFFF;
  keyDown_ = false;
  if (started_ && !paused_) resume();
}

void BleHid::enqueue(uint8_t keyMask) {
  if (!started_ || !connected_ || !keyMask) return;
  uint8_t next = (uint8_t)((qHead_ + 1) % QCAP);
  if (next == qTail_) return;  // queue full
  q_[qHead_] = keyMask;
  qHead_ = next;
}

void BleHid::sendReport(uint8_t mask) {
  if (!input_ || !connected_) return;
  input_->setValue(&mask, 1);
  input_->notify();
}

void BleHid::tick(uint32_t now) {
  if (!started_ || !connected_ || paused_) return;
  if ((int32_t)(now - nextAt_) < 0) return;
  if (keyDown_) {
    sendReport(0);
    keyDown_ = false;
    nextAt_ = now + 15;
    return;
  }
  if (qTail_ != qHead_) {
    uint8_t k = q_[qTail_];
    qTail_ = (uint8_t)((qTail_ + 1) % QCAP);
    sendReport(k);
    keyDown_ = true;
    nextAt_ = now + 15;
  }
}

int BleHid::bondCount() {
  if (!NimBLEDevice::isInitialized()) return 0;
  return NimBLEDevice::getNumBonds();
}

void BleHid::clearBonds() {
  if (!NimBLEDevice::isInitialized()) return;
  NimBLEDevice::deleteAllBonds();
}

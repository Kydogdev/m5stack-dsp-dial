#include "usb_hid.h"

#if SOC_USB_OTG_SUPPORTED && !ARDUINO_USB_MODE
#include <USB.h>
#include <USBHIDConsumerControl.h>
#include <tusb.h>

// Global instance so its constructor registers the TinyUSB HID interface descriptor
// before app_main() invokes USB.begin() for the composite CDC + HID device.
static USBHIDConsumerControl g_usbConsumer;
#endif

void UsbHid::begin() {
#if SOC_USB_OTG_SUPPORTED && !ARDUINO_USB_MODE
  g_usbConsumer.begin();
  started_ = true;
#endif
}

bool UsbHid::isConnected() const {
#if SOC_USB_OTG_SUPPORTED && !ARDUINO_USB_MODE
  return started_ && tud_mounted() && tud_hid_n_ready(0);
#else
  return false;
#endif
}

void UsbHid::clearQueue() {
  qHead_ = qTail_ = 0;
  if (keyDown_) {
#if SOC_USB_OTG_SUPPORTED && !ARDUINO_USB_MODE
    if (isConnected()) g_usbConsumer.release();
#endif
    keyDown_ = false;
  }
}

void UsbHid::enqueue(uint16_t usageCode) {
  if (!usageCode || !isConnected()) return;
  uint8_t next = (uint8_t)((qHead_ + 1) % QCAP);
  if (next == qTail_) return;
  q_[qHead_] = usageCode;
  qHead_ = next;
}

void UsbHid::tick(uint32_t now) {
#if SOC_USB_OTG_SUPPORTED && !ARDUINO_USB_MODE
  if (!started_) return;
  if ((int32_t)(now - nextAt_) < 0) return;
  if (keyDown_) {
    if (isConnected()) g_usbConsumer.release();
    keyDown_ = false;
    nextAt_ = now + 12;
    return;
  }
  if (qTail_ != qHead_) {
    uint16_t k = q_[qTail_];
    qTail_ = (uint8_t)((qTail_ + 1) % QCAP);
    if (isConnected()) {
      g_usbConsumer.press(k);
      keyDown_ = true;
      nextAt_ = now + 12;
    }
  }
#else
  (void)now;
#endif
}

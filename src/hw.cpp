#include "hw.h"

#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_sleep.h>

#include "config.h"

namespace hw {

// ---- quadrature encoder ------------------------------------------------------------------------
static volatile int32_t s_count = 0;
static volatile uint8_t s_prev = 0;
static int32_t s_taken = 0;
static int s_countsPerDetent = cfg::ENCODER_COUNTS_PER_DETENT;
static bool s_reverse = cfg::ENCODER_REVERSE;
// index = (prev AB << 2) | new AB ; +1 / -1 per valid transition, 0 for none / invalid
static const int8_t QDEC[16] = {0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0};

static void IRAM_ATTR encIsr() {
  uint8_t ab = (uint8_t)((gpio_get_level((gpio_num_t)PIN_ENC_A) << 1) | gpio_get_level((gpio_num_t)PIN_ENC_B));
  s_count += QDEC[(s_prev << 2) | ab];
  s_prev = ab;
}

void encoderBegin() {
  pinMode(PIN_ENC_A, INPUT_PULLUP);
  pinMode(PIN_ENC_B, INPUT_PULLUP);
  s_prev = (uint8_t)((digitalRead(PIN_ENC_A) << 1) | digitalRead(PIN_ENC_B));
  attachInterrupt(PIN_ENC_A, encIsr, CHANGE);
  attachInterrupt(PIN_ENC_B, encIsr, CHANGE);
}

void encoderEnd() {
  detachInterrupt(PIN_ENC_A);
  detachInterrupt(PIN_ENC_B);
}

void encoderConfigure(int countsPerDetent, bool reverse) {
  s_countsPerDetent = countsPerDetent >= 1 ? countsPerDetent : 4;
  s_reverse = reverse;
}

int encoderTakeDetents() {
  noInterrupts();
  int32_t c = s_count;
  interrupts();
  int32_t d = (c - s_taken) / s_countsPerDetent;  // truncates toward zero
  s_taken += d * s_countsPerDetent;
  return s_reverse ? -(int)d : (int)d;
}

void encoderDiscard() {
  noInterrupts();
  s_taken = s_count;
  interrupts();
}

// ---- power ---------------------------------------------------------------------------------------

void holdPower() {
  pinMode(PIN_HOLD, OUTPUT);
  digitalWrite(PIN_HOLD, HIGH);
}

WakeCause sleepUntilInput(bool tryPowerOff) {
  if (tryPowerOff) {
    // On battery this switches the Dial off for good (M5 docs: "set HOLD(GPIO46)=0 to
    // power off"); the WAKE button or an RTC alarm powers it on again into setup().
    digitalWrite(PIN_HOLD, LOW);
    delay(800);
    // Still running: USB or the 6-36 V terminal is powering us. HOLD stays low, so if
    // that supply goes away during light sleep the Dial simply turns off.
    log_i("still powered after HOLD=0: external supply, using light sleep");
  }

  // Light sleep: any digital GPIO can wake it (level triggered). Deep sleep is not used:
  // G40/41/42 are not RTC GPIOs on the ESP32-S3 and could not wake it.
  encoderEnd();
  const gpio_num_t pins[4] = {(gpio_num_t)PIN_BTN, (gpio_num_t)PIN_TOUCH_INT, (gpio_num_t)PIN_ENC_A,
                              (gpio_num_t)PIN_ENC_B};
  bool armed[4] = {false, false, false, false};
  for (int i = 0; i < 4; ++i) {
    int level = gpio_get_level(pins[i]);
    gpio_int_type_t t;
    if (i < 2) {
      if (level == 0) continue;  // button held / touch INT stuck low: would wake at once
      t = GPIO_INTR_LOW_LEVEL;
    } else {
      t = level ? GPIO_INTR_LOW_LEVEL : GPIO_INTR_HIGH_LEVEL;  // any movement of the knob
    }
    armed[i] = gpio_wakeup_enable(pins[i], t) == ESP_OK;
  }
  esp_sleep_enable_gpio_wakeup();
  Serial.flush();
  esp_light_sleep_start();

  WakeCause cause = WakeCause::Other;
  if (gpio_get_level(pins[0]) == 0) cause = WakeCause::Button;
  else if (gpio_get_level(pins[1]) == 0) cause = WakeCause::Touch;
  else if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_GPIO) cause = WakeCause::Knob;
  for (int i = 0; i < 4; ++i)
    if (armed[i]) gpio_wakeup_disable(pins[i]);
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
  holdPower();
  encoderBegin();
  encoderDiscard();
  return cause;
}

}  // namespace hw

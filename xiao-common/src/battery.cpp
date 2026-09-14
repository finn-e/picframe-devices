#include "battery.h"

#include <Arduino.h>

namespace XiaoCommon {

bool Battery::getPercentage(int& outPct) {
  pinMode(kEnablePin, OUTPUT);
  digitalWrite(kEnablePin, HIGH);
  delay(kSettleDelayMs);

  pinMode(kAdcPin, INPUT);
  uint32_t mv = analogReadMilliVolts(kAdcPin);

  digitalWrite(kEnablePin, LOW);

  if (mv == 0) {
    // analogReadMilliVolts has no exception path on Arduino-ESP32; treat a
    // zero reading (physically implausible with the divider in circuit) as
    // the error sentinel, matching battery.py returning None on exception.
    return false;
  }

  float voltage = (mv / 1000.0f) * kDividerScale;
  float pct = (voltage - kVMinVolts) / (kVMaxVolts - kVMinVolts) * 100.0f;
  int pctInt = static_cast<int>(pct);
  if (pctInt < 0) pctInt = 0;
  if (pctInt > 100) pctInt = 100;
  outPct = pctInt;
  return true;
}

bool Battery::isUsbConnected() { return false; }

}  // namespace XiaoCommon

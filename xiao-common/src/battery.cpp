#include "battery.h"

#include <Arduino.h>

namespace XiaoCommon {

bool Battery::getVoltageAndPercentage(float& outVolts, int& outPct) {
  pinMode(kEnablePin, OUTPUT);
  digitalWrite(kEnablePin, HIGH);
  delay(kSettleDelayMs);

  pinMode(kAdcPin, INPUT);
  uint32_t mvSum = 0;
  int samples = 0;
  for (int i = 0; i < 4; ++i) {
    uint32_t s = analogReadMilliVolts(kAdcPin);
    if (s > 0) {
      mvSum += s;
      ++samples;
    }
    if (i < 3) delay(1);
  }

  digitalWrite(kEnablePin, LOW);

  if (samples == 0) {
    // analogReadMilliVolts has no exception path on Arduino-ESP32; treat a
    // zero reading (physically implausible with the divider in circuit) as
    // the error sentinel, matching battery.py returning None on exception.
    return false;
  }

  uint32_t mv = mvSum / samples;
  float voltage = (mv / 1000.0f) * kDividerScale;
  float pct = (voltage - kVMinVolts) / (kVMaxVolts - kVMinVolts) * 100.0f;
  int pctInt = static_cast<int>(pct);
  if (pctInt < 0) pctInt = 0;
  if (pctInt > 100) pctInt = 100;
  Serial.printf("[battery] adc=%umV voltage=%.3fV pct=%d%%\n", mv, voltage, pctInt);
  outVolts = voltage;
  outPct = pctInt;
  return true;
}

bool Battery::getPercentage(int& outPct) {
  float unusedVolts = 0.0f;
  return getVoltageAndPercentage(unusedVolts, outPct);
}

bool Battery::isUsbConnected() { return false; }

}  // namespace XiaoCommon

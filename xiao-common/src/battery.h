#pragma once
// ==========================================================================
// XiaoCommon::Battery
//
// Ports XIAO-EE04-7in3/battery.py (identical to the 13in3 copy) to
// Arduino/C++. ADC on GPIO1 (A0), gate/enable pin GPIO6 (A5/D5) must be
// driven HIGH before sampling and LOW after. Uses analogReadMilliVolts()
// (calibrated) rather than raw analogRead(), mirroring the MicroPython
// switch to adc.read_uv() for the same reason: the ESP32-S3 ADC's nominal
// full-scale voltage under ATTN_11DB doesn't match reality closely enough
// for raw-code math to be trustworthy.
//
// No USB-presence sense pin exists on the EE04 board, so isUsbConnected()
// always returns false -- deep sleep always happens for real. See
// battery.py's module docstring for the same rationale.
// ==========================================================================

#include <cstdint>

namespace XiaoCommon {

class Battery {
 public:
  // Voltage-to-percentage mapping (li-ion linear approximation), ported
  // from battery.py's _V_MIN / _V_MAX / _SCALE.
  static constexpr float kVMinVolts = 3.3f;   // 0%
  static constexpr float kVMaxVolts = 4.2f;   // 100%
  // Voltage divider scale factor for the Seeed EE04/EE02 (2:1 divider on
  // GPIO1/GPIO6). Previous 7.16 value inflated every reading above 4.2V and
  // clamped reported battery percentage to 100%.
  static constexpr float kDividerScale = 2.0f;

  static constexpr int kAdcPin = 1;     // A0 - battery voltage divider output
  static constexpr int kEnablePin = 6;  // A5/D5 - HIGH before ADC read, LOW after
  static constexpr uint32_t kSettleDelayMs = 10;

  // Battery percentage thresholds, ported from generic/display_overlay.py
  // (lines ~148-168). Exposed for future panel-specific display code; this
  // module does no rendering itself.
  static constexpr int kCriticalBatteryPct = 20;  // < this: critical/red banner
  static constexpr int kLowPct = 20;              // 20-40%: red square
  static constexpr int kMidPct = 40;              // 40-60%: yellow square
  static constexpr int kHighPct = 60;             // >=60%: green square

  // Reads battery charge as an integer 0-100 via `outPct`. Returns false on
  // ADC error (outPct is left unset in that case), matching
  // get_battery_percentage()'s None-on-error behavior. The enable/gate pin
  // is always left LOW afterward, including on the error path.
  static bool getPercentage(int& outPct);

  // Same as getPercentage(), but also returns the calibrated battery voltage.
  static bool getVoltageAndPercentage(float& outVolts, int& outPct);

  // Always false: the EE04 board has no USB-presence sense pin, so deep
  // sleep always happens for real regardless of USB power. See class-level
  // comment / battery.py docstring for rationale. Flip this locally to
  // `true` only for interactive USB-tethered development builds.
  static bool isUsbConnected();
};

}  // namespace XiaoCommon

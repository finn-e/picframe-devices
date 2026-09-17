// Overrides arduino-esp32's weak getArduinoLoopTaskStackSize() (see
// cores/esp32/main.cpp) to give the Arduino loop task a bigger stack.
//
// Found on real hardware: the default 8192-byte loop task stack is not
// enough for this firmware's TLS usage (WiFiClientSecure/mbedTLS, used by
// every ApiClient HTTPS call and OTA) layered with JsonDocument/String
// locals during registration -- crashes with "Guru Meditation Error ...
// Stack canary watchpoint triggered (loopTask)" partway through the
// connected sequence. This is a well-known arduino-esp32 gotcha with
// HTTPS/TLS work run from the default loop task; bumping the stack is the
// documented fix (this override mechanism, not a build flag, because it's
// the one arduino-esp32 actually reads regardless of core-version-specific
// sdkconfig knob names).
//
// At global scope, no namespace: must match the exact weak symbol's
// signature to link against it.
#include <cstddef>

size_t getArduinoLoopTaskStackSize(void) {
  return 16384;
}

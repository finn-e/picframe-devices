#pragma once
// ==========================================================================
// XiaoCommon::OtaUpdater
//
// Device-side firmware OTA for the compiled Arduino ports (XIAO-EE04-7in3,
// XIAO-EE04-13in3). Unlike the MicroPython original's OTA (which overwrites
// .py source files on a filesystem and soft-resets -- see main.py's
// download_and_apply_update), this is real dual-bank ESP32 OTA: it asks the
// server for a `kind=bin` release, and if one is newer, streams it straight
// into the inactive app partition via arduino-esp32's HTTPUpdate, which
// flips the boot partition and reboots on success.
// ==========================================================================

#include <Arduino.h>

namespace XiaoCommon {

class OtaUpdater {
 public:
  // Checks serverUrl's /api/update?hw=<hwProfile>&kind=bin endpoint for a
  // firmware newer than FW_VERSION (a build-time macro -- see each board's
  // platformio.ini `build_flags`) and, if one is offered, downloads and
  // flashes it, then reboots. Meant to be called once per wake cycle from
  // the same call site that previously only logged a pending zip update --
  // it does not loop, retry, or poll on its own; a failure here is silently
  // absorbed and the caller continues its existing sequence on the current
  // firmware, to be retried naturally on the next scheduled wake.
  //
  // TLS trust matches ApiClient::beginRequest(): certificate verification
  // is disabled (WiFiClientSecure::setInsecure()) for https URLs, since
  // neither board ships a CA store. This is a deliberate, pre-existing
  // project choice we are matching, not something introduced here.
  //
  // ASSUMPTION / RISK (documented, not solved): the only thing preventing
  // a 7in3 device from being handed a 13in3 binary (or vice versa) is the
  // server keying its GitHub Release asset lookup off the `hw` query
  // param. There is no on-device signature/board-id check of the
  // downloaded image before flashing. If the server ever mismatches an
  // asset to the wrong hw_profile, HTTPUpdate may still catch gross
  // mismatches (e.g. a completely wrong image tripping the ESP32 image
  // header/magic-byte check, surfaced as HTTP_UE_BIN_VERIFY_HEADER_FAILED
  // or HTTP_UE_BIN_FOR_WRONG_FLASH), but a same-chip cross-board image
  // (both boards use the same seeed_xiao_esp32s3 target) would flash
  // successfully and only fail at runtime. We rely entirely on server-side
  // correctness for this; see also the partition-table caveat in
  // ota_updater.cpp about XIAO-EE04-13in3's single OTA app slot.
  static void checkAndApply(const String& serverUrl, const String& mac, const String& token,
                             const String& hwProfile);
};

}  // namespace XiaoCommon

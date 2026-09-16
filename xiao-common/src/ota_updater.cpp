#include "ota_updater.h"

#include <HTTPUpdate.h>
#include <WiFiClientSecure.h>

#include "api_client.h"

// FW_VERSION is supplied as a build_flag (-DFW_VERSION=\"x.y.z\") in each
// board's platformio.ini -- the single shared source of truth used both for
// the X-Firmware-Version header (via ApiClient::makeHeaders) and as the
// `version` query param on this OTA check. The fallback below only fires if
// a board's platformio.ini is ever missing the flag; it should not happen
// in normal builds.
#ifndef FW_VERSION
#define FW_VERSION "0.0.0-unknown"
#endif

namespace XiaoCommon {

void OtaUpdater::checkAndApply(const String& serverUrl, const String& mac, const String& token,
                                const String& hwProfile) {
  Serial.println("[OTA] checking for firmware update...");

  String url;
  bool ok = ApiClient::callUpdate(serverUrl, mac, token, hwProfile, FW_VERSION, FW_VERSION, url,
                                   "bin");
  if (!ok) {
    // Transport-level failure (couldn't even open the connection). Fail
    // soft: log and let the caller continue on current firmware. No retry
    // loop here -- the next scheduled wake cycle will try again naturally.
    Serial.println("[OTA] update check failed (transport error), skipping this cycle");
    return;
  }
  if (url.length() == 0) {
    Serial.println("[OTA] no update available");
    return;
  }

  Serial.printf("[OTA] update available, downloading: %s\n", url.c_str());

  // We handle the reboot ourselves (only after logging success) rather than
  // letting HTTPUpdate auto-reboot, so a flash failure is guaranteed to be
  // visible on serial before anything else happens.
  httpUpdate.rebootOnUpdate(false);

  // GitHub release-asset download URLs are always a 302 redirect to
  // objects.githubusercontent.com — HTTPUpdate does NOT follow redirects by
  // default (its handleUpdate() treats a 302 as "Wrong HTTP Code" and
  // aborts). Every real firmware download will hit this, not just a fluke.
  httpUpdate.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);

  // Match ApiClient::beginRequest()'s TLS trust model exactly: certificate
  // verification disabled for https, since neither board ships a CA store
  // (mirrors the MicroPython urequests behavior these ports replace).
  t_httpUpdate_return ret;
  WiFiClientSecure secureClient;
  WiFiClient plainClient;
  if (url.startsWith("https://")) {
    secureClient.setInsecure();
    ret = httpUpdate.update(secureClient, url);
  } else {
    ret = httpUpdate.update(plainClient, url);
  }

  switch (ret) {
    case HTTP_UPDATE_FAILED:
      // Covers network errors mid-download, a corrupt/truncated image, a
      // flash write error, and wrong-image checks HTTPUpdate itself
      // performs (bad header magic byte / wrong flash size class -- see
      // HTTP_UE_BIN_VERIFY_HEADER_FAILED / HTTP_UE_BIN_FOR_WRONG_FLASH in
      // HTTPUpdate.h). Deliberately fail soft: log the reason and return,
      // leaving the currently-running firmware untouched and bootable.
      Serial.printf("[OTA] update failed (%d): %s -- continuing on current firmware\n",
                    httpUpdate.getLastError(), httpUpdate.getLastErrorString().c_str());
      break;
    case HTTP_UPDATE_NO_UPDATES:
      // Server changed its mind between the callUpdate() probe and the
      // HTTPUpdate GET (e.g. a release was pulled). Not an error.
      Serial.println("[OTA] no update needed (server reported current on retry)");
      break;
    case HTTP_UPDATE_OK:
      Serial.println("[OTA] flash succeeded, rebooting into new firmware");
      delay(200);  // let the Serial.println above actually flush
      ESP.restart();
      break;
  }
}

}  // namespace XiaoCommon

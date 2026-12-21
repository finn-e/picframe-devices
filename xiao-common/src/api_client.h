#pragma once
// ==========================================================================
// XiaoCommon::ApiClient
//
// Ports generic/api.py to Arduino/HTTPClient. Mirrors each Python function
// as a static method with the same semantics (fail-soft where the Python
// version was fail-soft, exception/raise mapped to a bool return + out
// param elsewhere).
// ==========================================================================

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>

namespace XiaoCommon {

struct RefreshResult {
  int imageIndex = 0;
  String currentOrientation;
  uint32_t sleepInterval = 900;
};

class ApiClient {
 public:
  // NTP servers tried in order, mirroring generic/api.py's NTP_SERVERS.
  static constexpr const char* kNtpServer1 = "pool.ntp.org";
  static constexpr const char* kNtpServer2 = "time.nist.gov";
  static constexpr const char* kNtpServer3 = "time.google.com";

  // Syncs the system clock via SNTP using configTime() against the same
  // three servers as sync_ntp(). Arduino-ESP32's SNTP client tries them in
  // order internally, so unlike the Python version (which loops and
  // early-returns on first success) this issues one configTime() call and
  // polls time(nullptr) until it looks synced or timeoutMs elapses.
  // Returns true if the clock appears synced (time > year-2000 epoch).
  static bool syncNtp(uint32_t timeoutMs = 10000);

  // Sets Content-Type, X-Device-Mac, X-Device-Token, and (if fwVersion is
  // non-empty) X-Firmware-Version on `http`. Mirrors make_headers().
  static void makeHeaders(HTTPClient& http, const String& mac, const String& token,
                           const String& fwVersion = String());

  // GET /api/update?hw=<hwProfile>&version=<updateVersion>[&kind=<kind>]
  // Mirrors call_update: a non-200 response (including 404s the server may
  // use to say "nothing for this hw/version") is treated the same as "no
  // update" -- returns true with `outZipUrl` left empty. Only a transport-
  // level failure (couldn't even open the connection) returns false, which
  // callers should treat as "unknown, try again later" rather than "no
  // update", exactly like an uncaught exception would in the Python
  // version.
  //
  // `kind` is appended as a `&kind=<kind>` query param when non-empty; leave
  // it empty (the default) to preserve existing callers' behavior, which
  // rely on the server's default `kind=zip` (daily image-bundle updates).
  // OtaUpdater passes kind="bin" to request a firmware binary instead.
  static bool callUpdate(const String& serverUrl, const String& mac, const String& token,
                          const String& hwProfile, const String& updateVersion,
                          const String& fwVersion, String& outZipUrl,
                          const String& kind = String());

  // GET /api/daily-config. Returns true and populates `outDoc` on success
  // (HTTP 200), false otherwise (mirrors call_daily_config's raise).
  // When the server returns HTTP 410 (device deleted remotely), sets
  // `*outFactoryReset = true` if provided.
  static bool callDailyConfig(const String& serverUrl, const String& mac, const String& token,
                               const String& fwVersion, JsonDocument& outDoc,
                               bool* outFactoryReset = nullptr);

  // GET /api/daily-zip?version=<dailyZipVersion>, streamed to `destPath` on
  // LittleFS. Returns 1 if a new zip was downloaded, 0 if already current
  // (304/204), -1 on failure. Mirrors call_daily_zip.
  static int callDailyZip(const String& serverUrl, const String& mac, const String& token,
                           const String& dailyZipVersion, const String& destPath);

  // POST /api/refresh. `hasBattery` selects whether `batteryPct` is
  // included in the payload (mirrors battery=None being omitted). Returns
  // true and fills `outResult` on success, false otherwise (mirrors
  // call_refresh's raise). When the server returns HTTP 410 (device deleted
  // remotely), sets `*outFactoryReset = true` if provided.
  static bool callRefresh(const String& serverUrl, const String& mac, const String& token,
                           bool skip, bool hasBattery, int batteryPct,
                           RefreshResult& outResult, bool* outFactoryReset = nullptr);

  // POST /api/change-orientation. Fail-soft: always returns, errors are
  // swallowed (mirrors call_change_orientation's try/except with no raise).
  static void callChangeOrientation(const String& serverUrl, const String& mac,
                                     const String& token, const String& orientation);

  // POST /api/register with username+password. Returns true and fills
  // `outToken` on success, false otherwise (mirrors call_register's raise
  // on missing 'token' in the response). This is the thin generic/api.py
  // version -- most callers on these boards want registerWithCascade()
  // below instead.
  static bool callRegister(const String& serverUrl, const String& mac, const String& username,
                            const String& password, String& outToken);

  // Ports the full boot.py registration cascade (byte-identical between
  // XIAO-EE04-7in3 and XIAO-EE04-13in3, modulo hwProfile/resolution, which
  // are board constants the caller supplies): POST /api/register with
  // {mac, username, password, hw_profile, resolution}, trying:
  //   1. `storedToken` (if non-empty) as the password,
  //   2. on rejection, `adminPassword` (if non-empty) as the password,
  //   3. on continued rejection, an empty password ("re-pair window").
  // Returns true and fills `outToken` if any step yields a fresh token
  // that differs from `storedToken`; returns false if no step succeeded or
  // the token was unchanged (nothing new to persist) -- callers should
  // treat "false" as "keep using storedToken", matching boot.py's
  // behavior of leaving wifi_cfg['token'] alone in that case.
  // POST /api/deregister. Tells the server this frame has cleared its local
  // config (or acknowledges a queued remote reset). Fail-soft: returns true
  // on HTTP 200, false on any error.
  static bool callDeregister(const String& serverUrl, const String& mac, const String& token);

  static bool registerWithCascade(const String& serverUrl, const String& mac,
                                   const String& username, const String& storedToken,
                                   const String& adminPassword, const String& hwProfile,
                                   const String& resolution, String& outToken,
                                   bool* outFactoryReset = nullptr);
};

}  // namespace XiaoCommon

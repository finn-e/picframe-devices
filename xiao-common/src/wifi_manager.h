#pragma once
// ==========================================================================
// XiaoCommon::WifiManager
//
// Ports the STA-connect-with-retry logic from XIAO-EE04-*/boot.py and the
// AP-mode captive portal + STA reconfigure portal from
// XIAO-EE04-7in3/main.py (lines ~380-660) to Arduino WiFi.h/WebServer.h/
// DNSServer.h.
//
// Captive-portal DNS: uses Arduino-ESP32's DNSServer.h (answers every query
// with the AP's own IP) instead of hand-rolling UDP DNS parsing the way the
// MicroPython dns_thread() does -- functionally equivalent, much less code.
//
// Captive-portal HTTP redirect: mirrors the MicroPython logic of checking
// the Host header and 302-redirecting anything that isn't the AP IP or the
// `picframe.setup` hostname to http://192.168.4.1/. Additionally special-
// cases the common OS captive-portal probe paths (/generate_204,
// /hotspot-detect.html, /ncsi.txt, /connecttest.txt) so Android/iOS/Windows
// detect the portal faster -- this is an enhancement beyond the Python
// version's behavior, called out explicitly as a judgment call.
// ==========================================================================

#include <Arduino.h>
#include <DNSServer.h>
#include <IPAddress.h>
#include <WebServer.h>
#include <WiFi.h>

namespace XiaoCommon {

// Why AP-mode setup or the reconfigure portal was entered; used to render
// the right error banner. Mirrors the `reason` argument to
// start_ap_and_portal() in main.py.
enum class PortalReason {
  kSetup,        // no error banner
  kUnreachable,  // "Cannot reach PicFrames server" banner
  kWifiFailed,   // "Could not connect to Wi-Fi" banner
};

// Values the setup / reconfigure forms collect. `ssid` is only used/shown
// by the full AP setup portal; the STA reconfigure portal only touches
// serverUrl/username/token.
struct WifiSetupData {
  String ssid;
  String password;
  String serverUrl;
  String username;
  String token;
};

// Called by the portal loops once the user has POSTed a valid form and the
// values have already been merged into `data`; return true to accept and
// let the portal proceed to its post-save response + reboot, false to
// reject (kept simple: current callers always return true, but the hook
// exists for future validation).
using WifiSetupSavedCallback = void (*)(const WifiSetupData& data);

class WifiManager {
 public:
  static constexpr uint32_t kConnectAttemptTimeoutMs = 15000;
  static constexpr int kConnectAttempts = 3;
  static constexpr uint32_t kRadioResetOffMs = 500;
  static constexpr uint32_t kRadioResetOnMs = 200;

  static IPAddress apIp() { return IPAddress(192, 168, 4, 1); }

  // Returns the STA MAC as lowercase colon-hex, e.g. "aa:bb:cc:dd:ee:ff".
  // Mirrors ubinascii.hexlify(wlan.config('mac'), ':').decode().
  static String macAddress();

  // Connects to `ssid`/`password` in STA mode, mirroring boot.py: up to 3
  // attempts, each waiting up to 15s; on a WiFi.begin() failure or a
  // disconnected state that persists, toggles the radio off/on
  // (WiFi.mode(WIFI_OFF) -> delay(500) -> WIFI_STA -> delay(200)) before
  // retrying. Returns true if connected by the time attempts are
  // exhausted.
  static bool connectStation(const String& ssid, const String& password,
                             int maxAttempts = kConnectAttempts,
                             uint32_t attemptTimeoutMs = kConnectAttemptTimeoutMs);

  // ---- AP-mode captive portal (mirrors start_ap_and_portal) ----
  //
  // Starts the AP (SSID "PicFrame-<mac-no-colons>", open auth), a
  // DNSServer answering every query with kApIp, and a WebServer on port 80
  // serving the setup form. Blocks in a loop calling dnsServer.processNextRequest()
  // and webServer.handleClient() until the user POSTs valid data to /save,
  // at which point `onSaved` is invoked with the parsed form data and this
  // function returns true. Never returns false on its own (mirrors the
  // Python version's `while True`) -- callers wanting a timeout should not
  // rely on this returning; none of the current boards require a portal
  // timeout.
  static bool runApSetupPortal(const String& mac, PortalReason reason,
                                const WifiSetupData& current, WifiSetupSavedCallback onSaved);

  // ---- STA-mode reconfigure portal (mirrors start_sta_reconfigure_portal) ----
  //
  // Runs a simpler webserver on the existing STA connection's IP, serving
  // a form with just serverUrl/username/token (used when WiFi works but
  // the PicFrames server is unreachable). Blocks until /save is POSTed,
  // then invokes `onSaved` and returns.
  static void runStaReconfigurePortal(const String& mac, const WifiSetupData& current,
                                       WifiSetupSavedCallback onSaved);

 private:
  static void setupRoutes(WebServer& server, DNSServer& dns, const String& devId,
                           const String& mac, PortalReason reason, WifiSetupData& current,
                           WifiSetupSavedCallback onSaved, bool& savedFlag);
  static void setupReconfigureRoutes(WebServer& server, const String& devId, const String& ip,
                                      WifiSetupData& current, WifiSetupSavedCallback onSaved,
                                      bool& savedFlag);
  static bool isPortalHost(const String& host);
  static bool isCaptivePortalProbePath(const String& path);
};

}  // namespace XiaoCommon

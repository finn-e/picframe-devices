// ==========================================================================
// XIAO-EE04-13in3 main control loop -- ported from XIAO-EE04-13in3/main.py
// (MicroPython, proven on real hardware) onto xiao-common's WifiManager /
// ApiClient / ConfigStore / Battery.
//
// hw_profile / resolution: main.py hardcodes HW_PROFILE =
// 'Seeed-EE04-Spectra6-13in3' / RESOLUTION = '1600x1200'. Per the porting
// brief, this is stale/backwards -- the monorepo's top-level CLAUDE.md
// documents the canonical hw_profile as 'Seeed-EE02-Spectra6-13in3', and
// epd.py's own TRES command (0x61: 0x04B0=1200, 0x0640=1600) independently
// confirms the panel is 1200 wide x 1600 tall, not 1600x1200. This file
// uses the corrected values; main.py itself is left untouched (out of
// scope) -- see the porting report for the flag to fix it there too.
//
// Not ported (see porting report for full rationale):
//   - update.download_and_apply_update(): extracts .py files from a zip
//     onto a MicroPython filesystem. No C++ equivalent exists here --
//     ApiClient::callUpdate() is still called and logged, but a returned
//     zip URL is not downloaded/applied.
//   - (formerly) unzip.extract_zip() for daily.zip -- now ported via
//     XiaoCommon::ZipExtractor (promoted from XIAO-EE04-7in3's
//     zip_extractor.{h,cpp} into xiao-common, since it's pure zip/deflate
//     decompression with no board-specific code). ApiClient::callDailyZip()
//     downloads the archive and ZipExtractor::extract() unpacks it into
//     /images, mirroring main.py's wipe_images() + extract_zip() call.
//   - hard_reboot() (WDT-forced) and soft_reboot() both collapse to
//     esp_restart() -- there is no meaningful WDT-vs-soft distinction on
//     this Arduino core for our purposes.
//   - The AP-mode setup portal and STA reconfigure portal bodies
//     (SETUP_HTML / RECONFIG_HTML / dns_thread / recv_http_request) are
//     provided by XiaoCommon::WifiManager rather than reimplemented here;
//     see wifi_manager.h for the exact behavioral mapping.
// ==========================================================================

#include <Arduino.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <esp_sleep.h>

#include "api_client.h"
#include "battery.h"
#include "config_store.h"
#include "display_overlay.h"
#include "epd.h"
#include "ota_updater.h"
#include "wifi_manager.h"
#include "zip_extractor.h"

#ifndef FW_VERSION
#define FW_VERSION "0.0.0-unknown"
#endif

using XiaoCommon::ApiClient;
using XiaoCommon::Battery;
using XiaoCommon::ConfigStore;
using XiaoCommon::OtaUpdater;
using XiaoCommon::PortalReason;
using XiaoCommon::RefreshResult;
using XiaoCommon::WifiManager;
using XiaoCommon::WifiSetupData;
namespace ZipExtractor = XiaoCommon::ZipExtractor;

namespace {

// Corrected hw_profile/resolution -- see file header comment.
constexpr const char* kHwProfile = "Seeed-EE02-Spectra6-13in3";
constexpr const char* kResolution = "1200x1600";

constexpr int kKey1Pin = 2;  // check-in
constexpr int kKey2Pin = 3;  // orientation
constexpr int kKey3Pin = 5;  // skip

JsonDocument wifiCfg;
JsonDocument sdCfg;
String macStr;
String failReason;
uint8_t* frameBuf = nullptr;  // PSRAM-backed 960,000-byte scratch buffer

void hardReboot() {
  WiFi.mode(WIFI_OFF);
  esp_restart();
}
void softReboot() { hardReboot(); }

int getBatPct() {
  int pct;
  if (!Battery::getPercentage(pct)) return -1;
  if (pct < Battery::kLowPct && Battery::isUsbConnected()) return Battery::kLowPct;
  return pct;
}

String orientationOf() {
  const char* o = sdCfg["orientation"] | "landscape";
  return String(o);
}

String resolveImagePath(const String& basename) {
  String orientation = orientationOf();
  String suffix = (orientation.indexOf("landscape") >= 0) ? "_l.bin" : "_p.bin";
  return "/images/" + basename + suffix;
}

void wipeImages() {
  File dir = LittleFS.open("/images");
  if (!dir) return;
  File f = dir.openNextFile();
  while (f) {
    String name = f.name();
    bool isBin = name.endsWith(".bin");
    String fullPath = name.startsWith("/") ? name : String("/images/") + name;
    f.close();
    if (isBin) LittleFS.remove(fullPath);
    f = dir.openNextFile();
  }
  dir.close();
}

// Deep sleep with the corrected ext1 wake-source scheme the porting brief
// recommends (ext1 bitmask over both KEY1/KEY2, distinguished on wake via
// esp_sleep_get_ext1_wakeup_status()) rather than mixing ext0+ext1 the way
// main.py does -- a documented divergence, functionally equivalent.
void goToSleep(uint32_t seconds) {
  bool debug = sdCfg["debug"] | false;
  if (debug) {
    delay(seconds * 1000UL);
    esp_restart();
    return;
  }
  if (Battery::isUsbConnected()) {
    // No USB-sense pin on this board (see battery.h) -- this branch is
    // unreachable today but kept for parity with main.py's structure.
    delay(seconds * 1000UL);
    return;
  }
  WiFi.mode(WIFI_OFF);
  uint64_t mask = (1ULL << kKey1Pin) | (1ULL << kKey2Pin);
  esp_sleep_enable_ext1_wakeup(mask, ESP_EXT1_WAKEUP_ANY_LOW);
  esp_sleep_enable_timer_wakeup(static_cast<uint64_t>(seconds) * 1000000ULL);
  esp_deep_sleep_start();
}

// Renders one image (with overlays) and streams it to the panel, then
// sleeps. Buffers the full 960,000-byte frame in PSRAM (see epd.h/main.cpp
// header for why this differs from the driver-level streaming claim), then
// streams straight from that buffer -- no /tmp_render.bin intermediate
// file, unlike main.py (a deliberate improvement: saves ~1MB of flash
// writes per refresh on a wear-limited device).
void renderAndSleep(const String& imgPath, const String& orientation, uint32_t sleepInterval) {
  WiFi.mode(WIFI_OFF);
  int batPct = getBatPct();

  bool rendered = false;
  if (frameBuf != nullptr) {
    File f = LittleFS.open(imgPath, "r");
    if (f && f.size() == EPD13in3e::kFrameBytes) {
      f.read(frameBuf, EPD13in3e::kFrameBytes);
      f.close();

      String base = imgPath;
      int slash = base.lastIndexOf('/');
      if (slash >= 0) base = base.substring(slash + 1);
      if (base.endsWith(".bin")) base = base.substring(0, base.length() - 4);
      for (const char* suf : {"_l", "_p"}) {
        size_t slen = strlen(suf);
        if (base.length() >= slen && base.endsWith(suf)) {
          base = base.substring(0, base.length() - slen);
          break;
        }
      }

      JsonObject enabled = sdCfg["enabled"];
      JsonObject imgCfg = enabled[base.c_str()];
      const char* captionMode = imgCfg["caption_mode"] | "title";
      const char* description = imgCfg["description"] | "";

      DisplayOverlay::applyBatterySquare(frameBuf, batPct);
      DisplayOverlay::applyCaptionOverlay(frameBuf, imgPath.c_str(), captionMode, description,
                                          orientation.indexOf("portrait") >= 0, batPct);
      if (failReason.length() > 0) {
        DisplayOverlay::applyStatusOverlay(frameBuf, failReason.c_str());
      }

      if (sdCfg["debug"] | false) {
        String orientUpper = orientation;
        orientUpper.toUpperCase();
        String battStr = "BATT:" + String(batPct < 0 ? 100 : batPct) + "%";
        String imgStr = "IMG:" + base;
        String macLine = "MAC:" + macStr;
        DisplayOverlay::applyDebugOverlay(
            frameBuf, {macLine.c_str(), battStr.c_str(), orientUpper.c_str(), imgStr.c_str()});
      }

      EPD13in3e epd;
      epd.displayBuffer(frameBuf, EPD13in3e::kFrameBytes);
      rendered = true;
    } else if (f) {
      f.close();
    }
  }

  if (!rendered) {
    // PSRAM buffer unavailable or image size mismatch: fall back to the
    // driver's own file-streaming path with no overlays, rather than
    // crashing -- strictly better than the MicroPython build, which would
    // simply throw (main.py's `except Exception` -> fail_reason).
    EPD13in3e epd;
    if (!epd.displayFile(imgPath.c_str())) {
      failReason = "RENDER FAILED: file open/size mismatch";
    }
  }

  goToSleep(sleepInterval);
}

void drawMessageScreen(std::initializer_list<const char*> lines, const String& orientation) {
  if (frameBuf == nullptr) return;
  const char* logoFile =
      (orientation.indexOf("landscape") >= 0) ? "/picframes_logo_l.bin" : "/picframes_logo_p.bin";
  File f = LittleFS.open(logoFile, "r");
  if (f && f.size() == EPD13in3e::kFrameBytes) {
    f.read(frameBuf, EPD13in3e::kFrameBytes);
    f.close();
  } else {
    if (f) f.close();
    memset(frameBuf, 0x11, EPD13in3e::kFrameBytes);  // matches b'\x11' fill fallback
  }

  int scale = 2;
  int lineH = 8 * scale + 6;
  int totalH = static_cast<int>(lines.size()) * lineH;
  int textZoneTop = DisplayOverlay::kHeight * 3 / 4;
  int yStart = textZoneTop + (DisplayOverlay::kHeight / 4 - totalH) / 2;
  int i = 0;
  for (const char* line : lines) {
    DisplayOverlay::renderTextLine(frameBuf, line, yStart + i * lineH, scale);
    i++;
  }
  DisplayOverlay::applyBatterySquare(frameBuf, getBatPct());

  EPD13in3e epd;
  epd.displayBuffer(frameBuf, EPD13in3e::kFrameBytes);
}

// ---- Connected sequence (mirrors run_connected_sequence) ----

void runOfflineFallback();

void runConnectedSequence() {
  String serverUrl = wifiCfg["server_url"] | "https://picframes.treee.house";
  String token = wifiCfg["token"] | "";
  String updateVer = sdCfg["update_version"] | "";

  ApiClient::syncNtp();

  String zipUrl;
  if (!ApiClient::callUpdate(serverUrl, macStr, token, kHwProfile, updateVer, FW_VERSION,
                              zipUrl)) {
    failReason = "UPDATE CHECK FAILED: transport error";
    runOfflineFallback();
    return;
  }
  if (zipUrl.length() > 0) {
    // This is the daily image-bundle zip URL (kind=zip, the server's
    // default), not a firmware update -- it is downloaded further below via
    // callDailyZip(). Logged here only for visibility.
    Serial.println("Daily zip update available: " + zipUrl);
  }

  // Real firmware OTA: a separate, explicit kind=bin check against
  // FW_VERSION (see ota_updater.h). Runs once per wake cycle, same cadence
  // as the rest of this sequence -- fails soft on any error.
  OtaUpdater::checkAndApply(serverUrl, macStr, token, kHwProfile);

  JsonDocument dcfg;
  if (!ApiClient::callDailyConfig(serverUrl, macStr, token, updateVer, dcfg)) {
    failReason = "CONFIG FAILED";
    runOfflineFallback();
    return;
  }
  bool changed = false;
  for (const char* key : {"landscape_flipped", "portrait_flipped"}) {
    bool serverVal = dcfg[key] | false;
    bool curVal = wifiCfg[key] | false;
    if (curVal != serverVal) {
      wifiCfg[key] = serverVal;
      changed = true;
    }
  }
  if (changed) ConfigStore::saveWifiConfig(wifiCfg);
  if (!dcfg["debug"].isNull()) sdCfg["debug"] = dcfg["debug"].as<bool>();
  sdCfg["last_checkin"] = static_cast<long>(time(nullptr));
  ConfigStore::mergeDeviceConfig(sdCfg, dcfg.as<JsonObjectConst>());
  ConfigStore::saveDeviceConfig(sdCfg);

  // daily.zip: downloaded and extracted into /images (mirrors main.py's
  // wipe_images() + extract_zip('/images/daily.zip', '/images')).
  String dailyVer = sdCfg["daily_zip_version"] | "";
  int zipResult = ApiClient::callDailyZip(serverUrl, macStr, token, dailyVer, "/images/daily.zip");
  if (zipResult == 1) {
    wipeImages();
    if (!ZipExtractor::extract("/images/daily.zip", "/images")) {
      Serial.println("daily.zip extraction failed.");
    }
    LittleFS.remove("/images/daily.zip");
  } else if (zipResult < 0) {
    failReason = "ZIP FAILED";
    runOfflineFallback();
    return;
  }

  RefreshResult result;
  if (!ApiClient::callRefresh(serverUrl, macStr, token, /*skip=*/true, /*hasBattery=*/getBatPct() >= 0,
                              getBatPct(), result)) {
    failReason = "REFRESH FAILED";
    runOfflineFallback();
    return;
  }
  sdCfg["image_index"] = result.imageIndex;
  sdCfg["orientation"] = result.currentOrientation;
  sdCfg["sleep_interval"] = result.sleepInterval;
  ConfigStore::saveDeviceConfig(sdCfg);

  JsonArray images = sdCfg["images"];
  int idx = result.imageIndex;
  if (images.size() > 0 && idx < static_cast<int>(images.size())) {
    String basename = images[idx].as<const char*>();
    String imgPath = resolveImagePath(basename);
    if (!LittleFS.exists(imgPath)) {
      failReason = "IMAGE FILE MISSING";
      runOfflineFallback();
      return;
    }
    renderAndSleep(imgPath, result.currentOrientation, result.sleepInterval);
  } else {
    failReason = "PLAYLIST EMPTY";
    goToSleep(result.sleepInterval);
  }
}

void runOfflineFallback() {
  JsonArray images = sdCfg["images"];
  int idx = sdCfg["image_index"] | 0;
  String orient = orientationOf();
  uint32_t sleepInt = sdCfg["sleep_interval"] | 900;

  if (images.size() > 0 && idx < static_cast<int>(images.size())) {
    String basename = images[idx].as<const char*>();
    String imgPath = resolveImagePath(basename);
    if (LittleFS.exists(imgPath)) {
      renderAndSleep(imgPath, orient, sleepInt);
      return;
    }
  }

  String serverHost = wifiCfg["server_url"] | "https://picframes.treee.house";
  for (const char* prefix : {"https://", "http://"}) {
    if (serverHost.startsWith(prefix)) {
      serverHost = serverHost.substring(strlen(prefix));
      break;
    }
  }
  String hostTrunc = serverHost.substring(0, 44);
  if (failReason.length() > 0) {
    String reasonTrunc = failReason.substring(0, 76);
    drawMessageScreen({"NO IMAGES CACHED", "", "TO ADD PICS VISIT:", hostTrunc.c_str(), "",
                        "REASON:", reasonTrunc.c_str()},
                       orient);
  } else {
    drawMessageScreen({"NO IMAGES CACHED", "", "TO ADD PICS VISIT:", hostTrunc.c_str()}, orient);
  }

  if (WiFi.status() != WL_CONNECTED) {
    String ssidLine = "SSID: " + String(wifiCfg["ssid"] | "");
    String macNoColon = macStr;
    macNoColon.replace(":", "");
    String apLine = "PicFrame-" + macNoColon;
    drawMessageScreen({"WIFI CONNECTION FAILED", ssidLine.substring(0, 46).c_str(), "",
                        "TO RECONFIGURE CONNECT TO WI-FI:", apLine.c_str(),
                        "THEN VISIT: picframe.setup", "OR: 192.168.4.1"},
                       orient);
    WifiSetupData current;
    current.serverUrl = wifiCfg["server_url"] | "";
    current.username = wifiCfg["username"] | "";
    current.ssid = wifiCfg["ssid"] | "";
    WifiManager::runApSetupPortal(macStr, PortalReason::kWifiFailed, current,
                                   [](const WifiSetupData& data) {
                                     wifiCfg["ssid"] = data.ssid;
                                     wifiCfg["password"] = data.password;
                                     wifiCfg["server_url"] = data.serverUrl;
                                     wifiCfg["username"] = data.username;
                                     if (data.token.length() > 0) wifiCfg["token"] = data.token;
                                     ConfigStore::saveWifiConfig(wifiCfg);
                                     delay(500);
                                     softReboot();
                                   });
    return;
  }
  goToSleep(sleepInt);
}

// ---- Button actions (mirror action_toggle_orientation / action_key_skip /
// action_pwr_checkin) ----

void actionToggleOrientation() {
  String cur = orientationOf();
  String next;
  if (cur == "landscape") next = "portrait";
  else if (cur == "portrait") next = "landscape-upside-down";
  else if (cur == "landscape-upside-down") next = "portrait-upside-down";
  else next = "landscape";
  sdCfg["orientation"] = next;
  ConfigStore::saveDeviceConfig(sdCfg);
  String serverOrient = (next.indexOf("portrait") >= 0) ? "portrait" : "landscape";
  ApiClient::callChangeOrientation(wifiCfg["server_url"] | "", macStr, wifiCfg["token"] | "",
                                    serverOrient);
  delay(300);
  hardReboot();
}

void actionKeySkip() {
  ApiClient::syncNtp();
  RefreshResult result;
  int bat = getBatPct();
  if (ApiClient::callRefresh(wifiCfg["server_url"] | "", macStr, wifiCfg["token"] | "",
                              /*skip=*/true, bat >= 0, bat, result)) {
    sdCfg["image_index"] = result.imageIndex;
    sdCfg["orientation"] = result.currentOrientation;
    sdCfg["sleep_interval"] = result.sleepInterval;
    ConfigStore::saveDeviceConfig(sdCfg);
    JsonArray images = sdCfg["images"];
    int idx = result.imageIndex;
    if (images.size() > 0 && idx < static_cast<int>(images.size())) {
      renderAndSleep(resolveImagePath(images[idx].as<const char*>()), result.currentOrientation,
                      result.sleepInterval);
    } else {
      goToSleep(result.sleepInterval);
    }
  } else {
    goToSleep(sdCfg["sleep_interval"] | 900);
  }
}

void actionPwrCheckin() {
  sdCfg["daily_zip_version"] = "";
  ConfigStore::saveDeviceConfig(sdCfg);
  if (WiFi.status() != WL_CONNECTED) {
    String ssid = wifiCfg["ssid"] | "";
    String pwd = wifiCfg["password"] | "";
    if (ssid.length() > 0) {
      WifiManager::connectStation(ssid, pwd);
    }
  }
  if (WiFi.status() == WL_CONNECTED) {
    runConnectedSequence();
  } else {
    runOfflineFallback();
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(100);
  Serial.println("--- PicFrame EE04-13in3 (Arduino) starting ---");

  if (psramFound()) {
    frameBuf = static_cast<uint8_t*>(ps_malloc(EPD13in3e::kFrameBytes));
  }
  if (frameBuf == nullptr) {
    Serial.println("WARNING: PSRAM allocation failed -- falling back to no-overlay file streaming.");
  }

  LittleFS.begin(true);
  ConfigStore::begin();

  pinMode(kKey1Pin, INPUT_PULLUP);
  pinMode(kKey2Pin, INPUT_PULLUP);
  pinMode(kKey3Pin, INPUT_PULLUP);

  // Wake-cause routing: distinguish KEY1 vs KEY2 via the ext1 status
  // bitmask set in goToSleep(), rather than main.py's ext0+ext1 split --
  // see file header for why.
  bool wakeKey1 = false, wakeKey2 = false;
  if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT1) {
    uint64_t status = esp_sleep_get_ext1_wakeup_status();
    if (status & (1ULL << kKey1Pin)) wakeKey1 = true;
    if (status & (1ULL << kKey2Pin)) wakeKey2 = true;
  }

  delay(100);
  bool key1Pressed = wakeKey1 || digitalRead(kKey1Pin) == LOW;
  bool key2Pressed = wakeKey2 || digitalRead(kKey2Pin) == LOW;
  bool key3Pressed = digitalRead(kKey3Pin) == LOW;
  while (digitalRead(kKey1Pin) == LOW) delay(10);
  while (digitalRead(kKey2Pin) == LOW) delay(10);
  while (digitalRead(kKey3Pin) == LOW) delay(10);

  WiFi.mode(WIFI_STA);
  macStr = WifiManager::macAddress();
  Serial.println("Device MAC: " + macStr);

  ConfigStore::loadWifiConfig(wifiCfg);
  ConfigStore::loadDeviceConfig(sdCfg);

  if (key1Pressed) {
    actionPwrCheckin();
    return;
  }
  if (key2Pressed) {
    actionToggleOrientation();
    return;
  }
  if (key3Pressed) {
    actionKeySkip();
    return;
  }

  String ssid = wifiCfg["ssid"] | "";
  if (ssid.length() == 0) {
    Serial.println("No WiFi credentials -- starting AP.");
    String orientation = orientationOf();
    String macNoColon = macStr;
    macNoColon.replace(":", "");
    String apLine = "PicFrame-" + macNoColon;
    drawMessageScreen({"PICFRAME SETUP", "", "CONNECT TO WI-FI:", apLine.c_str(), "",
                        "THEN VISIT:", "http://192.168.4.1/"},
                       orientation);
    WifiSetupData current;
    current.serverUrl = wifiCfg["server_url"] | "https://picframes.treee.house";
    WifiManager::runApSetupPortal(macStr, PortalReason::kSetup, current,
                                   [](const WifiSetupData& data) {
                                     wifiCfg["ssid"] = data.ssid;
                                     wifiCfg["password"] = data.password;
                                     wifiCfg["server_url"] = data.serverUrl;
                                     wifiCfg["username"] = data.username;
                                     if (data.token.length() > 0) wifiCfg["token"] = data.token;
                                     ConfigStore::saveWifiConfig(wifiCfg);
                                     delay(500);
                                     softReboot();
                                   });
    return;
  }

  bool connected = WifiManager::connectStation(ssid, wifiCfg["password"] | "");
  if (!connected) {
    failReason = "WIFI FAILED: " + ssid;
    runOfflineFallback();
    return;
  }

  String serverUrl = wifiCfg["server_url"] | "https://picframes.treee.house";
  bool reachable = false, authFailed = false;
  {
    ApiClient::syncNtp(5000);
    String zipUrl;
    // callUpdate with version=0 is only used here as a cheap reachability
    // probe, matching main.py's raw urequests.get(.../api/update?...) check.
    reachable = ApiClient::callUpdate(serverUrl, macStr, "bad-probe-token", kHwProfile, "0", "",
                                        zipUrl);
    // Note: ApiClient::callUpdate() only distinguishes "200 with body" vs
    // "anything else" and does not expose the raw HTTP status, so it
    // cannot directly detect 401/403 the way main.py's urequests.get()
    // does. Auth failures surface later, via callDailyConfig's own
    // failure path in runConnectedSequence()/runOfflineFallback().
  }

  if (!reachable) {
    String ip = WiFi.localIP().toString();
    String macNoColon = macStr;
    macNoColon.replace(":", "");
    String hostname = "picframe-" + macNoColon.substring(macNoColon.length() - 8);
    hostname.toLowerCase();
    String orientation = orientationOf();
    drawMessageScreen({"CANNOT REACH SERVER", serverUrl.substring(0, 44).c_str(), "",
                        "TO RECONFIGURE VISIT:", ("http://" + ip + "/").c_str(),
                        ("http://" + hostname + ".local/").c_str()},
                       orientation);
    WifiSetupData current;
    current.serverUrl = serverUrl;
    current.username = wifiCfg["username"] | "";
    WifiManager::runStaReconfigurePortal(macStr, current, [](const WifiSetupData& data) {
      wifiCfg["server_url"] = data.serverUrl;
      wifiCfg["username"] = data.username;
      if (data.token.length() > 0) wifiCfg["token"] = data.token;
      ConfigStore::saveWifiConfig(wifiCfg);
      delay(500);
      hardReboot();
    });
    (void)authFailed;
    return;
  }

  runConnectedSequence();
}

void loop() {
  // All work happens in setup() before deep sleep / reboot; loop() is
  // unreachable in normal operation, matching main.py's script-style
  // top-level flow (no persistent loop).
}

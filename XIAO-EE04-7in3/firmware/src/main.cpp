// ==========================================================================
// XIAO-EE04-7in3 Arduino/PlatformIO port of main.py (+ boot.py's register
// cascade). Flow: check WiFi -> check server -> /api/update -> register ->
// /api/daily-config -> /api/daily-zip -> /api/refresh -> render -> sleep.
// Falls back to AP captive portal when WiFi/server is unreachable.
// Buttons (board order: Power switch, RST, KEY3, KEY2, KEY1, USB-C):
//   RST          = normal boot / full check-in
//   KEY1 (GPIO2) = tap: next photo (fast skip); hold ~2.5s: status display (ext0 wake)
//   KEY2 (GPIO3) = tap: toggle orientation; hold ~2.5s (+ refresh + ~2.5s): factory reset (ext1 wake)
//   KEY3 (GPIO5) = hold ~2.5s for Wi-Fi setup portal (ext1 wake)
//
// Judgment calls / known gaps vs. the MicroPython original -- see the
// final report for the full list:
//  - OTA firmware update: handled by XiaoCommon::OtaUpdater (kind=bin).
//  - Holding KEY3 for ~3s (at boot, or waking from sleep) forces the
//    Wi-Fi setup portal, even when cached images exist.
//  - All three keys wake from deep sleep independently (ext0 + ext1 ANY_LOW).
// ==========================================================================

#include <Arduino.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <vector>

#include "api_client.h"
#include "battery.h"
#include "config_store.h"
#include "display_overlay.h"
#include "epd.h"
#include "ota_updater.h"
#include "wifi_manager.h"
#include "zip_extractor.h"  // now provided by xiao-common (XiaoCommon::ZipExtractor)

#ifndef FW_VERSION
#define FW_VERSION "0.0.0-unknown"
#endif

using namespace XiaoCommon;

namespace {

constexpr int kKey1Pin = 2;  // tap: next photo, hold ~2.5s: status display
constexpr int kKey2Pin = 3;  // tap: toggle orientation, hold ~2.5s: factory reset
constexpr int kKey3Pin = 5;  // hold ~2.5s: Wi-Fi setup portal
constexpr uint32_t kStatusHoldMs = 2500;
constexpr uint32_t kWifiSetupHoldMs = 2500;
constexpr uint32_t kFactoryResetHoldMs = 2500;
constexpr uint32_t kFactoryResetConfirmMs = 2500;
constexpr uint32_t kFactoryResetReleaseDebounceMs = 60;
constexpr const char* kHwProfile = "Seeed-EE04-Spectra6-7in3";
constexpr const char* kResolution = "800x480";
constexpr size_t kFrameBytes = Epd7in3f::kFrameBytes;

String macStr;
JsonDocument wifiCfg;
JsonDocument sdCfg;
String failReason;

bool key1Pressed = false;
bool key2Pressed = false;
bool key3Pressed = false;
bool gFactoryResetReleased = false;
uint32_t gFactoryResetHighSince = 0;

// ---- small helpers mirroring main.py's module-level functions ----

String sdStr(const char* key, const char* def) {
  const char* v = sdCfg[key] | def;
  return String(v);
}

int getBatPct() {
  int pct;
  if (!Battery::getPercentage(pct)) return -1;  // -1 mirrors Python's None
  if (pct < 20 && Battery::isUsbConnected()) return 20;
  return pct;
}

void wipeAllInDir(const char* dirPath) {
  File dir = LittleFS.open(dirPath);
  if (!dir || !dir.isDirectory()) return;
  File entry = dir.openNextFile();
  std::vector<String> toRemove;
  String prefix = String(dirPath);
  if (!prefix.endsWith("/")) prefix += "/";
  while (entry) {
    String name = entry.name();
    String fullPath = name.startsWith("/") ? name : (prefix + name);
    toRemove.push_back(fullPath);
    entry = dir.openNextFile();
  }
  dir.close();
  for (auto& p : toRemove) LittleFS.remove(p);
}

void pollFactoryResetButton() {
  if (digitalRead(kKey2Pin) != LOW) {
    if (gFactoryResetHighSince == 0) {
      gFactoryResetHighSince = millis();
    } else if (millis() - gFactoryResetHighSince >= kFactoryResetReleaseDebounceMs) {
      gFactoryResetReleased = true;
    }
  } else {
    gFactoryResetHighSince = 0;
  }
}

bool shouldAbortFactoryResetBeforeRefresh() {
  pollFactoryResetButton();
  return gFactoryResetReleased;
}

void wipeImages() {
  File dir = LittleFS.open("/images");
  if (!dir || !dir.isDirectory()) return;
  File entry = dir.openNextFile();
  std::vector<String> toRemove;
  while (entry) {
    String name = entry.name();
    if (name.endsWith(".bin")) toRemove.push_back(String("/images/") + name);
    entry = dir.openNextFile();
  }
  dir.close();
  for (auto& p : toRemove) LittleFS.remove(p);
}

String resolveImagePath(const String& basename) {
  String orientation = sdStr("orientation", "landscape");
  String suffix = (orientation.indexOf("landscape") >= 0) ? "_l.bin" : "_p.bin";
  return "/images/" + basename + suffix;
}

void hardReboot() {
  Serial.println("Hard reboot...");
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  delay(100);
  ESP.restart();
}

void softReboot() { hardReboot(); }  // Arduino has no separate soft-reset primitive worth porting

void drawMessageScreen(const String lines[], size_t count, const String& orientation);

// Shows `lines` on the panel, then runs the AP setup portal pre-filled from
// the stored wifiCfg (so a pre-paired server_url/username/token survives),
// saves the result, and reboots.
void runApSetupPortalWithScreen(PortalReason reason, const String lines[], size_t lineCount,
                                const String& orientation) {
  drawMessageScreen(lines, lineCount, orientation);

  WifiSetupData current;
  current.ssid = wifiCfg["ssid"] | "";
  current.password = wifiCfg["password"] | "";
  current.serverUrl = wifiCfg["server_url"] | "https://picframes.treee.house";
  current.username = wifiCfg["username"] | "";
  current.token = wifiCfg["token"] | "";
  WifiManager::runApSetupPortal(macStr, reason, current, [](const WifiSetupData& d) {
    wifiCfg["ssid"] = d.ssid;
    wifiCfg["password"] = d.password;
    wifiCfg["server_url"] = d.serverUrl;
    wifiCfg["username"] = d.username;
    wifiCfg["token"] = d.token;
    ConfigStore::saveWifiConfig(wifiCfg);
  });
  delay(500);
  hardReboot();
}

bool ensureWifiConnected() {
  if (WiFi.status() == WL_CONNECTED) return true;
  String ssid = wifiCfg["ssid"] | String("");
  String pwd = wifiCfg["password"] | String("");
  if (ssid.length() == 0) return false;
  return WifiManager::connectStation(ssid, pwd);
}

void waitWithButtons(uint32_t seconds);
void startForcedWifiSetup();
void actionShowStatus();
void actionFactoryReset();
void actionRemoteFactoryReset();
void actionToggleOrientation();
void actionKeySkip();

void goToSleep(uint32_t seconds) {
  if (sdCfg["debug"] | false) {
    Serial.printf("DEBUG mode -- light sleep for %us\n", seconds);
    delay(seconds * 1000UL);
    ESP.restart();
    return;
  }
  if (Battery::isUsbConnected()) {
    Serial.printf("USB connected -- simulating sleep for %us\n", seconds);
    waitWithButtons(seconds);
    return;
  }

  Serial.printf("Deep sleeping for %us\n", seconds);
  // KEY1 (GPIO2) -> ext0, wakes on any press.
  // KEY2 (GPIO3) + KEY3 (GPIO5) -> ext1 ANY_LOW, distinguished on wake via
  // esp_sleep_get_ext1_wakeup_status(). KEY3 wakes are only acted on if held
  // ~3s (Wi-Fi setup); a short tap just goes back to sleep.
  esp_sleep_enable_ext0_wakeup((gpio_num_t)kKey1Pin, 0);
  uint64_t ext1Mask = (1ULL << kKey2Pin) | (1ULL << kKey3Pin);
  esp_sleep_enable_ext1_wakeup(ext1Mask, ESP_EXT1_WAKEUP_ANY_LOW);
  esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL);
  esp_deep_sleep_start();
}

void checkButtons() {
  if (digitalRead(kKey1Pin) == LOW) {
    delay(50);
    if (digitalRead(kKey1Pin) == LOW) {
      uint32_t holdStart = millis();
      while (digitalRead(kKey1Pin) == LOW) {
        if (millis() - holdStart >= kStatusHoldMs) {
          actionShowStatus();
          return;
        }
        delay(25);
      }
      actionKeySkip();
    }
  }
  if (digitalRead(kKey2Pin) == LOW) {
    delay(50);
    if (digitalRead(kKey2Pin) == LOW) {
      uint32_t holdStart = millis();
      while (digitalRead(kKey2Pin) == LOW) {
        if (millis() - holdStart >= kFactoryResetHoldMs) {
          actionFactoryReset();
          return;
        }
        delay(25);
      }
      actionToggleOrientation();
    }
  }
  if (digitalRead(kKey3Pin) == LOW) {
    delay(50);
    uint32_t holdStart = millis();
    while (digitalRead(kKey3Pin) == LOW) {
      if (millis() - holdStart >= kWifiSetupHoldMs) {
        startForcedWifiSetup();
        return;
      }
      delay(25);
    }
  }
}

void waitWithButtons(uint32_t seconds) {
  uint32_t end = millis() + seconds * 1000UL;
  while ((int32_t)(end - millis()) > 0) {
    checkButtons();
    delay(50);
  }
}

// ---- display ----

bool prepareMessageScreenFile(const String lines[], size_t count, const String& orientation,
                              const char* outPath) {
  const char* logoFile =
      (orientation.indexOf("landscape") >= 0) ? "/picframes_logo_l.bin" : "/picframes_logo_p.bin";
  uint8_t* buf = (uint8_t*)malloc(kFrameBytes);
  if (!buf) {
    Serial.println("prepareMessageScreenFile: OOM allocating frame buffer");
    return false;
  }
  File f = LittleFS.open(logoFile, "r");
  if (f) {
    f.read(buf, kFrameBytes);
    f.close();
  } else {
    memset(buf, 0x11, kFrameBytes);
  }

  int scale = 1;
  int lineH = 13;
  int totalH = count * lineH;
  bool isPortrait = orientation.indexOf("portrait") >= 0;
  if (isPortrait) {
    int yStart = 600 + (200 - totalH) / 2;
    for (size_t i = 0; i < count; i++) {
      DisplayOverlay::renderOutlinedTextLinePortrait(buf, lines[i], yStart + i * lineH, scale);
    }
  } else {
    int yStart = 360 + (120 - totalH) / 2;
    for (size_t i = 0; i < count; i++) {
      DisplayOverlay::renderOutlinedTextLine(buf, lines[i], yStart + i * lineH, scale);
    }
  }
  DisplayOverlay::applyBatterySquare(buf, getBatPct());

  File out = LittleFS.open(outPath, "w");
  bool ok = false;
  if (out) {
    ok = out.write(buf, kFrameBytes) == kFrameBytes;
    out.close();
  }
  free(buf);
  return ok;
}

void drawMessageScreen(const String lines[], size_t count, const String& orientation) {
  const char* outPath = "/msg_screen.bin";
  if (!prepareMessageScreenFile(lines, count, orientation, outPath)) return;

  Epd7in3f epd;
  epd.displayFile(outPath, orientation);
  LittleFS.remove(outPath);
}

void renderAndSleep(const String& imgPath, const String& orientation, uint32_t sleepInterval) {
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);

  int batPct = getBatPct();
  bool renderOk = false;

  uint8_t* buf = (uint8_t*)malloc(kFrameBytes);
  if (!buf) {
    Serial.println("renderAndSleep: OOM allocating 192KB frame buffer");
    failReason = "RENDER FAILED: OUT OF MEMORY";
  } else {
    File f = LittleFS.open(imgPath, "r");
    if (!f) {
      failReason = "RENDER FAILED: CANNOT OPEN IMAGE";
    } else {
      f.read(buf, kFrameBytes);
      f.close();

      int slash = imgPath.lastIndexOf('/');
      String baseName = (slash >= 0) ? imgPath.substring(slash + 1) : imgPath;
      if (baseName.endsWith(".bin")) baseName = baseName.substring(0, baseName.length() - 4);
      if (baseName.endsWith("_l") || baseName.endsWith("_p"))
        baseName = baseName.substring(0, baseName.length() - 2);

      JsonObject imgCfg = sdCfg["enabled"][baseName];
      String captionMode = imgCfg["caption_mode"] | "title";
      String description = imgCfg["description"] | "";
      bool isPortrait = orientation.indexOf("portrait") >= 0;

      bool aboveCritical = DisplayOverlay::applyBatterySquare(buf, batPct);
      bool shiftForCritical = (batPct >= 0 && !aboveCritical);
      DisplayOverlay::applyCaptionOverlay(buf, imgPath, captionMode, description, isPortrait,
                                          shiftForCritical);
      if (failReason.length() > 0) {
        DisplayOverlay::applyStatusOverlay(buf, failReason);
      }

      const char* tmpPath = "/tmp_render.bin";
      File out = LittleFS.open(tmpPath, "w");
      if (out) {
        out.write(buf, kFrameBytes);
        out.close();
        free(buf);
        buf = nullptr;

        Epd7in3f epd;
        renderOk = epd.displayFile(tmpPath, orientation);
        LittleFS.remove(tmpPath);
        if (renderOk) Serial.println("Display updated.");
      } else {
        failReason = "RENDER FAILED: CANNOT WRITE TMP FILE";
      }
    }
    if (buf) free(buf);
  }

  goToSleep(sleepInterval);
}

// ---- connected / offline sequences ----

void runOfflineFallback() {
  Serial.println("Offline -- using /images/ cache.");
  JsonArray images = sdCfg["images"];
  int idx = sdCfg["image_index"] | 0;
  String orient = sdStr("orientation", "landscape");
  uint32_t sleepInt = sdCfg["sleep_interval"] | 900;

  if (images.size() > 0 && idx < (int)images.size()) {
    String basename = images[idx].as<String>();
    String imgPath = resolveImagePath(basename);
    if (LittleFS.exists(imgPath)) {
      renderAndSleep(imgPath, orient, sleepInt);
      return;
    }
  }
  Serial.println("No cached image.");
  if (!(WiFi.status() == WL_CONNECTED)) {
    String macNc = macStr;
    macNc.replace(":", "");
    String ssid = sdCfg["ssid"] | "";
    String lines[] = {
        "WIFI CONNECTION FAILED",
        "SSID: " + (wifiCfg["ssid"] | String("")),
        "",
        "TO RECONFIGURE CONNECT TO WI-FI:",
        "PicFrame-" + macNc,
        "THEN VISIT: picframe.setup",
        "OR: 192.168.4.1",
    };
    runApSetupPortalWithScreen(PortalReason::kWifiFailed, lines,
                               sizeof(lines) / sizeof(lines[0]), orient);
    return;
  }

  String serverHost = wifiCfg["server_url"] | String("https://picframes.treee.house");
  for (const char* prefix : {"https://", "http://"}) {
    if (serverHost.startsWith(prefix)) {
      serverHost = serverHost.substring(strlen(prefix));
      break;
    }
  }
  String lines[5];
  size_t n = 0;
  lines[n++] = "NO IMAGES CACHED";
  lines[n++] = "";
  lines[n++] = "TO ADD PICS VISIT:";
  lines[n++] = serverHost.substring(0, 44);
  if (failReason.length() > 0) {
    lines[n++] = "REASON: " + failReason.substring(0, 68);
  }
  drawMessageScreen(lines, n, orient);
  goToSleep(sleepInt);
}

void runConnectedSequence() {
  String serverUrl = wifiCfg["server_url"] | String("https://picframes.treee.house");
  String token = wifiCfg["token"] | String("");

  ApiClient::syncNtp();

  // Real firmware OTA: an explicit kind=bin check against
  // FW_VERSION (see ota_updater.h). Runs once per wake cycle, same cadence
  // as the rest of this sequence -- fails soft on any error.
  OtaUpdater::checkAndApply(serverUrl, macStr, token, kHwProfile);

  // Registration cascade (ported from boot.py, now run here since there is
  // no separate boot-stage equivalent in this firmware).
  {
    String adminPw = wifiCfg["admin_password"] | String("");
    String newToken;
    bool factoryReset = false;
    Serial.printf("[register] username=%s storedToken.len=%d adminPassword.len=%d\n",
                  (wifiCfg["username"] | String("")).c_str(), token.length(), adminPw.length());
    if (ApiClient::registerWithCascade(serverUrl, macStr, wifiCfg["username"] | String(""),
                                        token, adminPw, kHwProfile, kResolution, newToken,
                                        &factoryReset)) {
      wifiCfg["token"] = newToken;
      ConfigStore::saveWifiConfig(wifiCfg);
      token = newToken;
      Serial.println("Device token updated via registration cascade.");
    } else if (factoryReset) {
      actionRemoteFactoryReset();
      return;
    } else {
      Serial.println("[register] cascade returned false -- no new token persisted");
    }
  }

  JsonDocument dcfg;
  bool factoryReset = false;
  if (!ApiClient::callDailyConfig(serverUrl, macStr, token, FW_VERSION,
                                   dcfg, &factoryReset)) {
    if (factoryReset) {
      actionRemoteFactoryReset();
      return;
    }
    failReason = "CONFIG FAILED";
    runOfflineFallback();
    return;
  }
  bool wifiChanged = false;
  for (const char* key : {"landscape_flipped", "portrait_flipped"}) {
    bool serverVal = dcfg[key] | false;
    if ((bool)(wifiCfg[key] | false) != serverVal) {
      wifiCfg[key] = serverVal;
      wifiChanged = true;
    }
  }
  if (wifiChanged) ConfigStore::saveWifiConfig(wifiCfg);
  if (!dcfg["debug"].isNull()) sdCfg["debug"] = (bool)dcfg["debug"];
  sdCfg["last_checkin"] = (uint32_t)time(nullptr);
  sdCfg["last_ip"] = WiFi.localIP().toString();
  ConfigStore::mergeDeviceConfig(sdCfg, dcfg.as<JsonObjectConst>());
  ConfigStore::saveDeviceConfig(sdCfg);

  String dailyVer = sdCfg["daily_zip_version"] | String("");
  int zipResult =
      ApiClient::callDailyZip(serverUrl, macStr, token, dailyVer, "/images/daily.zip");
  if (zipResult < 0) {
    failReason = "ZIP FAILED";
    runOfflineFallback();
    return;
  }
  if (zipResult == 1) {
    wipeImages();
    ZipExtractor::extract("/images/daily.zip", "/images");
    LittleFS.remove("/images/daily.zip");
    if (!dcfg["daily_zip_version"].isNull())
      sdCfg["daily_zip_version"] = dcfg["daily_zip_version"];
    ConfigStore::saveDeviceConfig(sdCfg);
  }

  // Every refresh call in main.py sends skip=true, on both the periodic
  // connected-sequence path and the KEY3 manual-skip path -- there is no
  // skip=false branch to preserve, confirmed by reading main.py in full.
  RefreshResult result;
  int batPct = getBatPct();
  if (!ApiClient::callRefresh(serverUrl, macStr, token, /*skip=*/true, batPct >= 0, batPct,
                               result, &factoryReset)) {
    if (factoryReset) {
      actionRemoteFactoryReset();
      return;
    }
    failReason = "REFRESH FAILED";
    runOfflineFallback();
    return;
  }
  sdCfg["image_index"] = result.imageIndex;
  sdCfg["orientation"] = result.currentOrientation;
  sdCfg["sleep_interval"] = result.sleepInterval;
  ConfigStore::saveDeviceConfig(sdCfg);

  JsonArray images = sdCfg["images"];
  if (images.size() > 0 && result.imageIndex < (int)images.size()) {
    String imgPath = resolveImagePath(images[result.imageIndex].as<String>());
    if (!LittleFS.exists(imgPath)) {
      failReason = "IMAGE FILE MISSING";
      runOfflineFallback();
      return;
    }
    renderAndSleep(imgPath, result.currentOrientation, result.sleepInterval);
  } else {
    failReason = "PLAYLIST EMPTY";
    goToSleep(sdCfg["sleep_interval"] | 900);
  }
}

void actionShowStatus() {
  Serial.println("KEY1 held -- rendering status display");
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);

  DisplayOverlay::StatusScreenInfo info;
  info.deviceName = sdStr("device_name", macStr.c_str());
  info.ownerUsername = sdStr("owner_username", wifiCfg["username"] | "");
  info.playlistName = sdStr("playlist_name", "");
  info.mac = macStr;
  info.fwVersion = FW_VERSION;
  info.ssid = wifiCfg["ssid"] | String("");
  info.lastIp = sdStr("last_ip", "");
  String serverUrl = wifiCfg["server_url"] | String("https://picframes.treee.house");
  for (const char* prefix : {"https://", "http://"}) {
    if (serverUrl.startsWith(prefix)) {
      serverUrl = serverUrl.substring(strlen(prefix));
      break;
    }
  }
  info.serverHost = serverUrl;
  String tok = wifiCfg["token"] | String("");
  info.paired = tok.length() > 0;
  info.orientation = sdStr("orientation", "landscape");
  info.sleepInterval = sdCfg["sleep_interval"] | 900;
  info.currentIndex = sdCfg["image_index"] | 0;

  float volts = 0.0f;
  int pct = -1;
  if (Battery::getVoltageAndPercentage(volts, pct)) {
    info.batteryVolts = volts;
    info.batteryPct = pct;
  }

  JsonArray images = sdCfg["images"];
  if (images.size() > 0) {
    for (JsonVariant v : images) {
      String base = v.as<String>();
      info.images.push_back({base, resolveImagePath(base)});
    }
  } else {
    String suffix = (info.orientation.indexOf("landscape") >= 0) ? "_l.bin" : "_p.bin";
    File dir = LittleFS.open("/images");
    if (dir && dir.isDirectory()) {
      File entry = dir.openNextFile();
      while (entry) {
        String name = entry.name();
        if (name.endsWith(suffix)) {
          String base = name.substring(0, name.length() - suffix.length());
          info.images.push_back({base, String("/images/") + name});
        }
        entry = dir.openNextFile();
      }
      dir.close();
    }
  }

  uint8_t* buf = (uint8_t*)malloc(kFrameBytes);
  if (!buf) {
    Serial.println("actionShowStatus: OOM allocating 192KB frame buffer");
    goToSleep(info.sleepInterval);
    return;
  }
  DisplayOverlay::renderStatusScreen(buf, info);

  const char* outPath = "/status_screen.bin";
  File out = LittleFS.open(outPath, "w");
  if (out) {
    out.write(buf, kFrameBytes);
    out.close();
  }
  free(buf);

  Epd7in3f epd;
  epd.displayFile(outPath, info.orientation);
  LittleFS.remove(outPath);

  Serial.println("Status display rendered.");
  goToSleep(info.sleepInterval);
}

void wipeAndRebootToOnboarding(bool notifyServer) {
  if (notifyServer) {
    String ssid = wifiCfg["ssid"] | String("");
    String pwd = wifiCfg["password"] | String("");
    String serverUrl = wifiCfg["server_url"] | String("https://picframes.treee.house");
    String token = wifiCfg["token"] | String("");
    if (ssid.length() > 0 && token.length() > 0 && serverUrl.length() > 0) {
      if (WiFi.status() == WL_CONNECTED ||
          WifiManager::connectStation(ssid, pwd, /*maxAttempts=*/1, /*attemptTimeoutMs=*/8000)) {
        ApiClient::callDeregister(serverUrl, macStr, token);
      } else {
        Serial.println("deregister: WiFi unavailable -- continuing local wipe");
      }
    }
  }

  Serial.println("Wiping user config, tokens, and cached images (preserving firmware + logos)");
  wipeAllInDir(ConfigStore::kDeviceConfigDir);
  LittleFS.remove(ConfigStore::kWifiConfigPath);
  LittleFS.remove(ConfigStore::kDeviceConfigPath);
  LittleFS.remove("/tmp_render.bin");
  LittleFS.remove("/status_screen.bin");
  LittleFS.remove("/msg_screen.bin");
  ConfigStore::begin();

  WiFi.mode(WIFI_STA);
  WiFi.disconnect(true, true);
  WiFi.mode(WIFI_OFF);

  hardReboot();
}

void actionRemoteFactoryReset() {
  Serial.println("Server signaled HTTP 410 (device deleted) -- performing remote factory reset");
  String serverUrl = wifiCfg["server_url"] | String("https://picframes.treee.house");
  String token = wifiCfg["token"] | String("");
  if (token.length() > 0 && serverUrl.length() > 0 && WiFi.status() == WL_CONNECTED) {
    ApiClient::callDeregister(serverUrl, macStr, token);
  }
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);

  String orient = sdStr("orientation", "landscape");
  String lines[] = {
      "FRAME REMOVED FROM SERVER",
      "",
      "CLEARING CONFIG AND PHOTOS...",
      "REBOOTING INTO SETUP MODE",
  };
  drawMessageScreen(lines, sizeof(lines) / sizeof(lines[0]), orient);
  delay(kFactoryResetConfirmMs);
  wipeAndRebootToOnboarding(/*notifyServer=*/false);
}

void actionFactoryReset() {
  Serial.println("KEY2 held -- starting factory reset sequence");
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);

  String orient = sdStr("orientation", "landscape");
  uint32_t sleepInt = sdCfg["sleep_interval"] | 900;

  gFactoryResetReleased = false;
  gFactoryResetHighSince = 0;

  if (shouldAbortFactoryResetBeforeRefresh()) {
    Serial.println("KEY2: factory reset cancelled (button released before refresh)");
    goToSleep(sleepInt);
    return;
  }

  String lines[] = {
      "PERFORMING FACTORY RESET",
      "",
      "CLEARING CONFIG AND PHOTOS...",
      "WILL REBOOT INTO SETUP MODE",
  };
  const char* outPath = "/msg_screen.bin";
  if (!prepareMessageScreenFile(lines, sizeof(lines) / sizeof(lines[0]), orient, outPath)) {
    Serial.println("KEY2: failed to prepare factory reset screen");
    goToSleep(sleepInt);
    return;
  }

  if (shouldAbortFactoryResetBeforeRefresh()) {
    LittleFS.remove(outPath);
    Serial.println("KEY2: factory reset cancelled (button released before refresh)");
    goToSleep(sleepInt);
    return;
  }

  Epd7in3f epd;
  bool refreshed = epd.displayFile(outPath, orient, pollFactoryResetButton,
                                   shouldAbortFactoryResetBeforeRefresh);
  LittleFS.remove(outPath);

  if (!refreshed) {
    Serial.println("KEY2: factory reset cancelled before display refresh");
    goToSleep(sleepInt);
    return;
  }

  pollFactoryResetButton();
  if (gFactoryResetReleased || digitalRead(kKey2Pin) != LOW) {
    Serial.println("KEY2: factory reset cancelled (button released before refresh finished)");
    JsonArray images = sdCfg["images"];
    int idx = sdCfg["image_index"] | 0;
    if (images.size() > 0 && idx < (int)images.size()) {
      String imgPath = resolveImagePath(images[idx].as<String>());
      if (LittleFS.exists(imgPath)) {
        renderAndSleep(imgPath, orient, sleepInt);
        return;
      }
    }
    String cancelLines[] = {"FACTORY RESET CANCELLED"};
    drawMessageScreen(cancelLines, 1, orient);
    goToSleep(sleepInt);
    return;
  }

  Serial.printf("KEY2: refresh complete -- waiting %us before wiping state\n",
                kFactoryResetConfirmMs / 1000);
  delay(kFactoryResetConfirmMs);

  wipeAndRebootToOnboarding(/*notifyServer=*/true);
}

void startForcedWifiSetup() {
  Serial.println("KEY3 held -- forcing WiFi setup portal");
  String macNc = macStr;
  macNc.replace(":", "");
  String lines[] = {
      "PICFRAME WI-FI SETUP",
      "CONNECT TO WI-FI: PicFrame-" + macNc,
      "THEN VISIT: picframe.setup",
      "OR: 192.168.4.1",
  };
  runApSetupPortalWithScreen(PortalReason::kSetup, lines, sizeof(lines) / sizeof(lines[0]),
                             sdStr("orientation", "landscape"));
}

void actionToggleOrientation() {
  Serial.println("KEY2: toggling orientation");
  String cur = sdStr("orientation", "landscape");
  String newOrient;
  if (cur == "landscape") newOrient = "portrait";
  else if (cur == "portrait") newOrient = "landscape-upside-down";
  else if (cur == "landscape-upside-down") newOrient = "portrait-upside-down";
  else if (cur == "portrait-upside-down") newOrient = "landscape";
  else newOrient = "landscape";

  sdCfg["orientation"] = newOrient;
  ConfigStore::saveDeviceConfig(sdCfg);
  String serverOrient = (newOrient.indexOf("portrait") >= 0) ? "portrait" : "landscape";
  if (ensureWifiConnected()) {
    ApiClient::callChangeOrientation(wifiCfg["server_url"] | String(""), macStr,
                                      wifiCfg["token"] | String(""), serverOrient);
  } else {
    Serial.println("KEY2: WiFi unavailable -- orientation changed locally only");
  }
  Serial.println("Orientation changed -- rebooting");
  delay(300);
  hardReboot();
}

void actionKeySkip() {
  Serial.println("KEY1: requesting next photo (fast skip)");
  JsonArray images = sdCfg["images"];
  if (ensureWifiConnected()) {
    RefreshResult result;
    int batPct = getBatPct();
    bool factoryReset = false;
    bool ok = ApiClient::callRefresh(wifiCfg["server_url"] | String("https://picframes.treee.house"),
                                      macStr, wifiCfg["token"] | String(""), /*skip=*/true,
                                      batPct >= 0, batPct, result, &factoryReset);
    if (factoryReset) {
      actionRemoteFactoryReset();
      return;
    }
    if (ok) {
      sdCfg["image_index"] = result.imageIndex;
      sdCfg["orientation"] = result.currentOrientation;
      sdCfg["sleep_interval"] = result.sleepInterval;
      ConfigStore::saveDeviceConfig(sdCfg);
      if (images.size() > 0 && result.imageIndex < (int)images.size()) {
        String imgPath = resolveImagePath(images[result.imageIndex].as<String>());
        if (LittleFS.exists(imgPath)) {
          renderAndSleep(imgPath, result.currentOrientation, result.sleepInterval);
        } else {
          Serial.println("KEY1: target image not cached -- running full check-in");
          runConnectedSequence();
        }
      } else {
        goToSleep(result.sleepInterval);
      }
      return;
    }
  }
  Serial.println("KEY1: offline/refresh failed -- advancing cached image locally");
  if (images.size() > 0) {
    int nextIdx = ((int)(sdCfg["image_index"] | 0) + 1) % (int)images.size();
    sdCfg["image_index"] = nextIdx;
    ConfigStore::saveDeviceConfig(sdCfg);
    String imgPath = resolveImagePath(images[nextIdx].as<String>());
    if (LittleFS.exists(imgPath)) {
      renderAndSleep(imgPath, sdStr("orientation", "landscape"), sdCfg["sleep_interval"] | 900);
      return;
    }
  }
  goToSleep(sdCfg["sleep_interval"] | 900);
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("--- PicFrame EE04-7in3 v1.0 starting (Arduino port) ---");

  LittleFS.begin(true);
  ConfigStore::begin();

  pinMode(kKey1Pin, INPUT_PULLUP);
  pinMode(kKey2Pin, INPUT_PULLUP);
  pinMode(kKey3Pin, INPUT_PULLUP);

  // ── Deep-sleep wake-cause routing ──────────────────────────────────────
  esp_sleep_wakeup_cause_t wakeCause = esp_sleep_get_wakeup_cause();
  bool wakeKey1 = false, wakeKey2 = false, wakeKey3 = false;
  if (wakeCause == ESP_SLEEP_WAKEUP_EXT0) {
    Serial.println("Woken by KEY1 (ext0) -- next photo");
    wakeKey1 = true;
  } else if (wakeCause == ESP_SLEEP_WAKEUP_EXT1) {
    uint64_t ext1Status = esp_sleep_get_ext1_wakeup_status();
    if (ext1Status & (1ULL << kKey2Pin)) {
      Serial.println("Woken by KEY2 (ext1) -- will toggle orientation");
      wakeKey2 = true;
    }
    if (ext1Status & (1ULL << kKey3Pin)) {
      Serial.println("Woken by KEY3 (ext1) -- checking 3s hold for Wi-Fi setup");
      wakeKey3 = true;
    }
  }
  // Timer wake (periodic self-advance) intentionally sets no flag --
  // it falls through to the normal connected-sequence path below, which
  // always sends skip=true to /api/refresh (see runConnectedSequence()).

  macStr = WifiManager::macAddress();
  Serial.println("Device MAC: " + macStr);
  ConfigStore::loadWifiConfig(wifiCfg);
  ConfigStore::loadDeviceConfig(sdCfg);

  delay(100);
  key1Pressed = wakeKey1 || digitalRead(kKey1Pin) == LOW;
  key2Pressed = wakeKey2 || digitalRead(kKey2Pin) == LOW;

  // After a factory reset reboot, ignore a finger still resting on KEY2 so
  // the freshly cleared device goes straight into setup AP broadcast mode.
  if (String(wifiCfg["ssid"] | "").length() == 0 && esp_reset_reason() == ESP_RST_SW) {
    key2Pressed = false;
  }

  // KEY3: hold ~2.5s to force the Wi-Fi setup portal (even with cached images).
  if (wakeKey3 || digitalRead(kKey3Pin) == LOW) {
    uint32_t holdStart = millis();
    bool heldEnough = false;
    while (digitalRead(kKey3Pin) == LOW) {
      if (millis() - holdStart >= kWifiSetupHoldMs) {
        heldEnough = true;
        break;
      }
      delay(25);
    }
    if (heldEnough) {
      startForcedWifiSetup();
      return;
    }
    if (wakeKey3) {
      Serial.println("KEY3 short press ignored (hold ~3s for Wi-Fi setup) -- back to sleep");
      goToSleep(sdCfg["sleep_interval"] | 900);
      return;
    }
  }
  if (key1Pressed) {
    uint32_t holdStart = millis();
    bool heldEnough = false;
    while (digitalRead(kKey1Pin) == LOW) {
      if (millis() - holdStart >= kStatusHoldMs) {
        heldEnough = true;
        break;
      }
      delay(25);
    }
    if (heldEnough) {
      actionShowStatus();
      return;
    }
    actionKeySkip();
    return;
  }
  if (key2Pressed) {
    uint32_t holdStart = millis();
    bool heldEnough = false;
    while (digitalRead(kKey2Pin) == LOW) {
      if (millis() - holdStart >= kFactoryResetHoldMs) {
        heldEnough = true;
        break;
      }
      delay(25);
    }
    if (heldEnough) {
      actionFactoryReset();
      return;
    }
    actionToggleOrientation();
    return;
  }

  String ssid = wifiCfg["ssid"] | String("");
  if (ssid.length() == 0) {
    Serial.println("No WiFi credentials -- starting AP.");
    String macNc = macStr;
    macNc.replace(":", "");
    String orientation = sdCfg["orientation"] | String("landscape");
    String lines[] = {
        "PICFRAME ONBOARDING",
        "CONNECT TO WI-FI: PicFrame-" + macNc,
        "THEN VISIT: picframe.setup",
        "OR: 192.168.4.1",
    };
    runApSetupPortalWithScreen(PortalReason::kSetup, lines, sizeof(lines) / sizeof(lines[0]),
                               orientation);
    return;
  }

  bool connected = WifiManager::connectStation(ssid, wifiCfg["password"] | String(""));
  if (!connected) {
    Serial.println("WiFi not connected -- offline fallback.");
    failReason = "WIFI FAILED: " + ssid;
    runOfflineFallback();
    return;
  }

  String serverUrl = wifiCfg["server_url"] | String("https://picframes.treee.house");
  bool reachable = false;
  bool authFailed = false;
  {
    HTTPClient http;
    WiFiClientSecure secureClient;
    String url = serverUrl + "/api/update?hw=" + kHwProfile + "&version=0";
    bool began;
    if (url.startsWith("https://")) {
      secureClient.setInsecure();
      began = http.begin(secureClient, url);
    } else {
      began = http.begin(url);
    }
    if (began) {
      int status = http.GET();
      if (status == 403 || status == 401) {
        authFailed = true;
      } else if (status > 0) {
        reachable = true;
      } else {
        failReason = "SERVER UNREACHABLE";
      }
      http.end();
    } else {
      failReason = "SERVER UNREACHABLE";
    }
  }

  if (!reachable || authFailed) {
    String ip = WiFi.localIP().toString();
    String hostname = "picframe-" + macStr.substring(macStr.length() - 8);
    hostname.replace(":", "");
    hostname.toLowerCase();
    String orientation = sdCfg["orientation"] | String("landscape");
    String msg = authFailed ? "INVALID USERNAME/PASSWORD" : "CANNOT REACH SERVER";
    String lines[] = {
        msg,
        serverUrl.substring(0, 44),
        "",
        "TO RECONFIGURE VISIT:",
        "http://" + ip + "/",
        "http://" + hostname + ".local/",
    };
    drawMessageScreen(lines, sizeof(lines) / sizeof(lines[0]), orientation);

    WifiSetupData current;
    current.serverUrl = serverUrl;
    current.username = wifiCfg["username"] | String("");
    current.token = wifiCfg["token"] | String("");
    WifiManager::runStaReconfigurePortal(macStr, current, [](const WifiSetupData& d) {
      wifiCfg["server_url"] = d.serverUrl;
      wifiCfg["username"] = d.username;
      wifiCfg["token"] = d.token;
      ConfigStore::saveWifiConfig(wifiCfg);
    });
    hardReboot();
    return;
  }

  runConnectedSequence();
}

void loop() {
  // Every code path in setup() ends in a deep sleep, reboot, or a blocking
  // portal loop -- mirroring main.py's script-style (non-looping) control
  // flow. loop() is never reached in normal operation.
}

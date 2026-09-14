#include <Arduino.h>
#include <LittleFS.h>

#include "api_client.h"
#include "battery.h"
#include "config_store.h"
#include "wifi_manager.h"

using namespace XiaoCommon;

void setup() {
  Serial.begin(115200);
  LittleFS.begin(true);
  ConfigStore::begin();

  // Force compilation/linking of every public method across all 4 modules.
  String mac = WifiManager::macAddress();
  WifiManager::connectStation("test-ssid", "test-pass");

  WifiSetupData data;
  data.ssid = "s";
  data.password = "p";
  data.serverUrl = "https://example.com";
  data.username = "u";
  data.token = "t";
  // Not actually invoked at runtime in this smoke test (would block
  // forever); referencing the symbols is enough to force compilation.
  void (*apRunner)(const String&, PortalReason, const WifiSetupData&, WifiSetupSavedCallback) =
      [](const String& m, PortalReason r, const WifiSetupData& d, WifiSetupSavedCallback cb) {
        WifiManager::runApSetupPortal(m, r, d, cb);
      };
  (void)apRunner;
  void (*staRunner)(const String&, const WifiSetupData&, WifiSetupSavedCallback) =
      [](const String& m, const WifiSetupData& d, WifiSetupSavedCallback cb) {
        WifiManager::runStaReconfigurePortal(m, d, cb);
      };
  (void)staRunner;

  JsonDocument wifiCfg;
  ConfigStore::loadWifiConfig(wifiCfg);
  ConfigStore::saveWifiConfig(wifiCfg);
  JsonDocument devCfg;
  ConfigStore::loadDeviceConfig(devCfg);
  ConfigStore::saveDeviceConfig(devCfg);
  JsonDocument incoming;
  ConfigStore::mergeDeviceConfig(devCfg, incoming.as<JsonObjectConst>());
  ConfigStore::isWifiKey("ssid");

  int pct;
  Battery::getPercentage(pct);
  Battery::isUsbConnected();
  Serial.println(Battery::kCriticalBatteryPct);

  ApiClient::syncNtp(1000);
  String zipUrl;
  ApiClient::callUpdate("https://example.com", mac, "tok", "hw", "1", "fw", zipUrl);
  JsonDocument cfgDoc;
  ApiClient::callDailyConfig("https://example.com", mac, "tok", "fw", cfgDoc);
  ApiClient::callDailyZip("https://example.com", mac, "tok", "1", "/dz.zip");
  RefreshResult rr;
  ApiClient::callRefresh("https://example.com", mac, "tok", false, true, 50, rr);
  ApiClient::callChangeOrientation("https://example.com", mac, "tok", "landscape");
  String token;
  ApiClient::callRegister("https://example.com", mac, "user", "pass", token);
  ApiClient::registerWithCascade("https://example.com", mac, "user", "storedtok", "adminpw",
                                  "hw", "800x480", token);
}

void loop() {}

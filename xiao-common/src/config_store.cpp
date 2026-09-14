#include "config_store.h"

#include <LittleFS.h>

namespace XiaoCommon {

namespace {

// NOTE: `admin_password` is a deliberate addition beyond generic/config.py's
// WIFI_KEYS -- see config_store.h's doc comment above loadWifiConfig().
const char* kWifiKeys[] = {
    "ssid",   "password",          "server_url",       "username",
    "token",  "landscape_flipped", "portrait_flipped", "admin_password",
};
constexpr size_t kNumWifiKeys = sizeof(kWifiKeys) / sizeof(kWifiKeys[0]);

bool readJsonFile(const char* path, JsonDocument& doc) {
  if (!LittleFS.exists(path)) return false;
  File f = LittleFS.open(path, "r");
  if (!f) return false;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  return err == DeserializationError::Ok;
}

bool writeJsonFile(const char* path, const JsonDocument& doc) {
  File f = LittleFS.open(path, "w");
  if (!f) return false;
  bool ok = serializeJson(doc, f) > 0;
  f.close();
  return ok;
}

}  // namespace

void ConfigStore::begin() {
  // Callers are expected to have already run LittleFS.begin(). Unlike
  // MicroPython's LittleFS, Arduino-ESP32's does not create intermediate
  // directories on open(path, "w"), so /images must exist before
  // saveDeviceConfig()'s first write.
  if (!LittleFS.exists(kDeviceConfigDir)) {
    LittleFS.mkdir(kDeviceConfigDir);
  }
}

bool ConfigStore::isWifiKey(const char* key) {
  for (size_t i = 0; i < kNumWifiKeys; i++) {
    if (strcmp(kWifiKeys[i], key) == 0) return true;
  }
  return false;
}

void ConfigStore::applyWifiDefaults(JsonDocument& doc) {
  if (!doc["ssid"].is<const char*>()) doc["ssid"] = "";
  if (!doc["password"].is<const char*>()) doc["password"] = "";
  if (!doc["server_url"].is<const char*>())
    doc["server_url"] = "https://picframes.treee.house";
  if (!doc["username"].is<const char*>()) doc["username"] = "";
  if (!doc["token"].is<const char*>()) doc["token"] = "";
  if (doc["landscape_flipped"].isNull()) doc["landscape_flipped"] = false;
  if (doc["portrait_flipped"].isNull()) doc["portrait_flipped"] = false;
  if (!doc["admin_password"].is<const char*>()) doc["admin_password"] = "";
}

void ConfigStore::applyDeviceDefaults(JsonDocument& doc) {
  if (!doc["orientation"].is<const char*>()) doc["orientation"] = "landscape";
  if (doc["sleep_interval"].isNull()) doc["sleep_interval"] = 900;
  if (doc["image_index"].isNull()) doc["image_index"] = 0;
  if (!doc["daily_zip_version"].is<const char*>()) doc["daily_zip_version"] = "";
  if (!doc["images"].is<JsonArray>()) doc["images"].to<JsonArray>();
}

bool ConfigStore::loadWifiConfig(JsonDocument& out) {
  out.clear();
  JsonDocument fileDoc;
  bool ok = readJsonFile(kWifiConfigPath, fileDoc);
  applyWifiDefaults(out);
  if (ok) {
    for (size_t i = 0; i < kNumWifiKeys; i++) {
      const char* k = kWifiKeys[i];
      if (!fileDoc[k].isNull()) out[k] = fileDoc[k];
    }
  }
  return ok;
}

bool ConfigStore::saveWifiConfig(const JsonDocument& cfg) {
  JsonDocument toSave;
  for (size_t i = 0; i < kNumWifiKeys; i++) {
    const char* k = kWifiKeys[i];
    if (!cfg[k].isNull()) toSave[k] = cfg[k];
  }
  return writeJsonFile(kWifiConfigPath, toSave);
}

bool ConfigStore::loadDeviceConfig(JsonDocument& out) {
  out.clear();
  JsonDocument fileDoc;
  bool ok = readJsonFile(kDeviceConfigPath, fileDoc);
  applyDeviceDefaults(out);
  if (ok) {
    JsonObject obj = fileDoc.as<JsonObject>();
    for (JsonPair kv : obj) {
      if (!isWifiKey(kv.key().c_str())) {
        out[kv.key()] = kv.value();
      }
    }
  }
  return ok;
}

bool ConfigStore::saveDeviceConfig(const JsonDocument& cfg) {
  JsonDocument toSave;
  JsonObjectConst obj = cfg.as<JsonObjectConst>();
  for (JsonPairConst kv : obj) {
    if (!isWifiKey(kv.key().c_str())) {
      toSave[kv.key()] = kv.value();
    }
  }
  return writeJsonFile(kDeviceConfigPath, toSave);
}

void ConfigStore::mergeDeviceConfig(JsonDocument& existing, JsonObjectConst incoming) {
  for (JsonPairConst kv : incoming) {
    const char* key = kv.key().c_str();
    if (isWifiKey(key)) continue;
    if (strcmp(key, "daily_zip_version") == 0) continue;
    existing[kv.key()] = kv.value();
  }
}

}  // namespace XiaoCommon

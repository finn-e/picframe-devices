#pragma once
// ==========================================================================
// XiaoCommon::ConfigStore
//
// LittleFS-based JSON config storage mirroring the MicroPython
// `generic/config.py` split-config architecture:
//   - "wifi" config  -> infrastructure + device identity (ssid, password,
//     server_url, username, token, landscape_flipped, portrait_flipped),
//     persisted to /wifi_config.json
//   - "device" config -> runtime presentation state (orientation,
//     sleep_interval, image_index, daily_zip_version, images[]), persisted
//     to /images/config.json (this is the on-device path actually used by
//     both XIAO-EE04-7in3/config.py and XIAO-EE04-13in3/config.py, which
//     keep the `SD_CONFIG_PATH` name for API compatibility even though
//     there is no SD card on these boards).
//
// Config is represented as an ArduinoJson v7 JsonDocument rather than a
// fixed struct so that arbitrary/future keys (e.g. `images`, which is a
// variable-length array) round-trip correctly, exactly like the Python
// dict-based implementation. Known-key filtering on save and the
// daily_zip_version merge-exclusion are ported faithfully.
// ==========================================================================

#include <ArduinoJson.h>

namespace XiaoCommon {

class ConfigStore {
 public:
  static constexpr const char* kWifiConfigPath = "/wifi_config.json";
  // "images/config.json" is the confirmed on-device path used by both XIAO
  // boards (see XIAO-EE04-7in3/config.py and XIAO-EE04-13in3/config.py).
  static constexpr const char* kDeviceConfigDir = "/images";
  static constexpr const char* kDeviceConfigPath = "/images/config.json";

  // Must be called once (after LittleFS.begin()) before any load/save call.
  // Ensures kDeviceConfigDir ("/images") exists -- unlike MicroPython's
  // LittleFS port, Arduino-ESP32's LittleFS.open(path, "w") does NOT
  // create missing intermediate directories, so saveDeviceConfig() would
  // otherwise fail silently on a freshly formatted partition.
  static void begin();

  // Deviation from generic/config.py's WIFI_KEYS: `admin_password` is added
  // here. boot.py reads wifi_cfg.get('admin_password', '') as the middle
  // rung of its registration-cascade fallback, but generic/config.py's
  // WIFI_KEYS never included it -- meaning that field was silently dropped
  // by every load/save round-trip in the original Python (a latent bug:
  // the admin-password fallback could only ever fire within a single boot
  // where wifi_cfg was populated some other way). This port includes it in
  // the known-key set so the cascade actually works; called out explicitly
  // per the porting brief.

  // Loads /wifi_config.json, seeded with defaults for any missing/unknown
  // key, keeping only recognized wifi keys. `out` is cleared and
  // repopulated. Returns true if the file was present and parsed.
  static bool loadWifiConfig(JsonDocument& out);

  // Persists only the recognized wifi keys present in `cfg`.
  static bool saveWifiConfig(const JsonDocument& cfg);

  // Loads /images/config.json, seeded with defaults; any key not in the
  // wifi-key set is kept as-is (mirrors load_sd_config's permissiveness
  // with unknown/extra keys). Returns true if the file was present and
  // parsed.
  static bool loadDeviceConfig(JsonDocument& out);

  // Persists everything in `cfg` except recognized wifi keys.
  static bool saveDeviceConfig(const JsonDocument& cfg);

  // In-place merge of `incoming` into `existing`, skipping wifi keys AND
  // `daily_zip_version` (must be set explicitly after a successful
  // download+extract, to avoid a premature "already current" 304 on the
  // very next daily-zip request).
  static void mergeDeviceConfig(JsonDocument& existing, JsonObjectConst incoming);

  // True if `key` is one of the recognized wifi-config keys.
  static bool isWifiKey(const char* key);

 private:
  static void applyWifiDefaults(JsonDocument& doc);
  static void applyDeviceDefaults(JsonDocument& doc);
};

}  // namespace XiaoCommon

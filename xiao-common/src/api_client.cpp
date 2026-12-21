#include "api_client.h"

#include <LittleFS.h>
#include <WiFiClientSecure.h>
#include <time.h>

namespace XiaoCommon {

namespace {

// Opens an HTTPClient against `url`. Uses WiFiClientSecure with certificate
// verification disabled for https URLs, matching MicroPython urequests'
// default behavior on these boards (no cert store is shipped on-device).
bool beginRequest(HTTPClient& http, WiFiClientSecure& secureClient, const String& url) {
  if (url.startsWith("https://")) {
    secureClient.setInsecure();
    return http.begin(secureClient, url);
  }
  return http.begin(url);
}

}  // namespace

bool ApiClient::syncNtp(uint32_t timeoutMs) {
  configTime(0, 0, kNtpServer1, kNtpServer2, kNtpServer3);
  uint32_t start = millis();
  while (millis() - start < timeoutMs) {
    time_t now = time(nullptr);
    if (now > 1600000000) {  // sanity: after ~2020-09-13
      return true;
    }
    delay(200);
  }
  return false;
}

void ApiClient::makeHeaders(HTTPClient& http, const String& mac, const String& token,
                             const String& fwVersion) {
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Device-Mac", mac);
  http.addHeader("X-Device-Token", token);
  if (fwVersion.length() > 0) {
    http.addHeader("X-Firmware-Version", fwVersion);
  }
}

bool ApiClient::callUpdate(const String& serverUrl, const String& mac, const String& token,
                            const String& hwProfile, const String& updateVersion,
                            const String& fwVersion, String& outZipUrl, const String& kind) {
  WiFiClientSecure secureClient;
  HTTPClient http;
  String url = serverUrl + "/api/update?hw=" + hwProfile + "&version=" + updateVersion;
  if (kind.length() > 0) {
    url += "&kind=" + kind;
  }
  if (!beginRequest(http, secureClient, url)) return false;
  http.setTimeout(10000);
  makeHeaders(http, mac, token, fwVersion);
  int code = http.GET();
  if (code == 200) {
    String body = http.getString();
    body.trim();
    outZipUrl = body;
  } else {
    // Non-200 means "no update" here, mirroring call_update() returning
    // None for anything other than a 200 with a non-empty body -- it does
    // not treat this as a failure.
    outZipUrl = "";
  }
  http.end();
  return true;
}

bool ApiClient::callDailyConfig(const String& serverUrl, const String& mac, const String& token,
                                 const String& fwVersion, JsonDocument& outDoc,
                                 bool* outFactoryReset) {
  if (outFactoryReset) *outFactoryReset = false;
  WiFiClientSecure secureClient;
  HTTPClient http;
  String url = serverUrl + "/api/frame-config";
  if (!beginRequest(http, secureClient, url)) return false;
  http.setTimeout(10000);
  makeHeaders(http, mac, token, fwVersion);
  int code = http.GET();
  if (code == 410) {
    if (outFactoryReset) *outFactoryReset = true;
    Serial.printf("[frame-config] GET %s -> HTTP 410 (remote factory reset)\n", url.c_str());
    http.end();
    return false;
  }
  if (code != 200) {
    // Kept permanently: a non-200 here (usually a bad/stale device token)
    // is otherwise indistinguishable from any other "CONFIG FAILED" cause
    // on the panel's REASON line.
    Serial.printf("[frame-config] GET %s -> HTTP %d, body: %s\n", url.c_str(), code,
                  http.getString().c_str());
    http.end();
    return false;
  }
  DeserializationError err = deserializeJson(outDoc, http.getStream());
  http.end();
  return err == DeserializationError::Ok;
}

int ApiClient::callDailyZip(const String& serverUrl, const String& mac, const String& token,
                             const String& dailyZipVersion, const String& destPath) {
  WiFiClientSecure secureClient;
  HTTPClient http;
  String version = dailyZipVersion.length() > 0 ? dailyZipVersion : "0";
  String url = serverUrl + "/api/image-zip?version=" + version;
  if (!beginRequest(http, secureClient, url)) return -1;
  http.setTimeout(30000);
  makeHeaders(http, mac, token);
  int code = http.GET();
  if (code == 304 || code == 204) {
    http.end();
    return 0;
  }
  if (code != 200) {
    http.end();
    return -1;
  }

  File f = LittleFS.open(destPath, "w");
  if (!f) {
    http.end();
    return -1;
  }
  WiFiClient* stream = http.getStreamPtr();
  uint8_t buf[4096];
  int contentLen = http.getSize();
  int totalRead = 0;
  while (http.connected() && (contentLen < 0 || totalRead < contentLen)) {
    size_t avail = stream->available();
    if (avail == 0) {
      if (!http.connected()) break;
      delay(1);
      continue;
    }
    size_t toRead = avail > sizeof(buf) ? sizeof(buf) : avail;
    int n = stream->readBytes(buf, toRead);
    if (n <= 0) break;
    f.write(buf, n);
    totalRead += n;
  }
  f.close();
  http.end();
  return 1;
}

bool ApiClient::callRefresh(const String& serverUrl, const String& mac, const String& token,
                             bool skip, bool hasBattery, int batteryPct,
                             RefreshResult& outResult, bool* outFactoryReset) {
  if (outFactoryReset) *outFactoryReset = false;
  WiFiClientSecure secureClient;
  HTTPClient http;
  String url = serverUrl + "/api/refresh";
  if (!beginRequest(http, secureClient, url)) return false;
  http.setTimeout(10000);
  makeHeaders(http, mac, token);

  JsonDocument payload;
  payload["mac"] = mac;
  payload["skip"] = skip;
  if (hasBattery) payload["battery"] = batteryPct;
  String body;
  serializeJson(payload, body);

  int code = http.POST(body);
  if (code == 410) {
    if (outFactoryReset) *outFactoryReset = true;
    Serial.printf("[refresh] POST %s -> HTTP 410 (remote factory reset)\n", url.c_str());
    http.end();
    return false;
  }
  if (code != 200) {
    http.end();
    return false;
  }
  JsonDocument respDoc;
  DeserializationError err = deserializeJson(respDoc, http.getStream());
  http.end();
  if (err != DeserializationError::Ok) return false;

  outResult.imageIndex = respDoc["image_index"] | 0;
  outResult.currentOrientation = respDoc["current_orientation"] | "landscape";
  outResult.sleepInterval = respDoc["sleep_interval"] | 900;
  return true;
}

void ApiClient::callChangeOrientation(const String& serverUrl, const String& mac,
                                       const String& token, const String& orientation) {
  WiFiClientSecure secureClient;
  HTTPClient http;
  String url = serverUrl + "/api/change-orientation";
  if (!beginRequest(http, secureClient, url)) return;  // fail-soft
  http.setTimeout(5000);
  makeHeaders(http, mac, token);

  JsonDocument payload;
  payload["mac"] = mac;
  payload["orientation"] = orientation;
  String body;
  serializeJson(payload, body);

  http.POST(body);  // response intentionally ignored, matches fail-soft Python
  http.end();
}

bool ApiClient::callRegister(const String& serverUrl, const String& mac, const String& username,
                              const String& password, String& outToken) {
  WiFiClientSecure secureClient;
  HTTPClient http;
  String url = serverUrl + "/api/register";
  if (!beginRequest(http, secureClient, url)) return false;
  http.setTimeout(10000);
  http.addHeader("Content-Type", "application/json");

  JsonDocument payload;
  payload["mac"] = mac;
  payload["username"] = username;
  payload["password"] = password;
  String body;
  serializeJson(payload, body);

  http.POST(body);
  JsonDocument respDoc;
  DeserializationError err = deserializeJson(respDoc, http.getStream());
  http.end();
  if (err != DeserializationError::Ok) return false;
  if (!respDoc["token"].is<const char*>()) return false;
  outToken = respDoc["token"].as<const char*>();
  return true;
}

bool ApiClient::callDeregister(const String& serverUrl, const String& mac, const String& token) {
  WiFiClientSecure secureClient;
  HTTPClient http;
  String url = serverUrl + "/api/deregister";
  if (!beginRequest(http, secureClient, url)) return false;
  http.setTimeout(5000);
  makeHeaders(http, mac, token);
  int code = http.POST("{}");
  Serial.printf("[deregister] POST %s -> HTTP %d\n", url.c_str(), code);
  http.end();
  return code == 200;
}

namespace {

// One POST /api/register attempt with the full boot.py payload shape.
// Returns true if the response was HTTP 200 with no "error" key; fills
// outToken with the "token" field (may be empty if the server chose not
// to issue a new one).
bool tryRegisterAttempt(const String& serverUrl, const String& mac, const String& username,
                        const String& password, const String& hwProfile,
                        const String& resolution, String& outToken,
                        int* outHttpCode = nullptr) {
  if (outHttpCode) *outHttpCode = 0;
  WiFiClientSecure secureClient;
  HTTPClient http;
  String url = serverUrl + "/api/register";
  if (!beginRequest(http, secureClient, url)) return false;
  http.setTimeout(10000);
  http.addHeader("Content-Type", "application/json");

  JsonDocument payload;
  payload["mac"] = mac;
  payload["username"] = username;
  payload["password"] = password;
  payload["hw_profile"] = hwProfile;
  payload["resolution"] = resolution;
  String body;
  serializeJson(payload, body);

  int code = http.POST(body);
  if (outHttpCode) *outHttpCode = code;
  String respBody = http.getString();
  http.end();

  // Kept permanently (not just for the initial hardware bring-up): this is
  // the only POST in the whole boot sequence, and a silent failure here is
  // indistinguishable from "no update available" everywhere else without
  // it. Cheap (one line, only on this call) and it's what surfaced the
  // stack-overflow bug below during the first real-hardware test.
  Serial.printf("[register] POST %s -> HTTP %d, body: %s\n", url.c_str(), code,
                respBody.c_str());

  JsonDocument respDoc;
  DeserializationError err = deserializeJson(respDoc, respBody);
  if (err != DeserializationError::Ok) {
    Serial.printf("[register] JSON parse failed: %s\n", err.c_str());
    return false;
  }
  if (code != 200 || !respDoc["error"].isNull()) return false;
  if (respDoc["token"].is<const char*>()) {
    outToken = respDoc["token"].as<const char*>();
  } else {
    outToken = "";
  }
  return true;
}

}  // namespace

bool ApiClient::registerWithCascade(const String& serverUrl, const String& mac,
                                     const String& username, const String& storedToken,
                                     const String& adminPassword, const String& hwProfile,
                                     const String& resolution, String& outToken,
                                     bool* outFactoryReset) {
  if (outFactoryReset) *outFactoryReset = false;
  bool usedStoredToken = storedToken.length() > 0;
  String firstPassword = usedStoredToken ? storedToken : adminPassword;

  String token;
  int httpCode = 0;
  bool ok = tryRegisterAttempt(serverUrl, mac, username, firstPassword, hwProfile, resolution,
                                token, &httpCode);
  if (httpCode == 410) {
    if (outFactoryReset) *outFactoryReset = true;
    return false;
  }
  if (ok) {
    if (token.length() > 0 && token != storedToken) {
      outToken = token;
      return true;
    }
    return false;  // registration ok, nothing new to persist
  }

  // Token was stale -- retry once with the stored admin/user password,
  // mirroring boot.py's `elif used_token and admin_password:` branch.
  if (usedStoredToken && adminPassword.length() > 0) {
    ok = tryRegisterAttempt(serverUrl, mac, username, adminPassword, hwProfile, resolution, token,
                            &httpCode);
    if (httpCode == 410) {
      if (outFactoryReset) *outFactoryReset = true;
      return false;
    }
    if (ok) {
      if (token.length() > 0) {
        outToken = token;
        return true;
      }
      return false;
    }
  }

  // Final fallback: re-pair window with an empty password.
  ok = tryRegisterAttempt(serverUrl, mac, username, "", hwProfile, resolution, token, &httpCode);
  if (httpCode == 410) {
    if (outFactoryReset) *outFactoryReset = true;
    return false;
  }
  if (ok && token.length() > 0) {
    outToken = token;
    return true;
  }
  return false;
}

}  // namespace XiaoCommon

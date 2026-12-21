#include "wifi_manager.h"

namespace XiaoCommon {

namespace {

String htmlEscape(const String& in) {
  String out;
  out.reserve(in.length());
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      default: out += c;
    }
  }
  return out;
}

String macNoColons(const String& mac) {
  String out = mac;
  out.replace(":", "");
  return out;
}

String devIdFromMac(const String& mac) {
  String nc = macNoColons(mac);
  nc.toUpperCase();
  return nc.length() >= 8 ? nc.substring(nc.length() - 8) : nc;
}

// Light theme, plain solid colors/borders only — no backdrop-filter, no
// gradient text-clip, no external font @import, no translucent (rgba) card
// backgrounds. Captive-portal mini-browsers (Android's "Sign in to network"
// webview, iOS's CNA popup) run with no internet route yet and have shaky
// support for that CSS — a translucent dark-glass card renders broken/
// illegible on-device even though it looks fine in a normal desktop
// browser. This bit us once already on PhotoPainter's firmware; don't
// reintroduce it here.
const char* kSetupHtmlTemplate =
    "<!DOCTYPE html><html><head>"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>PicFrame Setup</title>"
    "<style>*{box-sizing:border-box;margin:0;padding:0}"
    "body{font-family:-apple-system,system-ui,sans-serif;background:#f1f5f9;color:#1e293b;"
    "min-height:100vh;display:flex;align-items:center;justify-content:center;padding:20px}"
    ".card{background:#ffffff;border:1px solid #e2e8f0;padding:32px;"
    "border-radius:16px;width:100%;max-width:440px;box-shadow:0 4px 16px rgba(15,23,42,.08)}"
    "h2{font-weight:700;font-size:1.6rem;margin-bottom:6px;text-align:center;color:#0891b2}"
    ".sub{text-align:center;color:#64748b;font-size:.85rem;margin-bottom:20px}"
    ".err{color:#b91c1c;background:#fef2f2;border:1px solid #fecaca;"
    "padding:10px;border-radius:8px;margin-bottom:14px;font-size:.82rem;text-align:center}"
    "label{display:block;font-size:.82rem;color:#475569;margin-bottom:4px;font-weight:600}"
    ".ig{margin-bottom:14px}"
    "input[type=text],input[type=password]{width:100%;padding:10px 12px;"
    "background:#f8fafc;border:1px solid #cbd5e1;"
    "border-radius:8px;color:#1e293b;font-size:.92rem}"
    "input[type=text]:focus,input[type=password]:focus{outline:none;border-color:#0891b2}"
    "input[type=submit]{width:100%;padding:12px;border:none;border-radius:9px;"
    "background:#0891b2;color:#fff;font-size:.97rem;font-weight:600;"
    "cursor:pointer;margin-top:4px}"
    ".notice{background:#ecfeff;border:1px solid #a5f3fc;"
    "border-radius:10px;padding:12px;font-size:.82rem;margin-bottom:20px;color:#0e7490;"
    "line-height:1.5}"
    "</style></head><body><div class=\"card\">"
    "<h2>PicFrame Setup</h2>"
    "<div class=\"sub\">Device ID: %DEVID% &nbsp;|&nbsp; MAC: %MAC%</div>"
    "%ERR%"
    "<div class=\"notice\">%NOTICE%</div>"
    "<form method=\"POST\" action=\"/save\">"
    "<div class=\"ig\"><label>Wi-Fi Network (SSID)</label>"
    "<input type=\"text\" name=\"ssid\" value=\"%SSID%\" required></div>"
    "<div class=\"ig\"><label>Wi-Fi Password</label>"
    "<input type=\"password\" name=\"wifi_pass\" value=\"%WIFIPASS%\"></div>"
    "<div class=\"ig\"><label>PicFrames Server URL</label>"
    "<input type=\"text\" name=\"server_url\" value=\"%SERVERURL%\" "
    "placeholder=\"https://picframes.treee.house\"></div>"
    "<div class=\"ig\"><label>Username</label>"
    "<input type=\"text\" name=\"username\" value=\"%USERNAME%\"></div>"
    "<div class=\"ig\"><label>Password</label>"
    "<input type=\"password\" name=\"token\" value=\"\" placeholder=\"%TOKENPH%\"></div>"
    "<input type=\"submit\" value=\"Save &amp; Connect\"></form></div></body></html>";

const char* kReconfigHtmlTemplate =
    "<!DOCTYPE html><html><head>"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>PicFrame Reconfigure</title>"
    "<style>*{box-sizing:border-box;margin:0;padding:0}"
    "body{font-family:-apple-system,system-ui,sans-serif;background:#f1f5f9;color:#1e293b;"
    "min-height:100vh;display:flex;align-items:center;justify-content:center;padding:20px}"
    ".card{background:#ffffff;border:1px solid #e2e8f0;padding:32px;"
    "border-radius:16px;width:100%;max-width:440px;box-shadow:0 4px 16px rgba(15,23,42,.08)}"
    "h2{font-weight:700;font-size:1.6rem;margin-bottom:6px;text-align:center;color:#0891b2}"
    ".sub{text-align:center;color:#64748b;font-size:.85rem;margin-bottom:20px}"
    "label{display:block;font-size:.82rem;color:#475569;margin-bottom:4px;font-weight:600}"
    ".ig{margin-bottom:14px}"
    "input[type=text],input[type=password]{width:100%;padding:10px 12px;"
    "background:#f8fafc;border:1px solid #cbd5e1;"
    "border-radius:8px;color:#1e293b;font-size:.92rem}"
    "input[type=text]:focus,input[type=password]:focus{outline:none;border-color:#0891b2}"
    "input[type=submit]{width:100%;padding:12px;border:none;border-radius:9px;"
    "background:#0891b2;color:#fff;font-size:.97rem;font-weight:600;"
    "cursor:pointer;margin-top:4px}"
    ".notice{color:#b91c1c;background:#fef2f2;border:1px solid #fecaca;"
    "border-radius:10px;padding:12px;font-size:.82rem;margin-bottom:20px;line-height:1.5}"
    "</style></head><body><div class=\"card\">"
    "<h2>PicFrame</h2>"
    "<div class=\"sub\">Device: %DEVID% &nbsp;|&nbsp; IP: %IP%</div>"
    "<div class=\"notice\">Cannot reach the PicFrames server. Update your server details below.</div>"
    "<form method=\"POST\" action=\"/save\">"
    "<div class=\"ig\"><label>PicFrames Server URL</label>"
    "<input type=\"text\" name=\"server_url\" value=\"%SERVERURL%\" "
    "placeholder=\"https://picframes.treee.house\" required></div>"
    "<div class=\"ig\"><label>Username</label>"
    "<input type=\"text\" name=\"username\" value=\"%USERNAME%\"></div>"
    "<div class=\"ig\"><label>Password</label>"
    "<input type=\"password\" name=\"token\" value=\"\" "
    "placeholder=\"Leave blank to keep existing\"></div>"
    "<input type=\"submit\" value=\"Save &amp; Reboot\"></form></div></body></html>";

struct TemplateVar {
  const char* key;
  String value;
};

String renderTemplate(const char* tmpl, const TemplateVar* replacements, size_t count) {
  String out(tmpl);
  for (size_t i = 0; i < count; i++) {
    out.replace(replacements[i].key, replacements[i].value);
  }
  return out;
}

const char* kSavedResponseHtml =
    "<!DOCTYPE html><html><head>"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>PicFrame Setup</title>"
    "<style>*{box-sizing:border-box;margin:0;padding:0}"
    "body{font-family:-apple-system,system-ui,sans-serif;background:#f1f5f9;color:#1e293b;"
    "min-height:100vh;display:flex;align-items:center;justify-content:center;padding:20px}"
    ".card{background:#ffffff;border:1px solid #e2e8f0;padding:32px;border-radius:16px;"
    "width:100%;max-width:440px;box-shadow:0 4px 16px rgba(15,23,42,.08);text-align:center}"
    "h2{font-weight:700;font-size:1.4rem;color:#0891b2;margin-bottom:6px}"
    ".sub{color:#64748b;font-size:.85rem}"
    "</style></head><body><div class=\"card\">"
    "<h2>Saved!</h2><div class=\"sub\">Rebooting and connecting&hellip;</div>"
    "</div></body></html>";

}  // namespace

String WifiManager::macAddress() {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char buf[18];
  snprintf(buf, sizeof(buf), "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3],
           mac[4], mac[5]);
  return String(buf);
}

bool WifiManager::connectStation(const String& ssid, const String& password,
                                 int maxAttempts, uint32_t attemptTimeoutMs) {
  WiFi.mode(WIFI_STA);
  if (WiFi.status() == WL_CONNECTED) return true;

  for (int attempt = 0; attempt < maxAttempts; attempt++) {
    WiFi.begin(ssid.c_str(), password.c_str());
    uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < attemptTimeoutMs) {
      delay(200);
    }
    if (WiFi.status() == WL_CONNECTED) return true;

    // Radio can be left in a bad internal state (e.g. after AP mode or a
    // soft reboot); reset the interface and retry, mirroring boot.py's
    // wlan.active(False) -> sleep(500ms) -> active(True) -> sleep(200ms).
    WiFi.mode(WIFI_OFF);
    delay(kRadioResetOffMs);
    WiFi.mode(WIFI_STA);
    delay(kRadioResetOnMs);
  }
  return WiFi.status() == WL_CONNECTED;
}

bool WifiManager::isPortalHost(const String& host) {
  String h = host;
  h.toLowerCase();
  return h.indexOf("192.168.4.1") >= 0 || h.indexOf("picframe.setup") >= 0;
}

bool WifiManager::isCaptivePortalProbePath(const String& path) {
  // Judgment call / enhancement over the MicroPython version: special-case
  // the well-known OS captive-portal probe paths so Android/iOS/Windows
  // pop the sign-in sheet faster. The Python version relies solely on the
  // Host-header check below, which still works for browser navigation.
  return path == "/generate_204" || path == "/hotspot-detect.html" || path == "/ncsi.txt" ||
         path == "/connecttest.txt";
}

void WifiManager::setupRoutes(WebServer& server, DNSServer& /*dns*/, const String& devId,
                               const String& mac, PortalReason reason, WifiSetupData& current,
                               WifiSetupSavedCallback onSaved, bool& savedFlag) {
  auto sendPortalRedirect = [&server]() {
    server.sendHeader("Location", "http://192.168.4.1/");
    server.sendHeader("Cache-Control", "no-cache");
    server.send(302, "text/plain", "");
  };

  auto serveForm = [&server, devId, mac, reason, &current]() {
    String err;
    if (reason == PortalReason::kUnreachable) {
      err = "<div class=\"err\">Cannot reach PicFrames server. Re-enter credentials to "
            "reconfigure.</div>";
    } else if (reason == PortalReason::kWifiFailed) {
      err = "<div class=\"err\">Could not connect to Wi-Fi. Check the network name and "
            "password.</div>";
    }
    String notice, tokenPh;
    if (current.token.length() > 0) {
      notice = "Already paired with your server! Enter your Wi-Fi network and password below "
               "(leave Password blank to keep existing pairing).";
      tokenPh = "Leave blank to keep existing";
    } else {
      notice = "Enter your Wi-Fi credentials and PicFrames server details.";
      tokenPh = "";
    }
    TemplateVar repl[] = {
        {"%DEVID%", devId},
        {"%MAC%", mac},
        {"%ERR%", err},
        {"%NOTICE%", notice},
        {"%TOKENPH%", tokenPh},
        {"%SSID%", htmlEscape(current.ssid)},
        {"%WIFIPASS%", htmlEscape(current.password)},
        {"%SERVERURL%", htmlEscape(current.serverUrl)},
        {"%USERNAME%", htmlEscape(current.username)},
    };
    String html = renderTemplate(kSetupHtmlTemplate, repl, sizeof(repl) / sizeof(repl[0]));
    server.send(200, "text/html", html);
  };

  server.on("/", HTTP_GET, [&server, serveForm]() {
    if (!isPortalHost(server.hostHeader())) {
      server.sendHeader("Location", "http://192.168.4.1/");
      server.sendHeader("Cache-Control", "no-cache");
      server.send(302, "text/plain", "");
      return;
    }
    serveForm();
  });

  server.on("/save", HTTP_POST, [&server, &current, onSaved, &savedFlag]() {
    String ssidV = server.arg("ssid");
    ssidV.trim();
    String wifiPassV = server.arg("wifi_pass");
    wifiPassV.trim();
    String serverUrlV = server.arg("server_url");
    serverUrlV.trim();
    if (serverUrlV.length() == 0) serverUrlV = "https://picframes.treee.house";
    String usernameV = server.arg("username");
    usernameV.trim();
    String tokenV = server.arg("token");
    tokenV.trim();

    if (ssidV.length() == 0) {
      server.send(400, "text/plain", "SSID required");
      return;
    }

    current.ssid = ssidV;
    current.password = wifiPassV;
    current.serverUrl = serverUrlV;
    current.username = usernameV;
    if (tokenV.length() > 0) current.token = tokenV;

    server.send(200, "text/html", kSavedResponseHtml);
    if (onSaved) onSaved(current);
    savedFlag = true;
  });

  server.onNotFound([&server, serveForm]() {
    String path = server.uri();
    if (isCaptivePortalProbePath(path) || !isPortalHost(server.hostHeader())) {
      server.sendHeader("Location", "http://192.168.4.1/");
      server.sendHeader("Cache-Control", "no-cache");
      server.send(302, "text/plain", "");
      return;
    }
    serveForm();
  });
}

bool WifiManager::runApSetupPortal(const String& mac, PortalReason reason,
                                    const WifiSetupData& current, WifiSetupSavedCallback onSaved) {
  String devId = devIdFromMac(mac);
  String apSsid = "PicFrame-" + macNoColons(mac);

  // Shut down STA -- a failed/scanning STA destabilizes the AP, matching
  // start_ap_and_portal()'s network.WLAN(STA_IF).active(False).
  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(apIp(), apIp(), IPAddress(255, 255, 255, 0));
  WiFi.softAP(apSsid.c_str());

  DNSServer dns;
  dns.start(53, "*", apIp());

  WebServer server(80);
  WifiSetupData workingData = current;
  bool saved = false;
  setupRoutes(server, dns, devId, mac, reason, workingData, onSaved, saved);
  server.begin();

  while (!saved) {
    dns.processNextRequest();
    server.handleClient();
    delay(1);
  }

  // Let the "Saved! Rebooting..." response flush before callers act
  // (typically by rebooting), mirroring the Python version's sleep before
  // closing sockets.
  delay(500);
  server.stop();
  dns.stop();
  WiFi.softAPdisconnect(true);
  return true;
}

void WifiManager::setupReconfigureRoutes(WebServer& server, const String& devId, const String& ip,
                                          WifiSetupData& current, WifiSetupSavedCallback onSaved,
                                          bool& savedFlag) {
  auto serveForm = [&server, devId, ip, &current]() {
    TemplateVar repl[] = {
        {"%DEVID%", devId},
        {"%IP%", ip},
        {"%SERVERURL%", htmlEscape(current.serverUrl)},
        {"%USERNAME%", htmlEscape(current.username)},
    };
    String html = renderTemplate(kReconfigHtmlTemplate, repl, 4);
    server.send(200, "text/html", html);
  };

  server.on("/", HTTP_GET, serveForm);

  server.on("/save", HTTP_POST, [&server, &current, onSaved, &savedFlag]() {
    String serverUrlV = server.arg("server_url");
    serverUrlV.trim();
    if (serverUrlV.length() > 0) current.serverUrl = serverUrlV;
    String usernameV = server.arg("username");
    usernameV.trim();
    current.username = usernameV;
    String tokenV = server.arg("token");
    tokenV.trim();
    if (tokenV.length() > 0) current.token = tokenV;

    server.send(200, "text/html", kSavedResponseHtml);
    if (onSaved) onSaved(current);
    savedFlag = true;
  });

  server.onNotFound(serveForm);
}

void WifiManager::runStaReconfigurePortal(const String& mac, const WifiSetupData& current,
                                           WifiSetupSavedCallback onSaved) {
  String devId = devIdFromMac(mac);
  String ip = WiFi.localIP().toString();

  WebServer server(80);
  WifiSetupData workingData = current;
  bool saved = false;
  setupReconfigureRoutes(server, devId, ip, workingData, onSaved, saved);
  server.begin();

  while (!saved) {
    server.handleClient();
    delay(1);
  }
  delay(500);
  server.stop();
}

}  // namespace XiaoCommon

#include <Arduino.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>

namespace {
const char *AP_SSID = "DOM_DVER_TEST_AP";
const char *AP_PASS = "12345678";
constexpr uint8_t AP_CHANNEL = 6;
constexpr bool AP_HIDDEN = false;
constexpr uint8_t AP_MAX_CONN = 4;

constexpr unsigned long REPORT_INTERVAL_MS = 5000;
constexpr unsigned long STA_CONNECT_TIMEOUT_MS = 15000;

constexpr uint8_t BUTTON_PIN = 23;
constexpr unsigned long BUTTON_DEBOUNCE_MS = 40;
constexpr int BUTTON_ACTIVE_LEVEL = HIGH;

constexpr uint8_t RELAY_PIN = 22;
constexpr int RELAY_ACTIVE_LEVEL = HIGH;

const char *PREF_NS = "wifi_cfg";
const char *PREF_KEY_VALID = "valid";
const char *PREF_KEY_SSID = "ssid";
const char *PREF_KEY_PASS = "pass";
const char *SHORTCUT_KEY = "domdver123";

WebServer server(80);

String lastConnectMsg = "No WiFi connect attempts yet.";
String lastRequestedSsid;
String savedSsid;
bool hasSavedCredentials = false;
bool apEnabled = false;

int lastRawButtonState = LOW;
int stableButtonState = LOW;
unsigned long lastButtonEdgeMs = 0;

bool relayOn = false;

bool isButtonPressed(int state) {
  return state == BUTTON_ACTIVE_LEVEL;
}

void applyRelayOutput() {
  int outputLevel = relayOn ? RELAY_ACTIVE_LEVEL : (RELAY_ACTIVE_LEVEL == HIGH ? LOW : HIGH);
  digitalWrite(RELAY_PIN, outputLevel);
}

void setRelayState(bool on) {
  if (relayOn == on) {
    return;
  }

  relayOn = on;
  applyRelayOutput();
  Serial.println(relayOn ? "Relay GPIO22: ON" : "Relay GPIO22: OFF");
}

void toggleRelay() {
  setRelayState(!relayOn);
}

String htmlEscape(const String &src) {
  String out;
  out.reserve(src.length() + 8);
  for (size_t i = 0; i < src.length(); i++) {
    char c = src.charAt(i);
    if (c == '&') {
      out += "&amp;";
    } else if (c == '<') {
      out += "&lt;";
    } else if (c == '>') {
      out += "&gt;";
    } else if (c == '"') {
      out += "&quot;";
    } else {
      out += c;
    }
  }
  return out;
}

String jsonEscape(const String &src) {
  String out;
  out.reserve(src.length() + 8);
  for (size_t i = 0; i < src.length(); i++) {
    char c = src.charAt(i);
    if (c == '\\' || c == '"') {
      out += '\\';
      out += c;
    } else if (c == '\n') {
      out += "\\n";
    } else if (c == '\r') {
      out += "\\r";
    } else {
      out += c;
    }
  }
  return out;
}

bool loadSavedCredentials(String &ssid, String &pass) {
  Preferences prefs;
  if (!prefs.begin(PREF_NS, false)) {
    return false;
  }

  bool valid = prefs.getBool(PREF_KEY_VALID, false);
  if (!valid) {
    prefs.end();
    return false;
  }

  ssid = prefs.getString(PREF_KEY_SSID, "");
  pass = prefs.getString(PREF_KEY_PASS, "");
  prefs.end();

  return !ssid.isEmpty() && ssid.length() <= 32 && pass.length() <= 64;
}

bool saveCredentials(const String &ssid, const String &pass) {
  Preferences prefs;
  if (!prefs.begin(PREF_NS, false)) {
    return false;
  }

  size_t ssidWritten = prefs.putString(PREF_KEY_SSID, ssid);
  size_t passWritten = prefs.putString(PREF_KEY_PASS, pass);
  bool validWritten = prefs.putBool(PREF_KEY_VALID, true) == 1;
  prefs.end();

  bool ok = ssidWritten == ssid.length() && passWritten == pass.length() && validWritten;
  if (ok) {
    hasSavedCredentials = true;
    savedSsid = ssid;
  }
  return ok;
}

void clearCredentials() {
  Preferences prefs;
  if (prefs.begin(PREF_NS, false)) {
    prefs.remove(PREF_KEY_SSID);
    prefs.remove(PREF_KEY_PASS);
    prefs.putBool(PREF_KEY_VALID, false);
    prefs.end();
  }
  hasSavedCredentials = false;
  savedSsid = "";
}

bool startAccessPoint() {
  WiFi.mode(WiFi.status() == WL_CONNECTED ? WIFI_AP_STA : WIFI_AP);
  bool ok = WiFi.softAP(AP_SSID, AP_PASS, AP_CHANNEL, AP_HIDDEN, AP_MAX_CONN);
  apEnabled = ok;
  if (ok) {
    Serial.println("Access Point enabled.");
    Serial.printf("AP IP: %s\n", WiFi.softAPIP().toString().c_str());
  } else {
    Serial.println("AP start failed.");
  }
  return ok;
}

void stopAccessPoint() {
  if (!apEnabled) {
    return;
  }

  WiFi.softAPdisconnect(true);
  apEnabled = false;
  if (WiFi.status() == WL_CONNECTED) {
    WiFi.mode(WIFI_STA);
  }
  Serial.println("Access Point disabled.");
}

bool connectToSta(const String &ssid, const String &pass, bool keepApEnabled) {
  WiFi.mode(keepApEnabled ? WIFI_AP_STA : WIFI_STA);
  WiFi.disconnect(false, false);
  delay(150);

  Serial.printf("Trying to connect to WiFi: %s\n", ssid.c_str());
  WiFi.begin(ssid.c_str(), pass.c_str());

  unsigned long started = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - started) < STA_CONNECT_TIMEOUT_MS) {
    delay(250);
    Serial.print('.');
  }
  Serial.println();

  return WiFi.status() == WL_CONNECTED;
}

String buildHtmlPage() {
  String html;
  html.reserve(2400);
  html += "<!doctype html><html><head><meta charset='utf-8'><meta name='viewport' "
          "content='width=device-width,initial-scale=1'><title>DOM_DVER AP test</title>";
  html += "<style>body{font-family:Arial,sans-serif;max-width:760px;margin:32px auto;padding:0 12px;}"
          "h1{font-size:24px} .card{background:#f5f5f5;padding:14px;border-radius:10px;margin-bottom:12px;}"
          "label{display:block;margin-top:10px}input{width:100%;padding:8px;box-sizing:border-box}"
          "button{margin-top:12px;padding:10px 14px;cursor:pointer}.muted{color:#555;font-size:13px}</style>";
  html += "</head><body><h1>DOM_DVER AP test</h1><div class='card'>";
  html += "AP enabled: <b>" + String(apEnabled ? "yes" : "no") + "</b><br>";
  html += "AP SSID: <b>" + String(AP_SSID) + "</b><br>";
  html += "AP IP: <b>" + (apEnabled ? WiFi.softAPIP().toString() : String("off")) + "</b><br>";
  html += "AP clients: <b>" + String(apEnabled ? WiFi.softAPgetStationNum() : 0) + "</b><br>";
  html += "Relay GPIO22: <b>" + String(relayOn ? "ON" : "OFF") + "</b><br>";
  html += "Uptime: <b>" + String(millis() / 1000) + " s</b><br>";
  html += "</div>";

  html += "<div class='card'><b>Saved WiFi:</b> ";
  if (hasSavedCredentials) {
    html += "<b>" + htmlEscape(savedSsid) + "</b>";
  } else {
    html += "none";
  }
  html += "</div>";

  html += "<div class='card'><b>STA status:</b> ";
  if (WiFi.status() == WL_CONNECTED) {
    html += "connected to <b>" + htmlEscape(WiFi.SSID()) + "</b><br>";
    html += "STA IP: <b>" + WiFi.localIP().toString() + "</b><br>";
  } else {
    html += "not connected<br>";
  }
  html += "Last result: " + htmlEscape(lastConnectMsg) + "</div>";

  html += "<div class='card'><b>Connect to new WiFi (saved on success)</b>";
  html += "<form method='POST' action='/connect'>";
  html += "<label>WiFi SSID</label><input name='ssid' maxlength='32' required value='";
  html += htmlEscape(lastRequestedSsid);
  html += "'>";
  html += "<label>WiFi password</label><input name='pass' maxlength='64' type='password'>";
  html += "<button type='submit'>Connect and save</button>";
  html += "</form>";
  html += "<form method='POST' action='/forget'><button type='submit'>Forget saved WiFi</button></form>";
  html += "<p class='muted'>If STA connect is successful, AP will be disabled automatically.</p>";
  html += "</div>";

  html += "<p><a href='/status'>JSON status</a></p></body></html>";
  return html;
}

void handleRoot() {
  server.send(200, "text/html", buildHtmlPage());
}

bool isShortcutAuthorized() {
  return server.hasArg("key") && server.arg("key") == SHORTCUT_KEY;
}

void handleRelayToggle() {
  if (!isShortcutAuthorized()) {
    server.send(403, "application/json", "{\"ok\":false,\"error\":\"forbidden\"}");
    return;
  }

  toggleRelay();
  String json = "{";
  json += "\"ok\":true,";
  json += "\"relay_on\":" + String(relayOn ? "true" : "false");
  json += "}";
  server.send(200, "application/json", json);
}

void handleConnect() {
  String ssid = server.arg("ssid");
  String pass = server.arg("pass");
  ssid.trim();

  if (ssid.isEmpty() || ssid.length() > 32 || pass.length() > 64) {
    lastConnectMsg = "Invalid SSID/password length.";
    server.sendHeader("Location", "/");
    server.send(303);
    return;
  }

  lastRequestedSsid = ssid;
  bool keepApDuringConnect = apEnabled;
  if (connectToSta(ssid, pass, keepApDuringConnect)) {
    if (saveCredentials(ssid, pass)) {
      lastConnectMsg = "Connected and saved: " + ssid + ", IP: " + WiFi.localIP().toString();
    } else {
      lastConnectMsg = "Connected, but save failed for: " + ssid;
    }
    Serial.println(lastConnectMsg);

    if (apEnabled) {
      stopAccessPoint();
    }

    String msg = lastConnectMsg + "\nAP disabled.\nOpen http://" + WiFi.localIP().toString() + "/";
    server.send(200, "text/plain", msg);
    return;
  }

  lastConnectMsg = "Failed to connect: " + ssid;
  Serial.println(lastConnectMsg);
  server.sendHeader("Location", "/");
  server.send(303);
}

void handleForget() {
  clearCredentials();
  WiFi.disconnect(false, false);
  lastConnectMsg = "Saved WiFi credentials cleared.";
  Serial.println(lastConnectMsg);

  if (!apEnabled) {
    startAccessPoint();
  }

  server.sendHeader("Location", "/");
  server.send(303);
}

void handleStatus() {
  String json = "{";
  json += "\"ap_enabled\":" + String(apEnabled ? "true" : "false") + ",";
  json += "\"ap_ssid\":\"" + String(AP_SSID) + "\",";
  json += "\"ap_ip\":\"" + (apEnabled ? WiFi.softAPIP().toString() : String("")) + "\",";
  json += "\"ap_clients\":" + String(apEnabled ? WiFi.softAPgetStationNum() : 0) + ",";
  json += "\"uptime_sec\":" + String(millis() / 1000) + ",";
  json += "\"sta_connected\":" + String(WiFi.status() == WL_CONNECTED ? "true" : "false") + ",";
  json += "\"sta_ssid\":\"" + jsonEscape(WiFi.status() == WL_CONNECTED ? WiFi.SSID() : String("")) + "\",";
  json += "\"sta_ip\":\"" + (WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String("")) + "\",";
  json += "\"saved_ssid\":\"" + jsonEscape(savedSsid) + "\",";
  json += "\"has_saved_credentials\":" + String(hasSavedCredentials ? "true" : "false") + ",";
  json += "\"last_result\":\"" + jsonEscape(lastConnectMsg) + "\",";
  json += "\"shortcut_toggle_path\":\"/relay/toggle?key=***\",";
  json += "\"relay_on\":" + String(relayOn ? "true" : "false");
  json += "}";
  server.send(200, "application/json", json);
}

void handleButtonState() {
  int rawState = digitalRead(BUTTON_PIN);
  if (rawState != lastRawButtonState) {
    lastRawButtonState = rawState;
    lastButtonEdgeMs = millis();
  }

  if ((millis() - lastButtonEdgeMs) >= BUTTON_DEBOUNCE_MS && rawState != stableButtonState) {
    stableButtonState = rawState;
    if (isButtonPressed(stableButtonState)) {
      toggleRelay();
      Serial.println("Button GPIO23: PRESSED");
    } else {
      Serial.println("Button GPIO23: RELEASED");
    }
  }
}
}  // namespace

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\nDOM_DVER AP test");

  pinMode(RELAY_PIN, OUTPUT);
  relayOn = false;
  applyRelayOutput();

  pinMode(BUTTON_PIN, INPUT_PULLDOWN);
  stableButtonState = digitalRead(BUTTON_PIN);
  lastRawButtonState = stableButtonState;

  WiFi.persistent(false);

  String ssid;
  String pass;
  hasSavedCredentials = loadSavedCredentials(ssid, pass);
  bool staConnected = false;

  if (hasSavedCredentials) {
    savedSsid = ssid;
    lastRequestedSsid = ssid;
    staConnected = connectToSta(ssid, pass, false);
    if (staConnected) {
      lastConnectMsg = "Auto connect OK: " + ssid + ", IP: " + WiFi.localIP().toString();
    } else {
      lastConnectMsg = "Auto connect failed: " + ssid;
    }
    Serial.println(lastConnectMsg);
  } else {
    lastConnectMsg = "No saved WiFi credentials.";
    Serial.println(lastConnectMsg);
  }

  if (!staConnected) {
    startAccessPoint();
  } else {
    apEnabled = false;
  }

  Serial.println("Relay GPIO22 ready.");
  Serial.println(relayOn ? "Relay GPIO22: ON" : "Relay GPIO22: OFF");
  Serial.println("Button GPIO23 ready (INPUT_PULLDOWN, pressed = HIGH).");
  Serial.println(isButtonPressed(stableButtonState) ? "Button GPIO23: PRESSED" : "Button GPIO23: RELEASED");

  server.on("/", HTTP_GET, handleRoot);
  server.on("/connect", HTTP_POST, handleConnect);
  server.on("/forget", HTTP_POST, handleForget);
  server.on("/status", HTTP_GET, handleStatus);
  server.on("/relay/toggle", HTTP_GET, handleRelayToggle);
  server.on("/relay/toggle", HTTP_POST, handleRelayToggle);
  server.begin();

  Serial.println("Web server started.");
  if (apEnabled) {
    Serial.printf("Open via AP: http://%s/\n", WiFi.softAPIP().toString().c_str());
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("Open via STA: http://%s/\n", WiFi.localIP().toString().c_str());
    Serial.printf("HTTP Shortcuts URL: http://%s/relay/toggle?key=%s\n",
                  WiFi.localIP().toString().c_str(),
                  SHORTCUT_KEY);
  }
}

void loop() {
  server.handleClient();
  handleButtonState();

  static unsigned long lastReport = 0;
  if (millis() - lastReport >= REPORT_INTERVAL_MS) {
    lastReport = millis();
    if (apEnabled) {
      Serial.printf("AP clients connected: %d\n", WiFi.softAPgetStationNum());
    }
  }

  delay(10);
}

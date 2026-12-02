// The web pages. The status page with its two buttons is open to everyone on the
// network; the settings page asks for the device password. The master also takes
// the slaves' messages here.
#include <WebServer.h>
#include <WiFi.h>

#include "app.h"
#include "link.h"

static const char *USER = "admin";
static const uint32_t RESTART_DELAY_MS = 2000;  // after saving, to send the answer
static const uint32_t RESTART_WAIT_MS = 15000;  // for a reading to end

static WebServer server(80);
static bool restarting = false;
static uint32_t restartAt = 0;

bool webRestarting() { return restarting; }

static String escapeHtml(const String &text) {
  String out;
  out.reserve(text.length());
  for (char c : text) {
    if (c == '&') out += "&amp;";
    else if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else if (c == '"') out += "&quot;";
    else if (c == '\'') out += "&#39;";
    else out += c;
  }
  return out;
}

static String page(const String &body, const char *refresh) {
  String html = F("<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
                  "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">");
  if (refresh != nullptr) {
    html += String(F("<meta http-equiv=\"refresh\" content=\"")) + refresh + "\">";
  }
  // The poller's own name, so several of them can be told apart in the browser.
  const String title =
      settings.name[0] != '\0' ? "Bionny poller (" + escapeHtml(settings.name) + ")" : "Bionny poller";
  html += "<title>" + title + "</title><style>";
  html += F(
            "body{font-family:Helvetica,sans-serif;max-width:480px;margin:0 auto;padding:12px}"
            "table{width:100%;border-collapse:collapse;margin-bottom:12px}"
            "td{padding:5px 2px;border-bottom:1px solid #ddd}"
            "td+td{text-align:right;font-weight:bold}"
            "form{display:inline}"
            "button{margin:0 8px 8px 0;background:#195b6a;color:#fff;border:0;border-radius:4px;"
            "padding:10px 18px;font-size:1em}"
            "small{color:#666;font-weight:normal}"
            "fieldset{border:1px solid #ccc;border-radius:4px;margin:0 0 12px}"
            "label{display:block;margin:8px 0}"
            "input,select{display:block;box-sizing:border-box;width:100%;padding:8px;font-size:1em}"
            ".error{color:#b00020;font-weight:bold}"
            "</style></head><body>");
  return html + "<h2>" + title + "</h2>" + body + "</body></html>";
}

// A short message with a way back.
static void message(const String &text, const char *refresh) {
  server.send(200, "text/html", page("<p>" + text + "</p><p><a href=\"/\">Back</a></p>", refresh));
}

// Whether the request came in over the setup network: from an address in it, to
// our address in it, while there is no other network.
static bool viaPortal() {
  if (!netPortalOpen() || netUp()) return false;
  const IPAddress own = WiFi.softAPIP(), other = server.client().remoteIP();
  return server.client().localIP() == own && other[0] == own[0] && other[1] == own[1] &&
         other[2] == own[2];
}

// The setup network is open only while there is no password yet; otherwise
// joining it already took the device password.
static bool allowed() {
  if (viaPortal()) {
    netPortalUsed();
    return true;
  }
  if (settingsComplete(settings) && server.authenticate(USER, settings.password)) return true;
  server.requestAuthentication(DIGEST_AUTH, "Bionny poller",
                               "The user name is admin, the password the device password.");
  return false;
}

// Refuse form posts that another web site makes the browser send.
static bool sameOrigin() {
  const String origin = server.header("Origin");
  if (origin.length() == 0 || origin == "http://" + server.hostHeader()) return true;
  server.send(403, "text/plain", "Cross-site request refused");
  return false;
}

static String row(const String &name, const String &value) {
  return "<tr><td>" + name + "</td><td>" + value + "</td></tr>";
}

static String valueRows(const JsonDocument &doc) {
  String rows;
  for (size_t i = 0; i < ENTITY_COUNT; i++) {
    const Entity &entity = ENTITIES[i];
    if (strncmp(entity.key, "bp_", 3) == 0) continue;  // shown separately
    JsonVariantConst value = doc[entity.key];
    String text = "-";
    if (!value.isNull()) {
      if (value.is<const char *>()) text = value.as<const char *>();
      else serializeJson(value, text);
      text = escapeHtml(text);
      if (entity.unit != nullptr) text += String(" ") + entity.unit;
    }
    rows += row(entity.name, text);
  }
  return rows;
}

static String bloodPressureRow() {
  String text = "-";
  if (lastBp.systolic != 0) {
    text = String(lastBp.systolic) + "/" + lastBp.diastolic + " mmHg<br>" +
           bpCategory(lastBp.systolic, lastBp.diastolic);
    struct tm when;
    if (localTimeOf(lastBp.at, when)) {
      char stamp[20];
      strftime(stamp, sizeof(stamp), "%d-%m %H:%M", &when);
      text += String("<br><small>measured ") + stamp + "</small>";
    }
  }
  if (bpStatus != nullptr) text += String("<br><small>") + bpStatus + "</small>";
  return row("Blood pressure", text);
}

// The master's list: who is there, how well each hears the band, and who reads.
static String pollerTable() {
  String rows;
  for (int i = 0; i < Scheduler::MAX_NODES; i++) {
    const Node *node = masterNode(i);
    if (node == nullptr) continue;
    const String name = escapeHtml(node->name);
    String text = node->rssi != 0 ? String(node->rssi) + " dBm" : String("band not heard");
    if (!masterOnline(i)) text = "offline";
    if (masterIsReader(i)) text += "<br><small>reads the band</small>";
    rows += row("<a href=\"http://" + name + ".local/\">" + name + "</a>", text);
  }
  if (rows.length() == 0) return "";
  String next = "reading now";
  if (!masterReading()) next = "next reading in " + ageText(masterSecondsToNext());
  return "<h3>Pollers</h3><table>" + rows + "</table><p><small>" + next + "</small></p>";
}

static void redirect(const String &to) {
  server.sendHeader("Location", to);
  server.send(302, "text/plain", "");
}

// Why the ESP32 last started, for telling a crash from a power cut.
static const char *startReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_SW: return "a restart";
    case ESP_RST_PANIC: return "a crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "a watchdog reset";
    case ESP_RST_BROWNOUT: return "a power dip";
    case ESP_RST_EXT: return "the reset button";
    default: return "an unknown reason";
  }
}

static void handleStatus() {
  if (!settingsComplete(settings)) {
    redirect("/settings");
    return;
  }
  String body = F("<form method=\"post\" action=\"/poll\"><button>Read the band now</button></form>"
                  "<form method=\"post\" action=\"/bp\"><button>Measure blood pressure</button></form>");
  if (settings.slave) {
    const String master = escapeHtml(settings.masterHost);
    body += "<p>Slave of <a href=\"http://" + master + "/\">" + master + "</a>: " +
            slaveStatus() + "</p>";
  }
  if (haveReading) {
    JsonDocument doc;
    readingToJson(lastReading, doc);
    body += "<p>Last reading " + ageText((millis() - lastReadingMs) / 1000) + " ago";
    if (!settings.slave) body += " by " + escapeHtml(lastReader);
    body += "</p><table>" + bloodPressureRow() + valueRows(doc);
    body += row("Signal", String(lastReading.rssi) + " dBm") + "</table>";
  } else {
    body += settings.slave ? "<p>No reading taken by this poller yet. The readings are on the "
                             "master's page, whichever poller took them.</p>"
                           : "<p>No reading yet.</p>";
    body += "<table>" + bloodPressureRow() + "</table>";
  }
  String footer;
  if (!settings.slave) {
    body += pollerTable();
    footer = "MQTT: " + String(mqttStatus()) + " &middot; " + escapeHtml(deviceId);
  } else {
    footer = escapeHtml(ownId);
  }
  footer += " &middot; up " + ageText(millis() / 1000) + ", started after " + startReason();
  body += "<p><small>" + footer +
          " &middot; version " APP_VERSION " &middot; <a href=\"/json\">JSON</a> &middot; "
          "<a href=\"/settings\">Settings</a></small></p>";
  server.send(200, "text/html", page(body, "60"));
}

// The last reading, with the last blood pressure even if it is an older one.
static void handleJson() {
  JsonDocument doc;
  if (haveReading) readingToJson(lastReading, doc);
  else doc.to<JsonObject>();
  bloodPressureToJson(lastBp.systolic, lastBp.diastolic, doc);
  struct tm when;
  if (lastBp.systolic != 0 && localTimeOf(lastBp.at, when)) {
    char stamp[24];
    strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &when);
    doc["bp_measured_at"] = stamp;
  }
  String json;
  serializeJsonPretty(doc, json);
  server.send(200, "application/json", json);
}

// The form for all settings. Saved passwords are never sent out.
static String settingsForm(const Settings &shown, const char *error) {
  static const char *const GROUPS[] = {"This poller", "WiFi", "Master to report to", "Band", "MQTT"};
  String body = F("<p><a href=\"/\">Back</a></p>");
  if (!settingsComplete(settings)) {
    body = F("<p>Welcome. Fill in at least the device password and your WiFi network.</p>");
  }
  if (error != nullptr) body += "<p class=\"error\">Not saved. " + escapeHtml(error) + "</p>";
  body += F("<form method=\"post\" action=\"/settings\" style=\"display:block\">");
  int group = -1;
  for (size_t i = 0; i < FIELD_COUNT; i++) {
    const Field &f = FIELDS[i];
    if (f.group != group) {
      if (group >= 0) body += "</fieldset>";
      group = f.group;
      const char *role = group == GROUP_SLAVE ? "slave"
                         : group >= GROUP_BAND ? "master"
                                               : "";
      body += String("<fieldset class=\"") + role + "\"><legend>" + GROUPS[group] + "</legend>";
    }
    body += String("<label>") + f.label;
    if (f.kind == FIELD_ROLE) {
      body += String("<select name=\"role\" id=\"role\"><option value=\"master\">Master</option>"
                     "<option value=\"slave\"") +
              (shown.slave ? " selected" : "") + ">Slave</option></select>";
    } else {
      body += String("<input name=\"") + f.key + "\"";
      if (f.kind == FIELD_NUMBER) {
        body += String(" type=\"number\" min=\"") + f.low + "\" max=\"" + f.high + "\" value=\"" +
                fieldNumber(shown, f) + "\"";
      } else if (f.kind == FIELD_SECRET) {
        body += String(" type=\"password\" autocomplete=\"new-password\" maxlength=\"") +
                (f.size - 1) + "\"";
        if (fieldText(settings, f)[0] != '\0') body += " placeholder=\"unchanged\"";
      } else {
        body += String(" maxlength=\"") + (f.size - 1) +
                "\" autocapitalize=\"none\" value=\"" + escapeHtml(fieldText(shown, f)) + "\"";
      }
      body += ">";
    }
    if (f.hint != nullptr) body += String("<small>") + escapeHtml(f.hint) + "</small>";
    body += "</label>";
    if (strcmp(f.key, "password") == 0) {
      body += String("<label>Device password again<input name=\"") + PASSWORD_AGAIN +
              "\" type=\"password\" autocomplete=\"new-password\" maxlength=\"" + (f.size - 1) +
              "\"></label>";
    }
  }
  body += F("</fieldset><button>Save and restart</button></form>"
            "<p><small>Holding the BOOT button for 5 seconds clears all settings.</small></p>"
            "<script>"
            // Show only what the chosen role uses.
            "var role=document.getElementById('role');function show(){"
            "['master','slave'].forEach(function(r){document.querySelectorAll('fieldset.'+r)"
            ".forEach(function(f){f.style.display=role.value==r?'':'none'})})}"
            "role.onchange=show;show();"
            // While typing, tell the poller, so that it leaves the setup network be.
            "var told=0;document.addEventListener('input',function(){"
            "if(Date.now()-told>10000){told=Date.now();fetch('/typing').catch(function(){})}});"
            "</script>");
  return body;
}

static void handleSettings() {
  if (!allowed()) return;
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "text/html", page(settingsForm(settings, nullptr), nullptr));
}

static void handleTyping() {
  if (viaPortal()) netPortalUsed();
  server.send(204, "text/plain", "");
}

static void handleSave() {
  if (!allowed() || !sameOrigin()) return;
  static String value;  // lives until the next lookup
  auto lookup = [](const char *key) -> const char * {
    if (!server.hasArg(key)) return nullptr;
    value = server.arg(key);
    // Passwords and network names are taken as typed.
    if (strstr(key, "password") == nullptr && strcmp(key, "wifi_ssid") != 0) value.trim();
    return value.c_str();
  };
  Settings next = settings;
  const char *error = settingsApply(next, lookup, ownId + strlen(ownId) - 4);
  if (error == nullptr && !settingsStore(next)) error = "Writing to flash failed";
  if (error != nullptr) {
    // Show what was entered again, except passwords.
    Settings shown = settings;
    for (size_t i = 0; i < FIELD_COUNT; i++) {
      const Field &f = FIELDS[i];
      if (f.kind == FIELD_ROLE) shown.slave = server.arg(f.key) == "slave";
      else if (f.kind == FIELD_TEXT) strlcpy(fieldText(shown, f), server.arg(f.key).c_str(), f.size);
      else if (f.kind == FIELD_NUMBER) fieldNumber(shown, f) = server.arg(f.key).toInt();
    }
    server.send(200, "text/html", page(settingsForm(shown, error), nullptr));
    return;
  }
  restarting = true;
  restartAt = millis() + RESTART_DELAY_MS;
  bandAbort();
  server.send(200, "text/html",
              page("<p>Saved. The poller restarts and is then at <b>http://" +
                       escapeHtml(next.name) +
                       ".local/</b> on your network.</p><p>If it cannot join the network, the "
                       "setup network opens again after about a minute.</p>",
                   nullptr));
}

static void handleButton(bool bp) {
  if (!sameOrigin()) return;
  if (!settingsComplete(settings) || !netUp()) {
    message("Not possible while the poller is not on your WiFi network.", nullptr);
    return;
  }
  if (settings.slave && !slaveConnected()) {
    message("Not possible while the master does not answer.", nullptr);
    return;
  }
  pollerRequest(bp);
  if (bp) message("Measuring: wear the band and hold your arm still for about a minute.", "60;url=/");
  else message("Reading the band, this takes about 20 seconds.", "25;url=/");
}

static void handlePoll() { handleButton(false); }
static void handleBloodPressure() { handleButton(true); }

// A slave checking in.
static void handleNode() {
  if (settings.slave || !settingsComplete(settings) || !netUp()) {
    server.send(404, "text/plain", "Not a master");
    return;
  }
  // A task given now would be forgotten by the restart.
  if (restarting) {
    server.send(503, "text/plain", "Restarting");
    return;
  }
  String answer, signature;
  const int status = masterAnswer(server.arg("plain"), server.header(LINK_HEADER), answer, signature);
  if (signature.length() > 0) server.sendHeader(LINK_HEADER, signature);
  server.send(status, "application/json", answer);
}

// Phones check for internet access with all kinds of addresses: send those who
// come in over the setup network to the settings page.
static void handleOther() {
  if (viaPortal()) redirect("http://" + WiFi.softAPIP().toString() + "/settings");
  else server.send(404, "text/plain", "Not found");
}

void webBegin() {
  static const char *headers[] = {"Origin", LINK_HEADER};
  server.collectHeaders(headers, 2);
  server.on("/", HTTP_GET, handleStatus);
  server.on("/json", HTTP_GET, handleJson);
  server.on("/settings", HTTP_GET, handleSettings);
  server.on("/settings", HTTP_POST, handleSave);
  server.on("/typing", HTTP_GET, handleTyping);
  server.on("/poll", HTTP_POST, handlePoll);
  server.on("/bp", HTTP_POST, handleBloodPressure);
  server.on(LINK_PATH, HTTP_POST, handleNode);
  server.onNotFound(handleOther);
  server.begin();
}

void webLoop() {
  server.handleClient();
  if (!restarting || (int32_t)(millis() - restartAt) < 0) return;
  if (!bleBusy() || millis() - restartAt >= RESTART_WAIT_MS) ESP.restart();
}

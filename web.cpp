// The status page: the last values as a list, and two buttons. There is no
// login and nothing can be configured here; settings come from secrets.h.
#include <WebServer.h>

#include "app.h"

static WebServer server(80);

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
  return String(F("<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
                  "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
                  "<meta http-equiv=\"refresh\" content=\"")) +
         refresh +
         F("\"><title>Bionny poller</title><style>"
           "body{font-family:Helvetica,sans-serif;max-width:480px;margin:0 auto;padding:12px}"
           "table{width:100%;border-collapse:collapse}"
           "td{padding:5px 2px;border-bottom:1px solid #ddd}"
           "td+td{text-align:right;font-weight:bold}"
           "form{display:inline}"
           "button{margin:0 8px 8px 0;background:#195b6a;color:#fff;border:0;border-radius:4px;"
           "padding:10px 18px;font-size:1em}"
           "small{color:#666;font-weight:normal}"
           "</style></head><body><h2>Bionny poller</h2>") +
         body + "</body></html>";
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

static void handleStatus() {
  String body = F("<form method=\"post\" action=\"/poll\"><button>Read the band now</button></form>"
                  "<form method=\"post\" action=\"/bp\"><button>Measure blood pressure</button></form>");
  if (haveReading) {
    JsonDocument doc;
    readingToJson(lastReading, doc);
    body += "<p>Last reading " + ageText((millis() - lastReadingMs) / 1000) + " ago</p><table>";
    body += bloodPressureRow() + valueRows(doc);
    body += row("Signal", String(lastReading.rssi) + " dBm") + "</table>";
  } else {
    body += "<p>No reading yet.</p><table>" + bloodPressureRow() + "</table>";
  }
  const String sharedNote = mqttSharedNote();
  if (sharedNote.length() > 0) body += "<p><small>" + escapeHtml(sharedNote) + "</small></p>";
  body += "<p><small>MQTT: " + String(mqttStatus()) + " &middot; " + deviceId +
          " &middot; version " APP_VERSION " &middot; <a href=\"/json\">JSON</a></small></p>";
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

// Refuse form posts that another web site makes the browser send.
static bool sameOrigin() {
  const String origin = server.header("Origin");
  if (origin.length() == 0 || origin == "http://" + server.hostHeader()) return true;
  server.send(403, "text/plain", "Cross-site request refused");
  return false;
}

static void handlePoll() {
  if (!sameOrigin()) return;
  pollRequested = true;
  server.send(200, "text/html",
              page("<p>Reading the band, this takes about 20 seconds.</p><p><a href=\"/\">Back</a></p>",
                   "20;url=/"));
}

static void handleBloodPressure() {
  if (!sameOrigin()) return;
  bpRequested = true;
  pollRequested = true;
  bpStatus = "measuring ...";
  server.send(200, "text/html",
              page("<p>Measuring: wear the band and hold your arm still for about a minute.</p>"
                   "<p><a href=\"/\">Back</a></p>",
                   "60;url=/"));
}

void webBegin() {
  static const char *headers[] = {"Origin"};
  server.collectHeaders(headers, 1);
  server.on("/", HTTP_GET, handleStatus);
  server.on("/json", HTTP_GET, handleJson);
  server.on("/poll", HTTP_POST, handlePoll);
  server.on("/bp", HTTP_POST, handleBloodPressure);
  server.begin();
}

void webLoop() {
  server.handleClient();
}

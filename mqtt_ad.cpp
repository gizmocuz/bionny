// MQTT publishing with Home Assistant auto discovery, as understood by the
// Domoticz "MQTT Auto Discovery" gateway.
#include <Preferences.h>
#include <PubSubClient.h>
#include <WiFi.h>

#include "app.h"
#include "coordination.h"

static const uint32_t RECONNECT_MS = 30000;
static const uint32_t SLEEP_SETTLE_MINUTES = 60;
static const uint32_t BIRTH_DELAY_MS = 15000;  // time to set up the sensors

static WiFiClient network;
static PubSubClient mqtt(network);
static String stateTopic;
static String availabilityTopic;
static uint32_t lastAttempt = 0;
static bool attempted = false;
static bool statePending = false;
static bool repeating = false;  // the pending reading was sent before
static bool birthSeen = false;
static uint32_t birthAt = 0;
static int32_t dayShown = -1;  // day of the totals last published, -1 = none or reset

// Sharing the band (SHARED_ID).
static Coordination others;
static String sharedTopic;
static time_t ownReadAt = 0;
static bool announcePending = false;  // a reading the others were not told about

static bool isShared() { return strlen(SHARED_ID) > 0; }

// Only the values that belong to one day; Domoticz skips the missing fields.
static const char *ZERO_TOTALS =
    "{\"steps\":0,\"running_steps\":0,\"distance_km\":0,\"calories_kcal\":0,\"active_minutes\":0,"
    "\"sleep_total\":0,\"sleep_deep\":0,\"sleep_light\":0,\"sleep_rem\":0,\"sleep_awake\":0}";

static int32_t dayNumber(const struct tm &t) { return t.tm_year * 366 + t.tm_yday; }

// Kept in flash, so the reset still happens after a restart or power cut.
static void setDayShown(int32_t day) {
  if (day == dayShown) return;  // spare the flash
  dayShown = day;
  Preferences prefs;
  if (prefs.begin("bionny", false)) {
    prefs.putInt("day_shown", day);
    prefs.end();
  }
}

// No key or object id may contain "pressure", "temperature" or "humidity":
// Domoticz would take the value for a weather sensor.
// "battery" as object id would be hidden by Domoticz, hence "band_charge".
const Entity ENTITIES[] = {
    {"sensor", "heart_rate", "Heart rate", "heart_rate", "bpm", nullptr, nullptr, "mdi:heart-pulse"},
    {"sensor", "resting_hr", "Resting heart rate (estimate)", "resting_hr", "bpm", nullptr, nullptr, "mdi:heart"},
    {"sensor", "hrv", "HRV", "hrv", "ms", nullptr, nullptr, "mdi:heart-flash"},
    {"sensor", "hrv_average", "HRV today", "hrv_average", "ms", nullptr, nullptr, "mdi:heart-flash"},
    {"sensor", "hrv_rhr", "HRV / RHR (estimate)", "hrv_rhr", "ratio", nullptr, nullptr, "mdi:scale-balance"},
    {"sensor", "cardio_fitness", "Cardio fitness (estimate)", "cardio_fitness", "ml/kg/min", nullptr, nullptr, "mdi:run-fast"},
    {"sensor", "stress", "Stress", "stress", "score", nullptr, nullptr, "mdi:head-alert"},
    {"sensor", "oxygen", "Oxygen level", "oxygen", "%", nullptr, nullptr, "mdi:water-percent"},
    {"sensor", "bp_systolic", "Blood pressure systolic", "bp_systolic", "mmHg", nullptr, nullptr, "mdi:arrow-up-bold"},
    {"sensor", "bp_diastolic", "Blood pressure diastolic", "bp_diastolic", "mmHg", nullptr, nullptr, "mdi:arrow-down-bold"},
    {"sensor", "bp_status", "Blood pressure status", "bp_status", nullptr, nullptr, nullptr, "mdi:heart-plus"},
    {"sensor", "sleep_total", "Sleep", "sleep_total", "min", nullptr, nullptr, "mdi:sleep"},
    {"sensor", "sleep_deep", "Sleep deep", "sleep_deep", "min", nullptr, nullptr, "mdi:sleep"},
    {"sensor", "sleep_light", "Sleep light", "sleep_light", "min", nullptr, nullptr, "mdi:sleep"},
    {"sensor", "sleep_rem", "Sleep REM", "sleep_rem", "min", nullptr, nullptr, "mdi:sleep"},
    {"sensor", "sleep_awake", "Sleep awake", "sleep_awake", "min", nullptr, nullptr, "mdi:sleep-off"},
    {"sensor", "sleep_start", "Sleep start", "sleep_start", nullptr, nullptr, nullptr, "mdi:bed"},
    {"sensor", "sleep_end", "Sleep end", "sleep_end", nullptr, nullptr, nullptr, "mdi:alarm"},
    {"sensor", "steps", "Steps", "steps", "steps", nullptr, nullptr, "mdi:walk"},
    {"sensor", "running_steps", "Running steps", "running_steps", "steps", nullptr, nullptr, "mdi:run"},
    {"sensor", "distance", "Distance", "distance_km", "km", nullptr, nullptr, "mdi:map-marker-distance"},
    {"sensor", "calories", "Calories", "calories_kcal", "kcal", nullptr, nullptr, "mdi:fire"},
    {"sensor", "active_minutes", "Active time", "active_minutes", "min", nullptr, nullptr, "mdi:timer-outline"},
    {"sensor", "band_charge", "Band battery", "battery", "%", "battery", "diagnostic", nullptr},
    {"binary_sensor", "charging", "Charging", "charging", nullptr, "battery_charging", nullptr, nullptr},
    {"sensor", "last_reading", "Last reading", "last_reading", nullptr, nullptr, nullptr, "mdi:clock-outline"},
};
const size_t ENTITY_COUNT = sizeof(ENTITIES) / sizeof(ENTITIES[0]);

static String clockText(uint16_t minutes) {
  char text[6];
  snprintf(text, sizeof(text), "%02u:%02u", (minutes / 60) % 24, minutes % 60);
  return text;
}

void bloodPressureToJson(uint8_t systolic, uint8_t diastolic, JsonDocument &doc) {
  if (systolic == 0) return;
  doc["bp_systolic"] = systolic;
  doc["bp_diastolic"] = diastolic;
  doc["bp_status"] =
      String(bpCategory(systolic, diastolic)) + " (" + systolic + "/" + diastolic + ")";
}

// Only values that are available are put in.
void readingToJson(const Reading &r, JsonDocument &doc) {
  auto add = [&doc](const char *key, unsigned value) {
    if (value != 0) doc[key] = value;
  };
  add("heart_rate", r.heartRate);
  add("resting_hr", r.restingHr);
  add("hrv", r.hrv);
  add("hrv_average", r.hrvAverage);
  add("stress", r.stress);
  add("oxygen", r.oxygen);
  bloodPressureToJson(r.systolic, r.diastolic, doc);

  struct tm local;
  const bool timed = localTimeOf(r.readAt, local);
  if (r.restingHr != 0) {
    if (r.hrvAverage != 0) {
      doc["hrv_rhr"] = serialized(String((float)r.hrvAverage / r.restingHr, 2));
    }
    // Uth-Sorensen estimate: 15.3 x maximum / resting heart rate, with the
    // maximum taken as 208 - 0.7 x age. Not the app's own figure.
    if (BIRTH_YEAR > 1900 && timed) {
      const float maximum = 208.0f - 0.7f * (local.tm_year + 1900 - BIRTH_YEAR);
      doc["cardio_fitness"] = serialized(String(15.3f * maximum / r.restingHr, 1));
    }
  }
  if (r.hasSleep) {
    // Like the app, the total includes the time awake.
    doc["sleep_total"] = r.sleepDeep + r.sleepLight + r.sleepRem + r.sleepAwake;
    doc["sleep_deep"] = r.sleepDeep;
    doc["sleep_light"] = r.sleepLight;
    doc["sleep_rem"] = r.sleepRem;
    doc["sleep_awake"] = r.sleepAwake;
    doc["sleep_start"] = clockText(r.sleepStart);
    doc["sleep_end"] = clockText(r.sleepEnd);
  }

  doc["steps"] = r.steps;
  doc["running_steps"] = r.runningSteps;
  doc["distance_km"] = serialized(String(r.distance / 1000.0, 3));
  // The band's unit is assumed to be calories (1/1000 kcal).
  doc["calories_kcal"] = serialized(String(r.calories / 1000.0, 1));
  doc["active_minutes"] = r.activeMinutes;
  doc["battery"] = r.battery;
  doc["charging"] = r.charging ? "ON" : "OFF";
  doc["rssi"] = r.rssi;
  doc["firmware"] = r.firmware;
  if (timed) {
    char stamp[24];
    strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &local);
    doc["last_reading"] = stamp;
    struct tm utc;
    gmtime_r(&r.readAt, &utc);
    strftime(stamp, sizeof(stamp), "%Y-%m-%dT%H:%M:%SZ", &utc);
    doc["read_at"] = stamp;
  }
}

// Values that count up during the day and restart at 0.
static bool isDayTotal(const char *key) {
  for (const char *total : {"steps", "running_steps", "distance_km", "calories_kcal", "active_minutes"}) {
    if (strcmp(key, total) == 0) return true;
  }
  return false;
}

static bool publishDiscovery(const Entity &entity) {
  JsonDocument doc;
  doc["name"] = entity.name;
  doc["unique_id"] = String(deviceId) + "_" + entity.id;
  doc["state_topic"] = stateTopic;
  // A message holds only the values available at that moment. For a missing one
  // a number or switch renders nothing, which is ignored. Home Assistant would
  // empty a text, so that keeps its state.
  const bool isText = entity.unit == nullptr && strcmp(entity.component, "sensor") == 0;
  doc["value_template"] = String("{{ value_json.") + entity.key +
                          (isText ? " | default(this.state) }}" : " | default('') }}");
  // No availability topic: on every "online" Domoticz marks the old values as
  // just updated and logs them again, also those of an earlier day.
  if (entity.unit != nullptr) {
    doc["unit_of_measurement"] = entity.unit;
    // for Home Assistant's long-term statistics
    doc["state_class"] = isDayTotal(entity.key) ? "total_increasing" : "measurement";
  }
  if (entity.deviceClass != nullptr) doc["device_class"] = entity.deviceClass;
  if (entity.category != nullptr) doc["entity_category"] = entity.category;
  if (entity.icon != nullptr) doc["icon"] = entity.icon;
  if (strcmp(entity.component, "binary_sensor") == 0) {
    doc["payload_on"] = "ON";
    doc["payload_off"] = "OFF";
  }

  JsonObject device = doc["device"].to<JsonObject>();
  device["identifiers"].to<JsonArray>().add(deviceId);
  device["name"] = "Bionny";
  device["manufacturer"] = "GizMoCuz";
  device["model"] = "Bionny ESP32 poller";
  device["sw_version"] = APP_VERSION;

  String payload;
  serializeJson(doc, payload);
  const String topic = String(MQTT_CONFIG) + "/" + entity.component + "/" + deviceId + "/" +
                       entity.id + "/config";
  return mqtt.publish(topic.c_str(), payload.c_str(), true);
}

// The band may report a night that is still going on, so sleep is held back
// until it ended this long ago.
static bool sleepOver(const Reading &r) {
  struct tm read;
  return localTimeOf(r.readAt, read) &&
         secondsOfDay(read) / 60 >= r.sleepEnd + SLEEP_SETTLE_MINUTES;
}

// Replace the values of the day shown with 0.
static bool publishZeros() {
  if (!mqtt.publish(stateTopic.c_str(), ZERO_TOTALS, false)) {
    mqtt.disconnect();  // reconnect and try again
    return false;
  }
  setDayShown(-1);
  Serial.println("Day totals reset to 0");
  return true;
}

// Totals of today that another poller published are on show: they must not be
// taken for an older day's and reset to 0. Not from RESET_AT on, or the reset
// would repeat.
static void adoptOthersDay(const struct tm &now) {
  struct tm read;
  if (secondsOfDay(now) < RESET_AT && localTimeOf(others.readAt, read) &&
      dayNumber(read) == dayNumber(now)) {
    setDayShown(dayNumber(now));
  }
}

// Send the latest reading if it has not gone out yet and is still current.
// Just before midnight, or when another poller has read the band since, only a
// blood pressure result goes out: it is not a total of the day.
static void publishPending() {
  if (!statePending || !mqtt.connected()) return;
  bool stale = millis() - lastReadingMs > POLL_SECONDS * 3000UL;
  bool quiet = false;
  struct tm now, read;
  const bool clockSet = localTimeOf(time(nullptr), now);
  if (clockSet && localTimeOf(lastReading.readAt, read)) {
    stale = stale || dayNumber(read) != dayNumber(now);
    quiet = secondsOfDay(now) >= QUIET_FROM;
  }
  if (clockSet) {
    others.checkClock(time(nullptr));
    adoptOthersDay(now);
  }
  // Another poller has read the band since: don't put older values over its.
  // Compared by the end of the readings, as that is what the pollers tell.
  const bool overtaken = ownReadAt != 0 && others.readAt > ownReadAt;
  stale = stale || (overtaken && others.bpAt > ownReadAt);  // measured since, too
  const bool bpOnly = quiet || overtaken;
  if (stale || (bpOnly && (repeating || lastReading.systolic == 0))) {
    statePending = false;  // would be logged as a value of the wrong time or day
    return;
  }
  // The reset around midnight was missed: do it before the new values, or an
  // earlier day's sleep stays when this reading has none.
  if (clockSet && dayShown >= 0 && dayShown != dayNumber(now) && !publishZeros()) return;
  JsonDocument doc;
  if (bpOnly) {
    bloodPressureToJson(lastReading.systolic, lastReading.diastolic, doc);
  } else {
    readingToJson(lastReading, doc);
    if (!sleepOver(lastReading)) {
      for (size_t i = 0; i < ENTITY_COUNT; i++) {
        if (strncmp(ENTITIES[i].key, "sleep_", 6) == 0) doc.remove(ENTITIES[i].key);
      }
    }
    // A repeat must not make an older measurement look like a new one.
    if (repeating && millis() - lastReadingMs > 5 * 60000UL) {
      doc.remove("bp_systolic");
      doc.remove("bp_diastolic");
      doc.remove("bp_status");
    }
  }
  String json;
  serializeJson(doc, json);
  // Not retained: after a restart Domoticz would log an old reading as new.
  if (mqtt.publish(stateTopic.c_str(), json.c_str(), false)) {
    statePending = false;
    if (clockSet && !bpOnly) setDayShown(dayNumber(now));
    Serial.println("Published to MQTT");
  } else {
    Serial.println("MQTT publish failed");
    mqtt.disconnect();  // reconnect and try again
  }
}

// Around midnight, replace the day's totals with 0 so they are not logged as
// the new day's values.
static void resetTotals() {
  struct tm now;
  if (!mqtt.connected() || !localTimeOf(time(nullptr), now)) return;
  adoptOthersDay(now);
  if (dayShown < 0) return;
  if (dayNumber(now) == dayShown && secondsOfDay(now) < RESET_AT) return;
  publishZeros();
}

// What another poller tells about the band.
static void onShared(const uint8_t *payload, unsigned int length) {
  JsonDocument doc;
  if (deserializeJson(doc, reinterpret_cast<const char *>(payload), length)) return;
  const char *by = doc["by"] | "";
  if (*by == '\0') return;
  const time_t busy = doc["busy"].as<uint32_t>();
  const time_t read = doc["read"].as<uint32_t>();
  const time_t bp = doc["bp"].as<uint32_t>();
  const time_t now = time(nullptr);
  struct tm local;
  others.receive(ownId, by, busy, read, bp, localTimeOf(now, local) ? now : 0);
}

// Tell the other pollers. Only a reading is retained, so that a poller that
// (re)connects learns about the newest one.
static bool announce(time_t busy, time_t read, bool retain) {
  JsonDocument doc;
  doc["by"] = ownId;
  doc["busy"] = (uint32_t)busy;
  doc["read"] = (uint32_t)read;
  doc["bp"] = (uint32_t)others.bpAt;
  String json;
  serializeJson(doc, json);
  return mqtt.publish(sharedTopic.c_str(), json.c_str(), retain);
}

static void announceReading() {
  if (!announcePending || !mqtt.connected()) return;
  // Overtaken by a newer reading, only the blood pressure time is still news.
  const bool newest = others.readAt <= ownReadAt;
  if (announce(0, newest ? ownReadAt : 0, newest)) announcePending = false;
}

uint32_t mqttHoldOff() {
  const time_t now = time(nullptr);
  struct tm local;
  if (!isShared() || !mqtt.connected() || !localTimeOf(now, local)) return 0;
  others.checkClock(now);
  return others.holdOff(now, secondsOfDay(local), POLL_SECONDS, FINAL_POLL_AT);
}

bool mqttBpRecent() {
  const time_t now = time(nullptr);
  struct tm local;
  if (!isShared() || !localTimeOf(now, local)) return false;
  others.checkClock(now);
  return others.bpRecent(now, BP_MINUTES * 60UL);
}

bool mqttClaimBand(int rssi, bool forced) {
  if (!isShared() || !mqtt.connected()) return true;
  if (!forced) {
    // Wait according to the signal while listening to the others.
    const uint32_t start = millis();
    do {
      if (!mqtt.loop()) return true;
      delay(20);
    } while (network.available() || millis() - start < Coordination::headStartMs(rssi));
    if (mqttHoldOff() > 0) return false;
  }
  const time_t now = time(nullptr);
  struct tm local;
  if (localTimeOf(now, local)) announce(now, 0, false);
  return true;
}

void mqttBandDone(bool read, bool measured) {
  const time_t now = time(nullptr);
  struct tm local;
  if (!isShared() || !localTimeOf(now, local)) return;
  if (measured) others.bpAt = now;
  if (read) {
    ownReadAt = now;
    announcePending = true;
    announceReading();
  } else if (mqtt.connected()) {
    announce(0, 0, false);
  }
}

String mqttSharedNote() {
  if (!isShared()) return "";
  String note = String("Shared, this poller is ") + ownId;
  const time_t now = time(nullptr);
  struct tm local;
  if (others.readAt != 0 && localTimeOf(now, local) && now >= others.readAt) {
    note += String("; ") + others.readBy + " read the band " + ageText(now - others.readAt) + " ago";
  }
  return note;
}

// Subscriptions: the other pollers, and <prefix>/status, where Home Assistant
// (and Domoticz) announce that they have started. Called from mqtt.loop(), so
// only note things here.
static void onMessage(char *topic, uint8_t *payload, unsigned int length) {
  if (isShared() && sharedTopic == topic) {
    onShared(payload, length);
    return;
  }
  if (length != 6 || memcmp(payload, "online", 6) != 0) return;
  birthSeen = true;
  birthAt = millis();
}

// Values are not retained: send the last reading again to a restarted server.
static void answerBirth() {
  if (!birthSeen || millis() - birthAt < BIRTH_DELAY_MS) return;
  birthSeen = false;
  // Only the current reading: an older one would be logged as new again.
  if (!haveReading || statePending || millis() - lastReadingMs > (POLL_SECONDS + 120) * 1000UL) return;
  statePending = true;
  repeating = true;
}

void mqttBegin() {
  stateTopic = strlen(MQTT_TOPIC) > 0 ? MQTT_TOPIC : "bionny/state";
  availabilityTopic = stateTopic + "/availability";
  if (isShared()) availabilityTopic += String("/") + ownId;  // one per poller
  sharedTopic = stateTopic + "/shared";
  Preferences prefs;
  if (prefs.begin("bionny", false)) {
    dayShown = prefs.getInt("day_shown", -1);
    prefs.end();
  }
  mqtt.setBufferSize(2048);
  mqtt.setKeepAlive(240);  // a poll with a measurement blocks the loop for a while
  mqtt.setSocketTimeout(5);
  mqtt.setCallback(onMessage);
}

void mqttLoop() {
  if (strlen(MQTT_HOST) == 0 || WiFi.status() != WL_CONNECTED) return;
  static bool wasConnected = false;
  if (mqtt.loop()) {
    wasConnected = true;
    announceReading();
    answerBirth();
    publishPending();
    resetTotals();
    return;
  }
  if (wasConnected) {
    wasConnected = false;
    Serial.printf("MQTT: connection lost, state %d, WiFi status %d\n", mqtt.state(),
                  (int)WiFi.status());
  }
  if (attempted && millis() - lastAttempt < RECONNECT_MS) return;
  attempted = true;
  lastAttempt = millis();

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  const char *user = strlen(MQTT_USER) > 0 ? MQTT_USER : nullptr;
  const char *password = user ? MQTT_PASSWORD : nullptr;
  Serial.println("MQTT: connecting ...");
  if (!mqtt.connect(ownId, user, password, availabilityTopic.c_str(), 1, true, "offline")) {
    Serial.printf("MQTT: failed, state %d\n", mqtt.state());
    return;
  }
  Serial.println("MQTT: connected");
  for (size_t i = 0; i < ENTITY_COUNT; i++) {
    if (!publishDiscovery(ENTITIES[i])) Serial.printf("Discovery of %s failed\n", ENTITIES[i].id);
  }
  // After discovery, so that no older configuration is still in effect.
  mqtt.publish(availabilityTopic.c_str(), "online", true);
  mqtt.subscribe((String(MQTT_CONFIG) + "/status").c_str());
  if (isShared()) mqtt.subscribe(sharedTopic.c_str());
  // Take in the retained messages before publishing anything. An "online" that
  // arrives at once is an old one: forget it.
  for (const uint32_t start = millis(); millis() - start < 1000 && mqtt.loop();) delay(10);
  birthSeen = false;
  publishPending();
}

void mqttNewReading() {
  statePending = true;
  repeating = false;
  publishPending();
}

// Disconnect cleanly before an update.
void mqttStop() {
  if (mqtt.connected()) {
    mqtt.publish(availabilityTopic.c_str(), "offline", true);
    mqtt.disconnect();
  }
  attempted = false;
}

const char *mqttStatus() {
  if (strlen(MQTT_HOST) == 0) return "not configured";
  if (mqtt.connected()) return "connected";
  switch (mqtt.state()) {
    case MQTT_CONNECT_BAD_CREDENTIALS:
    case MQTT_CONNECT_UNAUTHORIZED:
      return "login refused";
    default:
      return "not connected";
  }
}

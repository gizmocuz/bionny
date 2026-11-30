// Bionny band poller for the ESP32.
//
// Every few minutes: find the band, connect, read battery, activity, heart rate,
// HRV, stress, oxygen level and sleep, disconnect (so the phone app can use the
// band in between), print the result and publish it with MQTT auto discovery
// (Domoticz, Home Assistant). Blood pressure is measured on request, or every
// BP_MINUTES. Settings:
// secrets.h. Updates over WiFi (OTA). Serial monitor: "p" polls right away,
// "b" also measures the blood pressure. With SHARED_ID several pollers share one
// band.
//
// Arduino IDE: board "ESP32 Dev Module", partition scheme
// "Minimal SPIFFS (1.9MB APP with OTA/128KB SPIFFS)".
// Libraries: NimBLE-Arduino 2.x, PubSubClient, ArduinoJson 7.

#include <ArduinoOTA.h>
#include <WiFi.h>

#include "app.h"
#include "coordination.h"

char ownId[24];
char deviceId[24];
static char hostName[48];
Reading lastReading;
uint32_t lastReadingMs = 0;
bool haveReading = false;
BloodPressure lastBp = {};
const char *bpStatus = nullptr;
bool pollRequested = false;
bool bpRequested = false;

static uint32_t nextPoll = 0;
static uint32_t lastWifiOk = 0;
static uint32_t lastBpAttempt = 0;
static bool bpAttempted = false;
static bool servicesStarted = false;

static bool wifiWanted() { return strlen(WIFI_SSID) > 0; }
static bool otaEnabled() { return strlen(OTA_PASSWORD) > 0; }

// Runs once, as soon as WiFi is up for the first time.
static void startServices() {
  servicesStarted = true;
  configTzTime(TIMEZONE, "pool.ntp.org");
  if (otaEnabled()) {
    ArduinoOTA.setHostname(hostName);
    ArduinoOTA.setPassword(OTA_PASSWORD);
    ArduinoOTA.onStart([]() {
      Serial.println("OTA: receiving new firmware");
      mqttStop();
    });
    ArduinoOTA.onEnd([]() { Serial.println("OTA: done, restarting"); });
    ArduinoOTA.onError([](ota_error_t error) { Serial.printf("OTA: error %u\n", error); });
    ArduinoOTA.begin();
  } else {
    Serial.println("No OTA_PASSWORD: updates over WiFi are off");
  }
  webBegin();
  Serial.printf("Web page: http://%s.local/ or http://%s/\n", hostName,
                WiFi.localIP().toString().c_str());
}

static void wifiLoop() {
  if (WiFi.status() == WL_CONNECTED) {
    lastWifiOk = millis();
    if (!servicesStarted) {
      Serial.printf("WiFi connected, IP %s\n", WiFi.localIP().toString().c_str());
      startServices();
    }
  } else if (millis() - lastWifiOk > 60000) {
    lastWifiOk = millis();
    Serial.println("WiFi not connected, retrying");
    WiFi.reconnect();
  }
}

// Take a last reading shortly before midnight, and none around midnight.
static uint32_t scheduleWait(uint32_t wait) {
  struct tm now;
  if (!localTimeOf(time(nullptr), now)) return wait;
  const uint32_t at = secondsOfDay(now);
  if (at < FINAL_POLL_AT && at + wait > FINAL_POLL_AT) return FINAL_POLL_AT - at;
  const uint32_t next = (at + wait) % 86400;
  if (next >= QUIET_FROM) return wait + (86400 - next) + QUIET_UNTIL;
  if (next < QUIET_UNTIL) return wait + (QUIET_UNTIL - next);
  return wait;
}

static bool bpDue() {
  if (bpRequested) return true;
  if (BP_MINUTES <= 0 || mqttBpRecent()) return false;
  return !bpAttempted || millis() - lastBpAttempt >= BP_MINUTES * 60000UL;
}

static void scheduleNext(uint32_t wait) {
  wait = scheduleWait(wait);
  Serial.printf("Next poll in %lu s\n", (unsigned long)wait);
  nextPoll = millis() + wait * 1000UL;
}

// Right after a start, a shared poller first waits for the time: without it, it
// cannot tell what the others have just done.
static bool awaitingClock() {
  struct tm now;
  return strlen(SHARED_ID) > 0 && wifiWanted() && millis() < 30000 &&
         !localTimeOf(time(nullptr), now);
}

// forced: asked for on the web page or serial port.
static void poll(bool forced) {
  if (!forced) {
    const uint32_t hold = mqttHoldOff();
    if (hold > 0) {
      Serial.println("Another poller has the band covered");
      scheduleNext(hold);
      return;
    }
  }
  Reading reading = {};
  uint32_t wait = RETRY_SECONDS;
  const bool measure = bpDue();
  bpRequested = false;
  const time_t started = time(nullptr);
  const BandResult result = bandPoll(reading, measure, forced);
  if (result == BAND_LEFT_TO_OTHER) {
    wait = Coordination::BUSY_RETRY;
  } else if (result == BAND_READ) {
    mqttBandDone(true, measure);
    // The start counts: a reading that ran past midnight belongs to the old day
    // and is not published. readAt stays 0 until NTP has answered.
    const time_t now = time(nullptr);
    struct tm unused;
    if (localTimeOf(started, unused)) reading.readAt = started;
    else reading.readAt = localTimeOf(now, unused) ? now : 0;
    if (measure) {
      bpAttempted = true;
      lastBpAttempt = millis();
      if (reading.systolic != 0) {
        lastBp = {reading.systolic, reading.diastolic, reading.readAt};
        bpStatus = nullptr;
      } else {
        bpStatus = "last measurement failed: is the band worn?";
      }
    }
    lastReading = reading;
    lastReadingMs = millis();
    haveReading = true;
    JsonDocument doc;
    readingToJson(reading, doc);
    serializeJson(doc, Serial);
    Serial.println();
    mqttNewReading();
    wait = POLL_SECONDS;
  } else if (measure) {
    bpStatus = "not measured: the band was not reachable";
  }
  scheduleNext(wait);
}

void setup() {
  Serial.begin(115200);
  delay(500);

  uint64_t mac = ESP.getEfuseMac();  // byte 0 of the MAC is the lowest byte
  const uint8_t *m = reinterpret_cast<const uint8_t *>(&mac);
  snprintf(ownId, sizeof(ownId), "BIONNY-%02X%02X%02X%02X%02X%02X", m[0], m[1], m[2], m[3], m[4],
           m[5]);
  const bool shared = strlen(SHARED_ID) > 0;
  snprintf(deviceId, sizeof(deviceId), "%s", shared ? SHARED_ID : ownId);
  // Pollers sharing one secrets.h still need different network names.
  if (shared && strcasecmp(ownId, deviceId) != 0) {
    snprintf(hostName, sizeof(hostName), "%s-%02x%02x", DEVICE_HOSTNAME, m[4], m[5]);
  } else {
    snprintf(hostName, sizeof(hostName), "%s", DEVICE_HOSTNAME);
  }
  Serial.printf("\nBionny poller %s, %s%s%s\n", APP_VERSION, ownId, shared ? ", shared as " : "",
                shared ? deviceId : "");

  mqttBegin();

  if (wifiWanted()) {
    WiFi.setHostname(hostName);
    WiFi.mode(WIFI_STA);  // keep modem sleep on: WiFi and Bluetooth share the radio
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    // Give WiFi a head start so the first reading can be published.
    const uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) delay(100);
    lastWifiOk = millis();
  } else {
    Serial.println("No WiFi configured, printing to serial only");
  }

  bandBegin();
  nextPoll = millis();
}

void loop() {
  if (wifiWanted()) {
    wifiLoop();
    if (servicesStarted) {
      if (otaEnabled()) ArduinoOTA.handle();
      webLoop();
    }
    mqttLoop();
  }

  while (Serial.available() > 0) {
    const int key = Serial.read();
    if (key == 'p' || key == 'b') pollRequested = true;
    if (key == 'b') bpRequested = true;
  }

  if (pollRequested || ((int32_t)(millis() - nextPoll) >= 0 && !awaitingClock())) {
    const bool forced = pollRequested;
    pollRequested = false;
    poll(forced);
  }
  delay(10);
}

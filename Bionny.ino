// Bionny band poller for the ESP32.
//
// Reads a Bionny band over Bluetooth (battery, activity, heart rate, HRV, stress,
// oxygen level, sleep, and blood pressure on request or on a schedule) and
// publishes it with MQTT auto discovery (Domoticz, Home Assistant). The band is
// left free in between, so the phone app can use it.
//
// One ESP32 is the master; it publishes. More can join as slaves to cover more of
// the house: the master decides which one reads the band. All settings are entered
// on a poller's web page; a new poller opens a setup network for that. Updates
// over WiFi (OTA). Serial monitor: "p" reads right away, "b" also measures the
// blood pressure.
//
// Arduino IDE: board "ESP32 Dev Module", partition scheme
// "Minimal SPIFFS (1.9MB APP with OTA/128KB SPIFFS)".
// Libraries: NimBLE-Arduino 2.x, PubSubClient, ArduinoJson 7.

#include "app.h"

char ownId[24];
char deviceId[24];
Reading lastReading;
uint32_t lastReadingMs = 0;
bool haveReading = false;
char lastReader[32] = "";
BloodPressure lastBp = {};
const char *bpStatus = nullptr;

void setup() {
  Serial.begin(115200);
  delay(500);

  uint64_t mac = ESP.getEfuseMac();  // byte 0 of the MAC is the lowest byte
  const uint8_t *m = reinterpret_cast<const uint8_t *>(&mac);
  snprintf(ownId, sizeof(ownId), "BIONNY-%02X%02X%02X%02X%02X%02X", m[0], m[1], m[2], m[3], m[4],
           m[5]);
  settingsLoad();
  strlcpy(deviceId, settings.deviceId[0] != '\0' ? settings.deviceId : ownId, sizeof(deviceId));
  Serial.printf("\nBionny poller %s, %s, %s\n", APP_VERSION, ownId,
                settings.slave ? "slave" : "master");

  mqttBegin();
  netBegin();
  webBegin();
  if (settingsComplete(settings)) {
    bleBegin();
    if (!settings.slave) masterBegin();
  }
}

void loop() {
  netLoop();
  webLoop();

  while (Serial.available() > 0) {
    const int key = Serial.read();
    if ((key == 'p' || key == 'b') && netUp()) pollerRequest(key == 'b');
  }

  if (settingsComplete(settings) && !webRestarting()) {
    if (settings.slave) {
      slaveLoop();
    } else {
      mqttLoop();
      masterLoop();
    }
  }
  delay(10);
}

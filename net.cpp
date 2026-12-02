// WiFi, the setup network and updates over WiFi.
//
// Without settings the poller opens an open setup network. With settings it joins
// the saved network; if that stays away for a minute it also opens the setup
// network, protected with the device password, and keeps trying.
#include <ArduinoOTA.h>
#include <DNSServer.h>
#include <Ticker.h>
#include <WiFi.h>

#include "app.h"

static const uint32_t PORTAL_AFTER_MS = 60000;    // without WiFi
static const uint32_t RETRY_MS = 30000;           // try the saved network again
static const uint32_t PORTAL_IN_USE_MS = 60000;   // after the last page request
static const uint32_t PORTAL_RESTART_MS = 12UL * 60 * 60 * 1000;
static const uint32_t RESET_HOLD_MS = 5000;
static const uint32_t BUTTON_SAMPLE_MS = 100;
// For a measurement to end before an update; the uploader waits 10 s for us.
static const uint32_t ABORT_MS = 6000;

static DNSServer dns;
static Ticker button;
static volatile uint32_t buttonSamples = 0;  // BOOT seen pressed so often in a row
static bool configured = false;
static bool portalOpen = false;
static bool portalFailed = false;
static uint32_t portalFailedAt = 0;
static uint32_t portalSince = 0;
static bool portalUsed = false;
static uint32_t portalUsedAt = 0;
static uint32_t lastWifiOk = 0;
static uint32_t lastRetry = 0;
static bool wasUp = false;
static bool servicesStarted = false;

bool netUp() { return configured && WiFi.status() == WL_CONNECTED; }
bool netPortalOpen() { return portalOpen; }
void netPortalUsed() {
  portalUsed = true;
  portalUsedAt = millis();
}

static void openPortal() {
  char name[32];
  snprintf(name, sizeof(name), "Bionny-setup-%s", ownId + strlen(ownId) - 4);
  // Joining the saved network moves the radio about, so only on our own timing.
  if (configured) WiFi.setAutoReconnect(false);
  WiFi.mode(configured ? WIFI_AP_STA : WIFI_AP);
  if (!WiFi.softAP(name, configured ? settings.password : nullptr)) {
    Serial.println("Could not open the setup network, trying again later");
    if (configured) {
      WiFi.mode(WIFI_STA);
      WiFi.setAutoReconnect(true);
    }
    portalFailed = true;
    portalFailedAt = millis();
    return;
  }
  dns.start(53, "*", WiFi.softAPIP());  // any name leads to the settings page
  portalFailed = false;
  portalOpen = true;
  portalUsed = false;
  portalSince = millis();
  lastRetry = millis();
  Serial.printf("Setup network %s open, page http://%s/\n", name,
                WiFi.softAPIP().toString().c_str());
}

static void closePortal() {
  dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  portalOpen = false;
  Serial.println("Setup network closed");
}

// Before a restart or update: the band's sensor must not be left on.
static void endMeasurement() {
  bandAbort();
  const uint32_t start = millis();
  while (bleBusy() && millis() - start < ABORT_MS) delay(50);
}

// Runs once, the first time the saved network is joined.
static void startServices() {
  servicesStarted = true;
  // A slave gets the time and time zone from the master.
  if (!settings.slave) configTzTime(settings.timezone, "pool.ntp.org");
  ArduinoOTA.setHostname(settings.name);  // also makes <name>.local known
  ArduinoOTA.setPassword(settings.password);
  ArduinoOTA.onStart([]() {
    Serial.println("OTA: receiving new firmware");
    endMeasurement();
    mqttStop();
  });
  ArduinoOTA.onEnd([]() { Serial.println("OTA: done, restarting"); });
  ArduinoOTA.onError([](ota_error_t error) { Serial.printf("OTA: error %u\n", error); });
  ArduinoOTA.begin();
  Serial.printf("Web page: http://%s.local/ or http://%s/\n", settings.name,
                WiFi.localIP().toString().c_str());
}

// Sampled by a timer: the main loop may be waiting for the network.
static void sampleButton() {
  if (digitalRead(BOOT_PIN) == LOW) buttonSamples = buttonSamples + 1;
  else buttonSamples = 0;
}

// Holding BOOT clears the settings.
static void checkBootButton() {
  if (buttonSamples < RESET_HOLD_MS / BUTTON_SAMPLE_MS) return;
  Serial.println("BOOT held: settings cleared, restarting");
  endMeasurement();
  settingsClear();
  delay(500);
  ESP.restart();
}

void netBegin() {
  pinMode(BOOT_PIN, INPUT_PULLUP);
  button.attach_ms(BUTTON_SAMPLE_MS, sampleButton);
  configured = settingsComplete(settings);
  WiFi.persistent(false);  // the settings are the only place for the password
  WiFi.setHostname(settings.name);
  if (!configured) {
    openPortal();
    return;
  }
  WiFi.mode(WIFI_STA);  // keep modem sleep on: WiFi and Bluetooth share the radio
  WiFi.begin(settings.wifiSsid, settings.wifiPassword);
  // Give WiFi a head start so the first reading can be published.
  const uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) delay(100);
  lastWifiOk = millis();
  lastRetry = millis();
}

void netLoop() {
  checkBootButton();
  if (portalOpen) dns.processNextRequest();
  const bool mayOpen = !portalOpen && (!portalFailed || millis() - portalFailedAt >= RETRY_MS);
  if (!configured) {
    if (mayOpen) openPortal();
    return;
  }

  if (netUp()) {
    lastWifiOk = millis();
    lastRetry = millis();  // leave short dropouts to the automatic reconnect
    if (!wasUp) {
      Serial.printf("WiFi connected, IP %s\n", WiFi.localIP().toString().c_str());
      wasUp = true;
    }
    if (portalOpen) closePortal();
    if (!servicesStarted) startServices();
    ArduinoOTA.handle();
    return;
  }

  wasUp = false;
  const bool inUse = portalOpen && portalUsed && millis() - portalUsedAt < PORTAL_IN_USE_MS;
  if (mayOpen && millis() - lastWifiOk >= PORTAL_AFTER_MS) openPortal();
  if (portalOpen && !inUse && millis() - portalSince >= PORTAL_RESTART_MS) {
    Serial.println("Setup network open for 12 hours, restarting");
    ESP.restart();
  }
  if (!inUse && millis() - lastRetry >= RETRY_MS) {
    lastRetry = millis();
    Serial.println("WiFi not connected, retrying");
    WiFi.disconnect();
    WiFi.begin(settings.wifiSsid, settings.wifiPassword);
  }
}

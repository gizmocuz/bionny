// The settings entered on the web page, and the rules for them. Plain C++
// without Arduino code, so the rules can be tested on a computer. settings.cpp
// keeps them in flash.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct Settings {
  // every poller
  bool slave;  // false: master
  char name[32];
  char password[64];  // settings page, setup network, uploads and other pollers
  char wifiSsid[33];
  char wifiPassword[65];
  // slave
  char masterHost[64];
  // master
  char bandAddress[18];
  uint32_t pollMinutes;
  uint32_t bpMinutes;
  uint32_t birthYear;
  char timezone[48];
  char deviceId[24];  // "" = the ID of this ESP32
  char mqttHost[64];
  uint32_t mqttPort;
  char mqttUser[64];
  char mqttPassword[64];
  char mqttPrefix[48];
  char mqttTopic[64];
};

static const char *const DEFAULT_NAME = "bionny-poller";

enum FieldKind { FIELD_ROLE, FIELD_TEXT, FIELD_SECRET, FIELD_NUMBER };
enum FieldGroup { GROUP_POLLER, GROUP_WIFI, GROUP_SLAVE, GROUP_BAND, GROUP_MQTT };

struct Field {
  const char *key;
  const char *label;
  const char *hint;  // may be nullptr
  FieldKind kind;
  FieldGroup group;
  size_t offset;
  size_t size;         // of the text, including its end
  uint32_t low, high;  // numbers
};

#define BIONNY_TEXT(group, kind, key, member, label, hint) \
  {key, label, hint, kind, group, offsetof(Settings, member), sizeof(Settings::member), 0, 0}
#define BIONNY_NUMBER(group, key, member, label, hint, low, high) \
  {key, label, hint, FIELD_NUMBER, group, offsetof(Settings, member), 0, low, high}

static const Field FIELDS[] = {
    {"role", "Role", "One master publishes to MQTT; slaves read for it", FIELD_ROLE, GROUP_POLLER,
     offsetof(Settings, slave), 0, 0, 0},
    BIONNY_TEXT(GROUP_POLLER, FIELD_TEXT, "name", name, "Name",
                "Web address: http://<name>.local/"),
    BIONNY_TEXT(GROUP_POLLER, FIELD_SECRET, "password", password, "Device password",
                "8 to 63 characters; the same on all pollers"),
    BIONNY_TEXT(GROUP_WIFI, FIELD_TEXT, "wifi_ssid", wifiSsid, "Network name", "2.4 GHz only"),
    BIONNY_TEXT(GROUP_WIFI, FIELD_SECRET, "wifi_password", wifiPassword, "WiFi password", nullptr),
    BIONNY_TEXT(GROUP_SLAVE, FIELD_TEXT, "master", masterHost, "Master address",
                "Its name followed by .local, or its IP address"),
    BIONNY_TEXT(GROUP_BAND, FIELD_TEXT, "band", bandAddress, "Band address",
                "Empty: the first device named Bionny..."),
    BIONNY_NUMBER(GROUP_BAND, "poll_minutes", pollMinutes, "Minutes between readings", nullptr, 5,
                  1440),
    BIONNY_NUMBER(GROUP_BAND, "bp_minutes", bpMinutes, "Minutes between blood pressure",
                  "0: only when asked", 0, 1440),
    BIONNY_NUMBER(GROUP_BAND, "birth_year", birthYear, "Year of birth",
                  "For the cardio fitness estimate; 0: none", 0, 2100),
    BIONNY_TEXT(GROUP_BAND, FIELD_TEXT, "timezone", timezone, "Time zone", "POSIX TZ notation"),
    BIONNY_TEXT(GROUP_BAND, FIELD_TEXT, "device_id", deviceId, "Device ID",
                "Empty: this ESP32's own. Keep it to keep your sensors"),
    BIONNY_TEXT(GROUP_MQTT, FIELD_TEXT, "mqtt_host", mqttHost, "Broker", "Empty: do not publish"),
    BIONNY_NUMBER(GROUP_MQTT, "mqtt_port", mqttPort, "Port", nullptr, 1, 65535),
    BIONNY_TEXT(GROUP_MQTT, FIELD_TEXT, "mqtt_user", mqttUser, "User", nullptr),
    BIONNY_TEXT(GROUP_MQTT, FIELD_SECRET, "mqtt_password", mqttPassword, "MQTT password",
                "Enter it again after changing the broker or user"),
    BIONNY_TEXT(GROUP_MQTT, FIELD_TEXT, "mqtt_prefix", mqttPrefix, "Discovery prefix", nullptr),
    BIONNY_TEXT(GROUP_MQTT, FIELD_TEXT, "mqtt_topic", mqttTopic, "State topic", nullptr),
};
static const size_t FIELD_COUNT = sizeof(FIELDS) / sizeof(FIELDS[0]);

inline char *fieldText(Settings &s, const Field &f) {
  return reinterpret_cast<char *>(&s) + f.offset;
}
inline const char *fieldText(const Settings &s, const Field &f) {
  return reinterpret_cast<const char *>(&s) + f.offset;
}
inline uint32_t &fieldNumber(Settings &s, const Field &f) {
  return *reinterpret_cast<uint32_t *>(fieldText(s, f));
}
inline uint32_t fieldNumber(const Settings &s, const Field &f) {
  return *reinterpret_cast<const uint32_t *>(fieldText(s, f));
}

inline void settingsDefaults(Settings &s) {
  memset(&s, 0, sizeof(s));
  strcpy(s.name, DEFAULT_NAME);
  strcpy(s.masterHost, "bionny-poller.local");
  s.pollMinutes = 15;
  strcpy(s.timezone, "CET-1CEST,M3.5.0,M10.5.0/3");
  s.mqttPort = 1883;
  strcpy(s.mqttPrefix, "homeassistant");
  strcpy(s.mqttTopic, "bionny/state");
}

// Whether the poller has what it needs to join the network.
inline bool settingsComplete(const Settings &s) {
  return strlen(s.password) >= 8 && s.wifiSsid[0] != '\0';
}

namespace settings_rules {

// Only these characters, besides letters and digits.
inline bool plain(const char *text, const char *extra) {
  for (; *text != '\0'; text++) {
    const char c = *text;
    const bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    if (!alnum && strchr(extra, c) == nullptr) return false;
  }
  return true;
}

inline bool printable(const char *text) {
  for (; *text != '\0'; text++) {
    if (static_cast<unsigned char>(*text) < 32 || *text == 127) return false;
  }
  return true;
}

inline bool topic(const char *text) {
  return text[0] != '\0' && printable(text) && strpbrk(text, "+# ") == nullptr;
}

inline bool address(const char *text) {
  if (strlen(text) != 17) return false;
  for (int i = 0; i < 17; i++) {
    const char c = text[i];
    const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    if (i % 3 == 2 ? c != ':' : !hex) return false;
  }
  return true;
}

}  // namespace settings_rules

// What is wrong with the settings, or nullptr.
inline const char *settingsError(const Settings &s) {
  using namespace settings_rules;
  const size_t name = strlen(s.name);
  if (name == 0 || !plain(s.name, "-") || s.name[0] == '-' || s.name[name - 1] == '-') {
    return "Name: use letters, digits and dashes";
  }
  if (strlen(s.password) < 8 || !printable(s.password)) return "Device password: 8 to 63 characters";
  if (s.wifiSsid[0] == '\0') return "Network name: required";
  if (s.wifiPassword[0] != '\0' && strlen(s.wifiPassword) < 8) {
    return "WiFi password: at least 8 characters, or empty for an open network";
  }
  if (s.slave) {
    if (s.masterHost[0] == '\0' || !plain(s.masterHost, "-.")) return "Master address: not valid";
    return nullptr;
  }
  if (s.bandAddress[0] != '\0' && !address(s.bandAddress)) {
    return "Band address: as AA:BB:CC:DD:EE:FF, or empty";
  }
  if (s.birthYear != 0 && s.birthYear < 1900) return "Year of birth: not valid";
  if (s.timezone[0] == '\0' || !printable(s.timezone)) return "Time zone: required";
  if (!plain(s.deviceId, "-_")) return "Device ID: use letters, digits, - and _";
  if (!plain(s.mqttHost, "-.:_")) return "Broker: a name or IP address";
  if (!topic(s.mqttPrefix)) return "Discovery prefix: no spaces, + or #";
  if (!topic(s.mqttTopic)) return "State topic: no spaces, + or #";
  return nullptr;
}

// The second entry of the device password in the form.
static const char *const PASSWORD_AGAIN = "password_again";

// Takes over a submitted form. lookup(key) gives the value of a field or nullptr.
// An empty password field keeps the old password; a new device password has to be
// entered twice if the form has the second field. suffix tells slaves with the
// default name apart. Returns what is wrong, or nullptr; s is only changed when
// all is well.
template <class Lookup>
const char *settingsApply(Settings &s, Lookup lookup, const char *suffix) {
  Settings next = s;
  bool entered[FIELD_COUNT] = {};
  for (size_t i = 0; i < FIELD_COUNT; i++) {
    const Field &f = FIELDS[i];
    const char *value = lookup(f.key);
    if (value == nullptr) continue;
    if (f.kind == FIELD_ROLE) {
      next.slave = strcmp(value, "slave") == 0;
    } else if (f.kind == FIELD_NUMBER) {
      char *end = nullptr;
      const unsigned long number = strtoul(value, &end, 10);
      if (value[0] < '0' || value[0] > '9' || *end != '\0' || number < f.low || number > f.high) {
        return f.label;
      }
      fieldNumber(next, f) = number;
    } else {
      if (f.kind == FIELD_SECRET && value[0] == '\0') continue;
      if (strlen(value) >= f.size) return f.label;
      memset(fieldText(next, f), 0, f.size);
      strcpy(fieldText(next, f), value);
      entered[i] = true;
    }
  }
  auto wasEntered = [&entered](const char *key) {
    for (size_t i = 0; i < FIELD_COUNT; i++) {
      if (strcmp(FIELDS[i].key, key) == 0) return entered[i];
    }
    return false;
  };
  if (wasEntered("password")) {
    const char *again = lookup(PASSWORD_AGAIN);
    // lookup may reuse its buffer: compare with the copy already taken.
    if (again != nullptr && strcmp(again, next.password) != 0) {
      return "Device password: the two entries differ";
    }
  }
  // Another network, broker or user: the old password does not belong to it, and
  // must not be sent there.
  if (strcmp(next.wifiSsid, s.wifiSsid) != 0 && !wasEntered("wifi_password")) {
    next.wifiPassword[0] = '\0';
  }
  const bool otherLogin = strcmp(next.mqttHost, s.mqttHost) != 0 || next.mqttPort != s.mqttPort ||
                          strcmp(next.mqttUser, s.mqttUser) != 0;
  if (next.mqttUser[0] == '\0' || (otherLogin && !wasEntered("mqtt_password"))) {
    next.mqttPassword[0] = '\0';
  }
  if (next.slave && strcmp(next.name, DEFAULT_NAME) == 0 &&
      strlen(DEFAULT_NAME) + 1 + strlen(suffix) < sizeof(next.name)) {
    strcat(next.name, "-");
    strcat(next.name, suffix);
  }
  for (char *c = next.name; *c != '\0'; c++) {
    if (*c >= 'A' && *c <= 'Z') *c += 'a' - 'A';
  }
  const char *error = settingsError(next);
  if (error == nullptr) s = next;
  return error;
}

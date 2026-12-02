// Types and functions shared between the source files.
#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

#include "config.h"
#include "reading.h"
#include "scheduler.h"
#include "settings.h"

struct BloodPressure {
  uint8_t systolic, diastolic;
  time_t at;
};

// One value: how it is published and shown. unit / deviceClass / category / icon
// may be nullptr.
struct Entity {
  const char *component;
  const char *id;  // object id; also decides how Domoticz treats it
  const char *name;
  const char *key;  // field in the state JSON
  const char *unit;
  const char *deviceClass;
  const char *category;
  const char *icon;
};

extern const Entity ENTITIES[];
extern const size_t ENTITY_COUNT;

// Work for the Bluetooth task, and what it brings back.
struct BandJob {
  TaskKind kind;
  uint32_t id;
  bool bp;
  char band[18];  // the band's address, "" = by name
};

struct BandOutcome {
  BandJob job;
  bool ok;             // the band was heard (scan) or read
  uint32_t startedMs;
  time_t startedAt;    // as the clock was then
  Reading reading;     // a scan only fills in rssi
};

// False while the clock has not been set.
inline bool localTimeOf(time_t when, struct tm &out) {
  if (when < 1700000000) return false;
  localtime_r(&when, &out);
  return true;
}

inline uint32_t secondsOfDay(const struct tm &t) {
  return t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec;
}

// Categories of the European hypertension guideline (ESH 2018), plus "Low".
inline const char *bpCategory(uint8_t systolic, uint8_t diastolic) {
  if (systolic >= 180 || diastolic >= 110) return "Very high";
  if (systolic >= 140 || diastolic >= 90) return "High";
  if (systolic >= 130 || diastolic >= 85) return "High normal";
  if (systolic < 90 || diastolic < 60) return "Low";
  if (systolic >= 120 || diastolic >= 80) return "Normal";
  return "Optimal";
}

// Age as hh:mm:ss.
inline String ageText(unsigned long seconds) {
  char text[16];
  snprintf(text, sizeof(text), "%02lu:%02lu:%02lu", seconds / 3600, seconds / 60 % 60, seconds % 60);
  return text;
}

extern char ownId[24];     // BIONNY-<MAC> of this ESP32
extern char deviceId[24];  // the ID published
extern Reading lastReading;
extern uint32_t lastReadingMs;
extern bool haveReading;
extern char lastReader[32];  // name of the poller that read it
extern BloodPressure lastBp;  // systolic 0 = none yet
extern const char *bpStatus;  // outcome of the last blood pressure request

// settings.cpp
extern Settings settings;
void settingsLoad();
bool settingsStore(const Settings &s);
void settingsClear();

// net.cpp
void netBegin();
void netLoop();
bool netUp();          // on the saved network
bool netPortalOpen();  // the setup network is open
void netPortalUsed();  // someone is on the settings page

// band.cpp, only to be called by the Bluetooth task (bandBegin: before it runs)
void bandBegin();
bool bandScan(const char *address, int &rssi);  // listens only
bool bandRead(const char *address, Reading &reading, bool measureBp);
void bandAbort();  // from any task: end a measurement early

// ble_task.cpp
void bleBegin();
bool bleBusy();
bool bleStart(const BandJob &job);  // false while busy
bool bleResult(BandOutcome &outcome);

// master.cpp
void masterBegin();
void masterLoop();
void masterRequest(bool bp);
int masterAnswer(const String &body, const String &signature, String &answer,
                 String &answerSignature);
const Node *masterNode(int index);  // nullptr: no poller in that place
bool masterIsReader(int index);
bool masterOnline(int index);
bool masterReading();
uint32_t masterSecondsToNext();

// slave.cpp
void slaveLoop();
void slaveRequest(bool bp);
bool slaveConnected();  // the master answered recently
String slaveStatus();   // of the connection to the master

// A button: read the band now, with or without blood pressure.
inline void pollerRequest(bool bp) {
  if (settings.slave) slaveRequest(bp);
  else masterRequest(bp);
}

// mqtt_ad.cpp
void mqttBegin();
void mqttLoop();
void mqttNewReading();
void mqttStop();
const char *mqttStatus();
void readingToJson(const Reading &reading, JsonDocument &doc);
void bloodPressureToJson(uint8_t systolic, uint8_t diastolic, JsonDocument &doc);

// web.cpp
void webBegin();
void webLoop();
bool webRestarting();  // new settings were saved: start nothing new

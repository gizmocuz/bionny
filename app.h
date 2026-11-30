// Types and functions shared between the source files.
#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

#include "config.h"

// A value of 0 means "not available" for everything below the first block.
struct Reading {
  String address;
  String firmware;
  int rssi;
  uint8_t battery;
  bool charging;
  uint32_t steps;
  uint32_t runningSteps;
  uint32_t calories;  // raw value from the band
  uint32_t distance;  // metres
  uint32_t activeMinutes;
  time_t readAt;  // 0 while the clock is not set

  uint8_t heartRate;  // latest, bpm
  uint8_t restingHr;  // estimate from today's lowest samples
  uint8_t hrv;        // latest, ms
  uint8_t hrvAverage;
  uint8_t stress;  // latest score
  uint8_t oxygen;  // latest, %

  bool hasSleep;  // last night
  uint16_t sleepDeep, sleepLight, sleepRem, sleepAwake;  // minutes
  uint16_t sleepStart, sleepEnd;                         // minutes after midnight

  // Only set by a reading that measured the blood pressure.
  uint8_t systolic, diastolic;
};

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

// The band's totals restart at midnight, while Domoticz keeps logging the last
// value it got. So, in seconds of the local day:
static const uint32_t FINAL_POLL_AT = 23 * 3600 + 48 * 60;  // last reading of the day
static const uint32_t QUIET_FROM = 23 * 3600 + 54 * 60;     // no day values published
static const uint32_t RESET_AT = 23 * 3600 + 57 * 60;       // totals published as 0
static const uint32_t QUIET_UNTIL = 5 * 60;                 // no polling just after midnight

// False while the clock has not been set by NTP.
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

enum BandResult {
  BAND_READ,
  BAND_FAILED,         // not found, or the reading did not work
  BAND_LEFT_TO_OTHER,  // another poller reads it
};

extern char ownId[24];     // BIONNY-<MAC> of this ESP32
extern char deviceId[24];  // the ID published: ownId, or SHARED_ID
extern Reading lastReading;
extern uint32_t lastReadingMs;
extern bool haveReading;
extern BloodPressure lastBp;  // systolic 0 = none yet
extern const char *bpStatus;  // outcome of the last blood pressure request
extern bool pollRequested;
extern bool bpRequested;

// band.cpp
void bandBegin();
// forced: asked for on this poller, so it does not give way to others.
BandResult bandPoll(Reading &reading, bool measureBp, bool forced);

// mqtt_ad.cpp
void mqttBegin();
void mqttLoop();
void mqttNewReading();
void mqttStop();
const char *mqttStatus();
void readingToJson(const Reading &reading, JsonDocument &doc);
void bloodPressureToJson(uint8_t systolic, uint8_t diastolic, JsonDocument &doc);
// Sharing the band with other pollers; without SHARED_ID these do nothing.
uint32_t mqttHoldOff();  // seconds to leave the band alone, 0 = go ahead
bool mqttBpRecent();     // another measurement is not yet due
bool mqttClaimBand(int rssi, bool forced);  // false = another poller takes it
void mqttBandDone(bool read, bool measured);
String mqttSharedNote();  // for the web page

// web.cpp
void webBegin();
void webLoop();

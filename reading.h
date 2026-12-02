// What one reading of the band holds, and how a slave sends it to the master.
// No Arduino code, so it can be tested on a computer.
#pragma once

#include <ArduinoJson.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

// A value of 0 means "not available" for everything below the first block.
// Plain data: it can be copied between tasks.
struct Reading {
  char address[18];
  char firmware[41];
  int rssi;
  uint8_t battery;
  bool charging;
  uint32_t steps;
  uint32_t runningSteps;
  uint32_t calories;  // raw value from the band
  uint32_t distance;  // metres
  uint32_t activeMinutes;
  time_t readAt;  // 0 while the clock is not set; filled in by the master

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

// Everything but readAt, with the name used in the message.
#define BIONNY_READING_VALUES(X)                                                        \
  X(rssi, "rssi") X(battery, "battery") X(charging, "charging") X(steps, "steps")       \
  X(runningSteps, "running") X(calories, "calories") X(distance, "distance")            \
  X(activeMinutes, "active") X(heartRate, "hr") X(restingHr, "rhr") X(hrv, "hrv")       \
  X(hrvAverage, "hrv_avg") X(stress, "stress") X(oxygen, "oxygen")                      \
  X(hasSleep, "sleep") X(sleepDeep, "deep") X(sleepLight, "light") X(sleepRem, "rem")   \
  X(sleepAwake, "awake") X(sleepStart, "start") X(sleepEnd, "end") X(systolic, "sys")   \
  X(diastolic, "dia")

inline void readingToMessage(const Reading &r, JsonObject to) {
#define BIONNY_PUT(member, name) to[name] = r.member;
  BIONNY_READING_VALUES(BIONNY_PUT)
#undef BIONNY_PUT
  to["address"] = r.address;
  to["firmware"] = r.firmware;
}

// Values that are missing or do not fit their field become 0.
inline void readingFromMessage(JsonObjectConst from, Reading &r) {
  r = Reading{};
#define BIONNY_GET(member, name) r.member = from[name].as<decltype(r.member)>();
  BIONNY_READING_VALUES(BIONNY_GET)
#undef BIONNY_GET
  strncpy(r.address, from["address"] | "", sizeof(r.address) - 1);
  strncpy(r.firmware, from["firmware"] | "", sizeof(r.firmware) - 1);
}

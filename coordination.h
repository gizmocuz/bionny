// Several pollers for one band: what a poller knows about the others, from their
// messages on <topic>/shared, and when it should leave the band alone. Plain C++
// without Arduino code, so it can be tested on a computer.
#pragma once

#include <stdint.h>
#include <string.h>
#include <time.h>

struct Coordination {
  static const uint32_t BUSY_SECONDS = 120;  // longest one poller holds the band
  static const uint32_t BUSY_RETRY = 30;     // look again after this long
  static const uint32_t EARLY_SECONDS = 60;  // "about due" counts as due
  static const uint32_t CLOCK_SLACK = 120;   // later than this is a wrong clock

  char busyBy[24] = "";
  time_t busyAt = 0;  // another poller started reading then, 0 = free
  char readBy[24] = "";
  time_t readAt = 0;  // newest reading of another poller
  time_t bpAt = 0;    // newest blood pressure attempt of any poller

  // A message of poller "by"; "own" is this poller, "now" 0 if the clock is not
  // set. busy / read / bp are 0 when the message does not tell.
  void receive(const char *own, const char *by, time_t busy, time_t read, time_t bp, time_t now) {
    if (now != 0) checkClock(now);
    const time_t latest = now == 0 ? 0 : now + (time_t)CLOCK_SLACK;
    auto plausible = [latest](time_t when) { return when != 0 && (latest == 0 || when <= latest); };
    if (plausible(bp) && bp > bpAt) bpAt = bp;
    if (strcmp(own, by) == 0) return;
    if (plausible(read) && read > readAt) {
      readAt = read;
      copy(readBy, by);
    }
    if (plausible(busy)) {
      busyAt = busy;
      copy(busyBy, by);
    } else if (strncmp(busyBy, by, sizeof(busyBy) - 1) == 0) {
      busyAt = 0;
    }
  }

  // Drop times that turn out to lie ahead: they can get in while the clock is
  // not set, and would otherwise stay.
  void checkClock(time_t now) {
    const time_t latest = now + (time_t)CLOCK_SLACK;
    if (busyAt > latest) busyAt = 0;
    if (readAt > latest) readAt = 0;
    if (bpAt > latest) bpAt = 0;
  }

  // Seconds to leave the band alone, 0 = go ahead.
  uint32_t holdOff(time_t now, uint32_t secondsOfDay, uint32_t pollSeconds,
                   uint32_t finalPollAt) const {
    if (busyAt != 0 && now - busyAt < (time_t)BUSY_SECONDS) return BUSY_RETRY;
    if (readAt == 0) return 0;
    const long age = now > readAt ? (long)(now - readAt) : 0;
    if (age + (long)early(pollSeconds) >= (long)pollSeconds) return 0;
    // The last reading of the day is taken even soon after another one.
    const long last = (long)finalPollAt - 30;  // allow for clock corrections
    if ((long)secondsOfDay >= last && (long)secondsOfDay - age < last) return 0;
    return pollSeconds - age;
  }

  // Whether some poller measured the blood pressure less than an interval ago.
  bool bpRecent(time_t now, uint32_t intervalSeconds) const {
    return bpAt != 0 && now - bpAt + (time_t)early(intervalSeconds) < (time_t)intervalSeconds;
  }

  // The wait before connecting: the weaker the signal, the longer, so that the
  // poller nearest to the band goes first.
  static uint32_t headStartMs(int rssi) {
    int weakness = -rssi - 40;
    if (weakness < 0) weakness = 0;
    if (weakness > 60) weakness = 60;
    return weakness * 300;
  }

 private:
  static uint32_t early(uint32_t interval) {
    return interval / 10 < EARLY_SECONDS ? interval / 10 : EARLY_SECONDS;
  }
  static void copy(char (&to)[24], const char *from) {
    strncpy(to, from, sizeof(to) - 1);
    to[sizeof(to) - 1] = '\0';
  }
};

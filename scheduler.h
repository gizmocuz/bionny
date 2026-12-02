// Which poller reads the band, and when. Runs on the master. Plain C++ without
// Arduino code, so it can be tested on a computer.
//
// One poller, the reader, keeps reading. When it fails twice in a row, or stops
// checking in, all pollers listen for the band (which does not connect to it) and
// the one with the strongest signal reads; if that fails, the next one. The one
// that just failed waits for the round after. There is never more than one read
// under way.
#pragma once

#include <stdint.h>
#include <string.h>

// The band's totals restart at midnight, while Domoticz keeps logging the last
// value it got. So, in seconds of the local day:
static const uint32_t FINAL_POLL_AT = 23 * 3600 + 48 * 60;  // last reading of the day
static const uint32_t QUIET_FROM = 23 * 3600 + 54 * 60;     // no day values published
static const uint32_t RESET_AT = 23 * 3600 + 57 * 60;       // totals published as 0
static const uint32_t QUIET_UNTIL = 5 * 60;                 // no polling just after midnight

// A wait in seconds, changed to take a last reading shortly before midnight and
// none around midnight. second is that of the local day, or -1 if unknown.
inline uint32_t adjustedWait(int32_t second, uint32_t wait) {
  if (second < 0) return wait;
  const uint32_t at = second;
  if (at < FINAL_POLL_AT && at + wait > FINAL_POLL_AT) return FINAL_POLL_AT - at;
  const uint32_t next = (at + wait) % 86400;
  if (next >= QUIET_FROM) return wait + (86400 - next) + QUIET_UNTIL;
  if (next < QUIET_UNTIL) return wait + (QUIET_UNTIL - next);
  return wait;
}

enum TaskKind { TASK_NONE, TASK_SCAN, TASK_READ };

struct Task {
  TaskKind kind;
  uint32_t id;
  bool bp;  // also measure the blood pressure
};

enum ResultKind {
  RESULT_EXPECTED,   // answers the task under way
  RESULT_LATE,       // the master had given up on it, the data may still be of use
  RESULT_DUPLICATE,  // seen before
};

struct Clock {
  uint32_t ms;     // millis()
  int32_t second;  // of the local day, -1 if unknown
};

struct Node {
  bool used;
  char id[24];
  char name[32];
  uint32_t seenAt;
  int rssi;  // of the band when last heard, 0 = not heard
  Task task;
  uint32_t doneId;  // the last task a result came in for
  bool candidate;   // heard the band in the current scan round, not tried yet
};

class Scheduler {
 public:
  static const int MAX_NODES = 8;
  static const uint32_t ONLINE_MS = 60000;      // silent longer: gone
  static const uint32_t SCAN_MS = 30000;        // to report a scan
  static const uint32_t READ_MS = 180000;       // to report a reading
  static const uint32_t FORGET_MS = 600000;     // silent longer: off the list
  // Before the first reading: longer than a poller can take to try the master
  // again.
  static const uint32_t START_MS = 45000;
  static const uint32_t RETRY_WAIT = 120;       // after a failure
  static const uint32_t GAP_MS = 15000;         // without ticks: we were away
  static const uint32_t HOLD_MS = 20000;        // after an unexpected "still reading"
  static const int STRIKES = 2;                 // failures before others try

  uint32_t pollSeconds = 900;
  uint32_t bpSeconds = 0;  // 0 = only on request
  Node nodes[MAX_NODES] = {};

  // firstTaskId should differ between starts, so old results are not taken for
  // new ones.
  void begin(uint32_t ms, uint32_t firstTaskId) {
    memset(nodes, 0, sizeof(nodes));
    nextId = firstTaskId;
    phase = WAITING;
    reader_ = -1;
    strikes = 0;
    due = ms + START_MS;
    tickedAt = ms;
    forced = forcedBp = bpTried = held = false;
    heldTask = 0;
  }

  // A poller says it is still reading for a task that is no longer under way, as
  // after a restart of the master: start no other reading meanwhile. No longer
  // than a reading may take, so that a stuck poller does not stop all reading.
  void holdOff(uint32_t taskId, uint32_t ms) {
    if (taskId != heldTask) {
      heldTask = taskId;
      heldFirst = ms;
    }
    if (ms - heldFirst >= READ_MS) return;
    held = true;
    heldAt = ms;
  }

  // A poller reports in. Returns its number, or -1 if there is no room.
  int checkIn(const char *id, const char *name, uint32_t ms) {
    int index = find(id);
    if (index < 0) {
      for (int i = 0; i < MAX_NODES && index < 0; i++) {
        if (!nodes[i].used) index = i;
      }
      if (index < 0) return -1;
      memset(&nodes[index], 0, sizeof(Node));
      nodes[index].used = true;
      strncpy(nodes[index].id, id, sizeof(nodes[index].id) - 1);
    }
    strncpy(nodes[index].name, name, sizeof(nodes[index].name) - 1);
    nodes[index].seenAt = ms;
    return index;
  }

  int find(const char *id) const {
    for (int i = 0; i < MAX_NODES; i++) {
      if (nodes[i].used && strncmp(nodes[i].id, id, sizeof(nodes[i].id) - 1) == 0) return i;
    }
    return -1;
  }

  bool online(int node, uint32_t ms) const {
    return node >= 0 && nodes[node].used && ms - nodes[node].seenAt <= ONLINE_MS;
  }

  // What the poller should do now; repeated until its result comes in.
  Task task(int node) const { return nodes[node].task; }
  int reader() const { return reader_; }
  bool reading() const { return phase == READING; }

  // Seconds until the next automatic reading, 0 if one is under way.
  uint32_t secondsToNext(uint32_t ms) const {
    if (phase != WAITING || (int32_t)(due - ms) <= 0) return 0;
    return (due - ms) / 1000;
  }

  // A button: read now, with or without blood pressure. A round under way that
  // does what is asked serves it, so the band is not read twice.
  void request(bool bp) {
    if (phase == SCANNING || (phase == READING && (!bp || readingBp))) {
      roundBp = roundBp || bp;
      return;
    }
    forced = true;
    forcedBp = forcedBp || bp;
  }

  // Whether a blood pressure asked for by a button is still to come.
  bool bpAsked() const { return forcedBp || (phase != WAITING && roundBp); }

  // A measurement came in that no task was waiting for any more.
  void bpMeasured(uint32_t ms) { markBp(ms); }

  ResultKind scanned(int node, uint32_t taskId, int rssi) {
    Node &n = nodes[node];
    if (n.doneId == taskId) return RESULT_DUPLICATE;
    n.doneId = taskId;
    if (n.task.kind != TASK_SCAN || n.task.id != taskId) return RESULT_LATE;
    n.task = Task{};
    n.rssi = rssi;
    n.candidate = rssi != 0;
    return RESULT_EXPECTED;
  }

  ResultKind readDone(int node, uint32_t taskId, bool ok, int rssi, const Clock &now) {
    Node &n = nodes[node];
    if (n.doneId == taskId) return RESULT_DUPLICATE;
    n.doneId = taskId;
    if (phase != READING || n.task.kind != TASK_READ || n.task.id != taskId) return RESULT_LATE;
    const bool bp = n.task.bp;
    n.task = Task{};
    n.rssi = rssi;
    if (ok) {
      if (bp) markBp(now.ms);
      reader_ = node;
      strikes = 0;
      wait(now, pollSeconds);
    } else {
      failed(node, now);
    }
    return RESULT_EXPECTED;
  }

  void tick(const Clock &now) {
    // After a stretch without ticks, as while the WiFi was down, the pollers
    // first get time to check in and to deliver what they read.
    if (now.ms - tickedAt > GAP_MS) {
      // A time already past counts down from far more than the longest wait.
      if (due - now.ms - START_MS > 2 * 86400000UL) due = now.ms + START_MS;
      phaseSince = now.ms;
    }
    tickedAt = now.ms;
    if (held && now.ms - heldAt >= HOLD_MS) held = false;
    for (int i = 0; i < MAX_NODES; i++) {
      Node &n = nodes[i];
      if (n.used && n.task.kind == TASK_NONE && i != reader_ && now.ms - n.seenAt > FORGET_MS) {
        n.used = false;
      }
    }
    // A blood pressure attempt stays "recent" for the length of its interval only.
    if (bpTried && now.ms - bpAt >= bpSeconds * 1000UL) bpTried = false;

    if (phase == SCANNING) {
      bool waiting = false;
      for (int i = 0; i < MAX_NODES; i++) {
        waiting = waiting || (nodes[i].used && nodes[i].task.kind == TASK_SCAN);
      }
      if (waiting && now.ms - phaseSince < SCAN_MS) return;
      for (int i = 0; i < MAX_NODES; i++) {
        if (nodes[i].task.kind == TASK_SCAN) nodes[i].task = Task{};
      }
      tryNext(now);
    } else if (phase == READING) {
      for (int i = 0; i < MAX_NODES; i++) {
        Node &n = nodes[i];
        if (n.task.kind != TASK_READ || now.ms - phaseSince < READ_MS) continue;
        if (n.task.bp) markBp(now.ms);  // it may well have been measured
        n.task = Task{};
        failed(i, now);
        return;
      }
    } else if (held) {
      return;
    } else if (forced) {
      start(now);
    } else if ((int32_t)(now.ms - due) >= 0) {
      // Overdue, for instance after a WiFi outage, but now around midnight.
      if (now.second >= 0 && (uint32_t)now.second >= QUIET_FROM) {
        due = now.ms + (86400 - now.second + QUIET_UNTIL) * 1000UL;
      } else if (now.second >= 0 && (uint32_t)now.second < QUIET_UNTIL) {
        due = now.ms + (QUIET_UNTIL - now.second) * 1000UL;
      } else {
        start(now);
      }
    }
  }

 private:
  enum Phase { WAITING, SCANNING, READING };
  Phase phase = WAITING;
  uint32_t phaseSince = 0;
  uint32_t due = 0;
  uint32_t nextId = 1;
  int reader_ = -1;
  int strikes = 0;
  int lastResort = -1;  // the reader that just failed sits this round out
  bool forced = false, forcedBp = false;
  bool roundForced = false, roundBp = false;  // of the reading under way
  bool readingBp = false;                     // the read task measures
  bool bpTried = false;
  uint32_t bpAt = 0;
  uint32_t tickedAt = 0;
  bool held = false;
  uint32_t heldAt = 0;
  uint32_t heldTask = 0, heldFirst = 0;

  void markBp(uint32_t ms) {
    bpTried = true;
    bpAt = ms;
  }

  uint32_t newId() {
    if (++nextId == 0) ++nextId;  // 0 means none
    return nextId;
  }

  void wait(const Clock &now, uint32_t seconds) {
    phase = WAITING;
    due = now.ms + adjustedWait(now.second, seconds) * 1000UL;
  }

  void assign(int node, const Clock &now) {
    const bool bp = roundBp || (bpSeconds != 0 && !bpTried);
    nodes[node].task = Task{TASK_READ, newId(), bp};
    nodes[node].candidate = false;
    readingBp = bp;
    phase = READING;
    phaseSince = now.ms;
  }

  void start(const Clock &now) {
    roundForced = forced;
    roundBp = forcedBp;
    forced = forcedBp = false;
    for (int i = 0; i < MAX_NODES; i++) nodes[i].candidate = false;
    if (reader_ >= 0 && online(reader_, now.ms)) {
      assign(reader_, now);
      return;
    }
    reader_ = -1;
    strikes = 0;
    lastResort = -1;
    scanRound(now);
  }

  void scanRound(const Clock &now) {
    int count = 0, only = -1;
    for (int i = 0; i < MAX_NODES; i++) {
      nodes[i].candidate = false;
      if (online(i, now.ms)) {
        count++;
        only = i;
      }
    }
    if (count == 0 || (count == 1 && only == lastResort)) {
      wait(now, RETRY_WAIT);  // the one that just failed is not tried again at once
    } else if (count == 1) {
      assign(only, now);  // nothing to choose, and reading includes listening
    } else {
      for (int i = 0; i < MAX_NODES; i++) {
        if (online(i, now.ms)) nodes[i].task = Task{TASK_SCAN, newId(), false};
      }
      phase = SCANNING;
      phaseSince = now.ms;
    }
  }

  // The strongest candidate not yet tried. The reader that just failed twice has
  // to wait for the next round.
  void tryNext(const Clock &now) {
    int best = -1;
    for (int i = 0; i < MAX_NODES; i++) {
      if (!nodes[i].used || !nodes[i].candidate || !online(i, now.ms)) continue;
      if (i != lastResort && (best < 0 || nodes[i].rssi > nodes[best].rssi)) best = i;
    }
    if (best >= 0) assign(best, now);
    else wait(now, RETRY_WAIT);
  }

  void failed(int node, const Clock &now) {
    if (node != reader_) {
      tryNext(now);
      return;
    }
    if (roundForced) {
      // A button press adds no strike and keeps the schedule.
      phase = WAITING;
      if ((int32_t)(due - now.ms) <= 0) wait(now, RETRY_WAIT);
      return;
    }
    if (++strikes < STRIKES) {
      wait(now, RETRY_WAIT);
      return;
    }
    lastResort = reader_;
    reader_ = -1;
    strikes = 0;
    roundBp = false;
    scanRound(now);
  }
};

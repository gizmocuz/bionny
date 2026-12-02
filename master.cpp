// The master: decides who reads the band (scheduler.h), reads it itself when it is
// the one, answers the slaves, and publishes what comes in.
#include <ArduinoJson.h>

#include "app.h"
#include "link.h"
#include "scheduler.h"

static const uint32_t TOO_OLD_SECONDS = 600;  // a result that arrives this late is dropped
static const uint32_t NONCE_MS = 60000;       // a nonce unused this long is replaced
static const char *const MEASURING = "measuring ...";

// The nonce each slave has to use in its next request.
struct Nonce {
  char id[sizeof(Node::id)];
  uint32_t value;
  uint32_t usedAt;
  uint32_t press;  // the last button press acted on
};

static Scheduler scheduler;
static int self = -1;
static uint32_t startedTask = 0;  // the last task given to our own Bluetooth
static Nonce nonces[Scheduler::MAX_NODES];
static uint32_t newestStartMs = 0;  // of the reading kept

void masterBegin() { scheduler.begin(millis(), esp_random()); }

static uint32_t newNonce() {
  uint32_t value;
  do {
    value = esp_random();
  } while (value == 0);
  return value;
}

// The slave's entry, taking the one unused longest for a new slave.
static Nonce &nonceOf(const char *id) {
  Nonce *oldest = &nonces[0];
  for (Nonce &entry : nonces) {
    if (strcmp(entry.id, id) == 0) return entry;
    const bool older = millis() - entry.usedAt > millis() - oldest->usedAt;
    if (oldest->id[0] != '\0' && (entry.id[0] == '\0' || older)) oldest = &entry;
  }
  strlcpy(oldest->id, id, sizeof(oldest->id));
  oldest->value = newNonce();
  oldest->usedAt = millis();
  oldest->press = 0;
  return *oldest;
}

static Clock clockNow() {
  struct tm now;
  const bool timed = localTimeOf(time(nullptr), now);
  return Clock{millis(), timed ? (int32_t)secondsOfDay(now) : -1};
}

// Keep a reading and publish it. age: how long ago it started, in seconds.
// False if it is too old, or older than the one kept.
static bool takeReading(const Reading &reading, uint32_t age, const char *reader) {
  if (age > TOO_OLD_SECONDS) return false;
  const uint32_t startedMs = millis() - age * 1000UL;
  // Only a recent one can be newer: after weeks the millisecond count says nothing.
  if (haveReading && millis() - newestStartMs < 2 * TOO_OLD_SECONDS * 1000UL &&
      (int32_t)(startedMs - newestStartMs) <= 0) {
    return false;
  }
  newestStartMs = startedMs;
  lastReading = reading;
  // The start counts: a reading that ran past midnight belongs to the old day
  // and is not published. readAt stays 0 until NTP has answered.
  struct tm unused;
  const time_t at = time(nullptr) - age;
  lastReading.readAt = localTimeOf(at, unused) ? at : 0;
  lastReadingMs = millis() - age * 1000UL;
  haveReading = true;
  strlcpy(lastReader, reader, sizeof(lastReader));
  JsonDocument doc;
  readingToJson(lastReading, doc);
  serializeJson(doc, Serial);
  Serial.println();
  mqttNewReading();
  return true;
}

// The outcome of a read task, from this ESP32 or a slave.
static void takeRead(int node, uint32_t taskId, bool ok, const Reading &reading, uint32_t age) {
  const Task task = scheduler.task(node);
  const bool bp = task.id == taskId && task.bp;
  const ResultKind kind =
      scheduler.readDone(node, taskId, ok, ok ? reading.rssi : 0, clockNow());
  if (kind == RESULT_DUPLICATE) return;
  bool newestBp = false;
  if (ok && reading.systolic != 0) {
    // Also counts for the interval when the task had been given up on.
    if (!bp) scheduler.bpMeasured(millis() - age * 1000UL);
    struct tm unused;
    time_t at = time(nullptr) - age;
    if (!localTimeOf(at, unused)) at = 0;
    if (at == 0 || at > lastBp.at) {
      lastBp = {reading.systolic, reading.diastolic, at};
      bpStatus = nullptr;
      newestBp = true;
    }
  } else if (bp) {
    bpStatus = ok ? "last measurement failed: is the band worn?"
                  : "not measured: the band was not reachable";
  }
  if (ok && !takeReading(reading, age, scheduler.nodes[node].name) && newestBp &&
      age <= TOO_OLD_SECONDS) {
    // Came in after a later reading, but its blood pressure is the newest.
    lastReading.systolic = reading.systolic;
    lastReading.diastolic = reading.diastolic;
    mqttNewReading();
  }
}

void masterRequest(bool bp) {
  scheduler.request(bp);
  if (bp) bpStatus = MEASURING;
}

// Our own share of the work.
static void ownTasks() {
  static BandOutcome outcome;
  if (bleResult(outcome) && self >= 0) {
    const uint32_t age = (millis() - outcome.startedMs) / 1000;
    if (outcome.job.kind == TASK_SCAN) {
      scheduler.scanned(self, outcome.job.id, outcome.ok ? outcome.reading.rssi : 0);
    } else {
      takeRead(self, outcome.job.id, outcome.ok, outcome.reading, age);
    }
  }
  if (self < 0 || bleBusy()) return;
  const Task task = scheduler.task(self);
  if (task.kind == TASK_NONE || task.id == startedTask) return;
  BandJob job = {};
  job.kind = task.kind;
  job.id = task.id;
  job.bp = task.bp;
  strlcpy(job.band, settings.bandAddress, sizeof(job.band));
  if (bleStart(job)) startedTask = task.id;
}

void masterLoop() {
  // Without WiFi nothing can be published, and the setup network needs the radio.
  if (!netUp()) return;
  scheduler.pollSeconds = settings.pollMinutes * 60;
  scheduler.bpSeconds = settings.bpMinutes * 60;
  self = scheduler.checkIn(ownId, settings.name, millis());
  ownTasks();
  scheduler.tick(clockNow());
  // No poller heard the band: the measurement that was asked for is off.
  if (bpStatus == MEASURING && !scheduler.bpAsked()) {
    bpStatus = "not measured: the band was not reachable";
  }
}

// A slave's request. Returns the HTTP status; answer and signature are filled in
// unless the request is refused.
int masterAnswer(const String &body, const String &signature, String &answer,
                 String &answerSignature) {
  if (body.length() > LINK_LONGEST ||
      !linkSame(signature, linkSignRequest(settings.password, body))) {
    return 401;
  }
  JsonDocument in;
  if (deserializeJson(in, body) || (in["v"] | 0) != LINK_VERSION) return 400;
  const char *id = in["id"] | "";
  const char *name = in["name"] | "";
  if (strlen(id) == 0 || strlen(id) >= sizeof(Node::id) || strcmp(id, ownId) == 0) return 400;

  Nonce &nonce = nonceOf(id);
  // So that a request held back by someone cannot be delivered much later.
  if (millis() - nonce.usedAt > NONCE_MS) {
    nonce.value = newNonce();
    nonce.usedAt = millis();
  }
  JsonDocument out;
  out["v"] = LINK_VERSION;
  out["own"] = in["own"].as<uint32_t>();

  int status = 200;
  if (in["nonce"].as<uint32_t>() != nonce.value) {
    // After a restart of either side, or an old request sent again: nothing is
    // acted on.
    status = 409;
  } else {
    const int node = scheduler.checkIn(id, name, millis());
    if (node < 0) return 503;
    nonce.value = newNonce();
    nonce.usedAt = millis();
    const char *button = in["button"] | "";
    const uint32_t press = in["press"].as<uint32_t>();
    // Sent again when our answer got lost: act on it once.
    if (button[0] != '\0' && press != nonce.press) {
      nonce.press = press;
      masterRequest(strcmp(button, "bp") == 0);
    }

    JsonObjectConst result = in["result"];
    if (!result.isNull()) {
      const uint32_t taskId = result["task"].as<uint32_t>();
      const bool ok = result["ok"] | false;
      if (strcmp(result["kind"] | "", "scan") == 0) {
        scheduler.scanned(node, taskId, ok ? result["rssi"].as<int>() : 0);
      } else {
        static Reading reading;
        readingFromMessage(result["reading"], reading);
        takeRead(node, taskId, ok, reading, result["age"].as<uint32_t>());
      }
      out["ack"] = taskId;
    }
    const uint32_t reading = in["busy"].as<uint32_t>();
    if (reading != 0 && reading != scheduler.task(node).id) {
      scheduler.holdOff(reading, millis());
    }
    scheduler.tick(clockNow());
    const Task task = scheduler.task(node);
    if (task.kind != TASK_NONE) {
      JsonObject to = out["task"].to<JsonObject>();
      to["id"] = task.id;
      to["kind"] = task.kind == TASK_SCAN ? "scan" : "read";
      to["bp"] = task.bp;
    }
    const time_t now = time(nullptr);
    struct tm unused;
    out["time"] = localTimeOf(now, unused) ? (uint32_t)now : 0;
    out["tz"] = settings.timezone;
    out["band"] = settings.bandAddress;
  }
  out["nonce"] = nonce.value;
  answer = "";
  serializeJson(out, answer);
  answerSignature = linkSignAnswer(settings.password, signature, answer);
  return status;
}

// For the status page.
const Node *masterNode(int index) {
  return index < Scheduler::MAX_NODES && scheduler.nodes[index].used ? &scheduler.nodes[index]
                                                                     : nullptr;
}
bool masterIsReader(int index) { return scheduler.reader() == index; }
bool masterOnline(int index) { return scheduler.online(index, millis()); }
bool masterReading() { return scheduler.reading(); }
uint32_t masterSecondsToNext() { return scheduler.secondsToNext(millis()); }

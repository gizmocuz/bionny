// A slave: checks in with the master every few seconds, listens for or reads the
// band when told to, and sends back what it got. Without the master it does
// nothing.
#include <ArduinoJson.h>
#include <WiFi.h>
#include <sys/time.h>

#include "app.h"
#include "link.h"

static const uint32_t CHECK_IN_MS = 10000;
static const uint32_t SOON_MS = 500;           // after learning the nonce
static const uint32_t UNREACHABLE_MS = 20000;  // each attempt blocks for seconds
static const int32_t CONNECT_MS = 3000;
static const uint32_t ANSWER_MS = 8000;        // the master may be busy for a moment
static const uint32_t RESULT_KEEP_MS = 600000;  // an unsent result
static const uint32_t BUTTON_KEEP_MS = 60000;   // an unsent button press
static const uint32_t CONNECTED_MS = 30000;     // since the last answer

static uint32_t nextCheckIn = 0;
static uint32_t nonce = 0;
static uint32_t own = 0;  // sent with the last request, the answer repeats it
static BandOutcome result;
static bool haveResult = false;
static Task task = {};
static uint32_t startedTask = 0;
static bool startedRead = false;  // the task started last connects to the band
static char band[18] = "";
static char timezoneSet[48] = "";
static char timezoneNew[48] = "";
static uint32_t timeNew = 0;
static uint32_t timeNewAt = 0;
static IPAddress masterIp;
static bool haveMasterIp = false;
static int wanted = 0;  // button: 1 read, 2 with blood pressure
static uint32_t wantedPress = 0;
static uint32_t wantedAt = 0;
static const char *linkStatus = "not contacted yet";
static uint32_t delivered = 0;  // readings the master has confirmed
static bool answered = false;
static uint32_t answeredAt = 0;

void slaveRequest(bool bp) {
  if (bp) bpStatus = "asking the master to measure ...";
  wanted = bp ? 2 : (wanted == 2 ? 2 : 1);
  wantedPress = esp_random();
  wantedAt = millis();
  nextCheckIn = millis();
}

bool slaveConnected() { return answered && millis() - answeredAt < CONNECTED_MS; }

String slaveStatus() {
  String text = linkStatus;
  if (answered) text += ", last contact " + ageText((millis() - answeredAt) / 1000) + " ago";
  text += "; readings delivered: " + String(delivered);
  if (haveResult) text += " (one waiting to be delivered)";
  return text;
}

// The time from the master, for the day the band is asked about. Only while
// Bluetooth is idle, as that task reads the time zone.
static void applyClock() {
  if (bleBusy()) return;
  if (timezoneNew[0] != '\0' && strcmp(timezoneNew, timezoneSet) != 0) {
    strlcpy(timezoneSet, timezoneNew, sizeof(timezoneSet));
    setenv("TZ", timezoneSet, 1);
    tzset();
  }
  if (timeNew != 0) {
    const time_t now = time(nullptr);
    const time_t master = (time_t)timeNew + (millis() - timeNewAt) / 1000;
    if (now > master + 2 || now + 2 < master) {
      const timeval value = {master, 0};
      settimeofday(&value, nullptr);
    }
    timeNew = 0;
  }
}

static String request() {
  JsonDocument doc;
  doc["v"] = LINK_VERSION;
  doc["id"] = ownId;
  doc["name"] = settings.name;
  doc["nonce"] = nonce;
  own = esp_random();
  doc["own"] = own;
  if (wanted != 0) {
    doc["button"] = wanted == 2 ? "bp" : "read";
    doc["press"] = wantedPress;
  }
  if (startedRead && bleBusy()) doc["busy"] = startedTask;
  if (haveResult) {
    JsonObject to = doc["result"].to<JsonObject>();
    to["task"] = result.job.id;
    to["kind"] = result.job.kind == TASK_SCAN ? "scan" : "read";
    to["ok"] = result.ok;
    to["rssi"] = result.reading.rssi;
    to["age"] = (millis() - result.startedMs) / 1000;
    if (result.job.kind == TASK_READ && result.ok) {
      readingToMessage(result.reading, to["reading"].to<JsonObject>());
    }
  }
  String body;
  serializeJson(doc, body);
  return body;
}

// One line of the answer, without its end. False when the time is up.
static bool readLine(NetworkClient &client, String &line, uint32_t start) {
  line = "";
  while (millis() - start < ANSWER_MS) {
    const int c = client.read();
    if (c == '\n') return true;
    if (c >= 0) {
      if (c != '\r' && line.length() < 200) line += (char)c;
    } else if (!client.connected()) {
      return false;
    } else {
      delay(5);
    }
  }
  return false;
}

// Posts to the master. Returns the HTTP status, 0 if there was no usable answer.
static int post(const String &body, const String &signature, String &answer,
                String &answerSignature) {
  NetworkClient client;
  // The master's address is kept while it works: looking up a .local name can
  // take seconds. hostByName returns 1, or an error that is not 0.
  if (!haveMasterIp || !client.connect(masterIp, 80, CONNECT_MS)) {
    IPAddress found;
    if (Network.hostByName(settings.masterHost, found) != 1) return 0;
    if (!client.connect(found, 80, CONNECT_MS)) return 0;
    masterIp = found;
    haveMasterIp = true;
  }
  client.printf("POST %s HTTP/1.1\r\nHost: %s\r\nContent-Type: application/json\r\n"
                "Content-Length: %u\r\n%s: %s\r\nConnection: close\r\n\r\n",
                LINK_PATH, settings.masterHost, body.length(), LINK_HEADER, signature.c_str());
  client.print(body);

  const uint32_t start = millis();
  String line;
  if (!readLine(client, line, start) || !line.startsWith("HTTP/1.")) return 0;
  const int status = line.substring(9, 12).toInt();
  size_t length = 0;
  const String authName = String(LINK_HEADER) + ":";
  while (readLine(client, line, start) && line.length() > 0) {
    const int colon = line.indexOf(':');
    String value = line.substring(colon + 1);
    value.trim();
    if (strncasecmp(line.c_str(), "Content-Length:", 15) == 0) length = value.toInt();
    if (strncasecmp(line.c_str(), authName.c_str(), authName.length()) == 0) answerSignature = value;
  }
  if (length > LINK_LONGEST) return 0;
  answer = "";
  while (answer.length() < length && millis() - start < ANSWER_MS) {
    const int c = client.read();
    if (c >= 0) answer += (char)c;
    else if (!client.connected()) break;
    else delay(5);
  }
  return answer.length() == length ? status : 0;
}

// Returns how long to wait before the next one.
static uint32_t checkIn() {
  task = Task{};  // only what the master says now: it may have given it to another
  const String body = request();
  const String signature = linkSignRequest(settings.password, body);
  String answer, answerSignature;
  const int status = post(body, signature, answer, answerSignature);
  if (status == 503) {
    linkStatus = "refused: the master is restarting, or has too many pollers";
    return CHECK_IN_MS;
  }
  // Whatever else goes wrong, the master may have another address now, and some
  // other device the old one: look it up again, unless the answer proves good.
  haveMasterIp = false;
  if (status == 0) {
    linkStatus = "master unreachable";
    return UNREACHABLE_MS;
  }
  if (status == 401) {
    linkStatus = "refused: is the device password the same?";
    return CHECK_IN_MS;
  }
  if (status == 404) {
    linkStatus = "that address is not a master";
    return CHECK_IN_MS;
  }
  JsonDocument doc;
  if ((status != 200 && status != 409) ||
      !linkSame(answerSignature, linkSignAnswer(settings.password, signature, answer)) ||
      deserializeJson(doc, answer) || (doc["v"] | 0) != LINK_VERSION ||
      doc["own"].as<uint32_t>() != own) {
    linkStatus = "the answer was not understood: same version and password?";
    return CHECK_IN_MS;
  }
  haveMasterIp = true;
  nonce = doc["nonce"].as<uint32_t>();
  if (status == 409) return SOON_MS;  // once more, now with the right nonce
  linkStatus = "connected";
  answered = true;
  answeredAt = millis();
  if (wanted == 2) bpStatus = "asked the master to measure: the result shows on its page";
  wanted = 0;
  if (haveResult && doc["ack"].as<uint32_t>() == result.job.id) {
    haveResult = false;
    if (result.job.kind == TASK_READ && result.ok) delivered++;
  }
  timeNew = doc["time"].as<uint32_t>();
  timeNewAt = millis();
  strlcpy(timezoneNew, doc["tz"] | "", sizeof(timezoneNew));
  strlcpy(band, doc["band"] | "", sizeof(band));
  JsonObjectConst to = doc["task"];
  if (!to.isNull()) {
    task.kind = strcmp(to["kind"] | "", "scan") == 0 ? TASK_SCAN : TASK_READ;
    task.id = to["id"].as<uint32_t>();
    task.bp = to["bp"] | false;
  }
  return CHECK_IN_MS;
}

static void takeOutcome() {
  static BandOutcome outcome;
  if (!bleResult(outcome)) return;
  result = outcome;
  haveResult = true;
  nextCheckIn = millis();
  if (result.job.kind != TASK_READ) return;
  if (!result.ok) {
    if (result.job.bp) bpStatus = "not measured: the band was not reachable";
    return;
  }
  // For our own page.
  struct tm unused;
  lastReading = result.reading;
  lastReading.readAt = localTimeOf(result.startedAt, unused) ? result.startedAt : 0;
  lastReadingMs = result.startedMs;
  haveReading = true;
  if (result.reading.systolic != 0) {
    lastBp = {result.reading.systolic, result.reading.diastolic, lastReading.readAt};
    bpStatus = nullptr;
  } else if (result.job.bp) {
    bpStatus = "last measurement failed: is the band worn?";
  }
}

void slaveLoop() {
  if (!netUp()) return;
  takeOutcome();
  if (haveResult && millis() - result.startedMs > RESULT_KEEP_MS) haveResult = false;
  // A measurement must not start long after it was asked for.
  if (wanted != 0 && millis() - wantedAt > BUTTON_KEEP_MS) {
    if (wanted == 2) bpStatus = "not measured: the master was unreachable";
    wanted = 0;
  }
  if ((int32_t)(millis() - nextCheckIn) >= 0) {
    const uint32_t wait = checkIn();
    nextCheckIn = millis() + wait;  // counted from its end: it can take seconds
  }
  applyClock();
  // A task is done once: while its result waits to be sent, it is repeated.
  if (task.kind == TASK_NONE || task.id == startedTask || bleBusy() || haveResult) return;
  BandJob job = {};
  job.kind = task.kind;
  job.id = task.id;
  job.bp = task.bp;
  strlcpy(job.band, band, sizeof(job.band));
  if (bleStart(job)) {
    startedTask = task.id;
    startedRead = job.kind == TASK_READ;
  }
}

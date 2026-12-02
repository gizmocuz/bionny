// Reading the band over Bluetooth Low Energy. Everything here is a query, except
// the blood pressure measurement, which switches the sensor on and stops it
// again. Nothing sets the clock or changes the band's settings.
#include <NimBLEDevice.h>
#include <freertos/stream_buffer.h>

#include <algorithm>

#include "app.h"

// Commands and replies of 16 bytes: command, 14 data bytes, checksum.
static const char *SERVICE_UUID = "6e40fff0-b5a3-f393-e0a9-e50e24dcca9e";
static const char *WRITE_UUID = "6e400002-b5a3-f393-e0a9-e50e24dcca9e";
static const char *NOTIFY_UUID = "6e400003-b5a3-f393-e0a9-e50e24dcca9e";
// Longer messages: 0xBC, id, length, CRC-16, payload, spread over notifications.
static const char *BIG_SERVICE_UUID = "de5bf728-d711-4e47-af26-65e3012a5dc7";
static const char *BIG_WRITE_UUID = "de5bf72a-d711-4e47-af26-65e3012a5dc7";
static const char *BIG_NOTIFY_UUID = "de5bf729-d711-4e47-af26-65e3012a5dc7";

static const uint8_t CMD_BATTERY = 0x03;
static const uint8_t CMD_HEART_RATE = 0x15;
static const uint8_t CMD_STRESS = 0x37;
static const uint8_t CMD_HRV = 0x39;
static const uint8_t CMD_TODAY = 0x48;
static const uint8_t CMD_MEASURE_START = 0x69;
static const uint8_t CMD_MEASURE_STOP = 0x6A;
static const uint8_t MEASURE_BLOOD_PRESSURE = 2;
static const uint8_t BIG_SLEEP = 0x27;
static const uint8_t BIG_OXYGEN = 0x2A;

static const size_t FRAME_SIZE = 16;
static const size_t HEART_SLOTS = 288;  // one per 5 minutes
static const size_t DAY_SLOTS = 48;     // stress and HRV, one per 30 minutes
static const size_t BIG_MAX = 2048;  // 41 days of oxygen records
static const uint32_t SCAN_MS = 8000;
static const uint32_t REPLY_MS = 5000;
static const uint32_t SERIES_MS = 15000;  // a whole history reply
static const uint32_t BIG_REPLY_MS = 8000;
static const uint32_t MEASURE_MS = 60000;

struct Frame {
  uint8_t bytes[FRAME_SIZE];
};

enum Answer { ANSWER_OK, ANSWER_NONE, ANSWER_ERROR };

static QueueHandle_t replies;
static StreamBufferHandle_t bigStream;
static uint8_t bigPayload[BIG_MAX];
static volatile bool aborted = false;  // set before a restart

void bandAbort() { aborted = true; }

static uint8_t checksum(const uint8_t *frame) {
  uint8_t sum = 0;
  for (size_t i = 0; i < FRAME_SIZE - 1; i++) sum += frame[i];
  return sum;
}

static uint16_t crc16(const uint8_t *data, size_t length) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < length; i++) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; bit++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
  }
  return crc;
}

static uint32_t bigEndian(const uint8_t *data, size_t length) {
  uint32_t value = 0;
  for (size_t i = 0; i < length; i++) value = (value << 8) | data[i];
  return value;
}

// The callbacks run in the Bluetooth task: only hand the data to the main loop.
static void onNotify(NimBLERemoteCharacteristic *, uint8_t *data, size_t length, bool) {
  if (length != FRAME_SIZE) return;
  Frame frame;
  memcpy(frame.bytes, data, FRAME_SIZE);
  xQueueSend(replies, &frame, 0);
}

static void onBigNotify(NimBLERemoteCharacteristic *, uint8_t *data, size_t length, bool) {
  xStreamBufferSend(bigStream, data, length, 0);
}

static bool sendCommand(NimBLERemoteCharacteristic *writer, uint8_t command,
                        const uint8_t *payload = nullptr, size_t length = 0) {
  uint8_t query[FRAME_SIZE] = {command};
  if (length > 0) memcpy(query + 1, payload, length);
  query[FRAME_SIZE - 1] = checksum(query);
  if (!writer->writeValue(query, FRAME_SIZE, false)) {
    Serial.printf("Could not send command 0x%02x\n", command);
    return false;
  }
  return true;
}

// The next frame answering this command.
static Answer nextReply(uint8_t command, Frame &reply, uint32_t timeout) {
  const uint32_t start = millis();
  while (millis() - start < timeout) {
    if (xQueueReceive(replies, &reply, pdMS_TO_TICKS(100)) != pdTRUE) continue;
    if (checksum(reply.bytes) != reply.bytes[FRAME_SIZE - 1]) continue;
    if ((reply.bytes[0] & 0x7F) != command) continue;  // unsolicited event
    if (reply.bytes[0] & 0x80) {
      Serial.printf("Band returned an error for command 0x%02x\n", command);
      return ANSWER_ERROR;
    }
    return ANSWER_OK;
  }
  return ANSWER_NONE;
}

// Send a query with a single reply.
static bool request(NimBLERemoteCharacteristic *writer, uint8_t command, Frame &reply) {
  xQueueReset(replies);
  if (!sendCommand(writer, command)) return false;
  const Answer answer = nextReply(command, reply, REPLY_MS);
  if (answer == ANSWER_NONE) Serial.printf("No reply to command 0x%02x\n", command);
  return answer == ANSWER_OK;
}

// A history reply: a header frame with the number of packets, then numbered
// packets holding one byte per time slot. The first packet starts with
// firstSkip bytes of other data.
static bool readSeries(NimBLERemoteCharacteristic *writer, uint8_t command,
                       const uint8_t *payload, size_t length, uint8_t *samples, size_t count,
                       size_t firstSkip) {
  memset(samples, 0, count);
  xQueueReset(replies);
  if (!sendCommand(writer, command, payload, length)) return false;

  uint8_t packets = 0;
  Frame reply;
  const uint32_t start = millis();
  while (millis() - start < SERIES_MS && nextReply(command, reply, REPLY_MS) == ANSWER_OK) {
    const uint8_t index = reply.bytes[1];
    if (index == 0xFF) return true;  // nothing stored
    if (index == 0) {
      packets = reply.bytes[2];
      continue;
    }
    const size_t first = index == 1 ? 2 + firstSkip : 2;
    size_t slot = index == 1 ? 0 : (13 - firstSkip) + (index - 2) * 13;
    for (size_t i = first; i < FRAME_SIZE - 1 && slot < count; i++) samples[slot++] = reply.bytes[i];
    if (packets > 0 && index == packets - 1) return true;
  }
  Serial.printf("Incomplete reply to command 0x%02x\n", command);
  return false;
}

static bool receive(uint8_t *buffer, size_t length, uint32_t start) {
  size_t got = 0;
  while (got < length) {
    if (millis() - start >= BIG_REPLY_MS) return false;
    got += xStreamBufferReceive(bigStream, buffer + got, length - got, pdMS_TO_TICKS(100));
  }
  return true;
}

// Ask for a long message; the payload of the answer ends up in bigPayload.
static bool readBig(NimBLERemoteCharacteristic *writer, uint8_t id, const uint8_t *payload,
                    size_t length, size_t &received) {
  uint8_t query[16] = {0xBC, id};
  if (length > sizeof(query) - 6) return false;
  const uint16_t crc = crc16(payload, length);
  query[2] = length & 0xFF;
  query[3] = length >> 8;
  query[4] = crc & 0xFF;
  query[5] = crc >> 8;
  memcpy(query + 6, payload, length);

  xStreamBufferReset(bigStream);
  if (!writer->writeValue(query, 6 + length, false)) return false;

  const uint32_t start = millis();
  uint8_t header[6];
  while (receive(header, sizeof(header), start)) {
    const size_t size = header[2] | (header[3] << 8);
    if (header[0] != 0xBC || size > BIG_MAX) break;
    if (!receive(bigPayload, size, start)) break;
    if (header[1] != id) continue;  // the band also sends related messages
    if (crc16(bigPayload, size) != (header[4] | (header[5] << 8))) break;
    received = size;
    return true;
  }
  Serial.printf("No usable reply to request 0x%02x\n", id);
  return false;
}

// The newest non-zero sample, looking back at most maxAge slots.
static uint8_t latest(const uint8_t *samples, size_t count, size_t now, size_t maxAge) {
  for (size_t age = 0; age <= maxAge && age <= now; age++) {
    const size_t slot = now - age;
    if (slot < count && samples[slot] != 0) return samples[slot];
  }
  return 0;
}

static void readHeartRate(NimBLERemoteCharacteristic *writer, Reading &reading,
                          const struct tm &now) {
  // The band wants midnight of the local date, counted as if it were UTC.
  struct tm local = now;
  const time_t instant = mktime(&local);
  struct tm utc;
  gmtime_r(&instant, &utc);
  utc.tm_isdst = local.tm_isdst;
  const long offset = (long)difftime(instant, mktime(&utc));
  const uint32_t midnight = (uint32_t)((instant + offset) / 86400) * 86400;
  const uint8_t payload[4] = {(uint8_t)midnight, (uint8_t)(midnight >> 8),
                              (uint8_t)(midnight >> 16), (uint8_t)(midnight >> 24)};

  static uint8_t samples[HEART_SLOTS];
  if (!readSeries(writer, CMD_HEART_RATE, payload, sizeof(payload), samples, HEART_SLOTS, 4)) return;

  const size_t slot = secondsOfDay(now) / 300;
  reading.heartRate = latest(samples, HEART_SLOTS, slot, 12);  // at most an hour old

  static uint8_t sorted[HEART_SLOTS];
  size_t used = 0;
  for (size_t i = 0; i <= slot && i < HEART_SLOTS; i++) {
    if (samples[i] >= 30) sorted[used++] = samples[i];
  }
  if (used < 12) return;  // too little for a resting value
  std::sort(sorted, sorted + used);
  const size_t lowest = used / 10 > 3 ? used / 10 : 3;
  uint32_t sum = 0;
  for (size_t i = 0; i < lowest; i++) sum += sorted[i];
  reading.restingHr = (sum + lowest / 2) / lowest;
}

static void readStressAndHrv(NimBLERemoteCharacteristic *writer, Reading &reading,
                             const struct tm &now) {
  const uint8_t today[1] = {0};
  const size_t slot = secondsOfDay(now) / 1800;
  uint8_t samples[DAY_SLOTS];

  if (readSeries(writer, CMD_STRESS, today, 1, samples, DAY_SLOTS, 1)) {
    reading.stress = latest(samples, DAY_SLOTS, slot, 6);
  }
  if (readSeries(writer, CMD_HRV, today, 1, samples, DAY_SLOTS, 1)) {
    reading.hrv = latest(samples, DAY_SLOTS, slot, 6);
    uint32_t sum = 0, used = 0;
    for (size_t i = 0; i <= slot && i < DAY_SLOTS; i++) {
      if (samples[i] != 0) {
        sum += samples[i];
        used++;
      }
    }
    if (used > 0) reading.hrvAverage = (sum + used / 2) / used;
  }
}

// Records of 49 bytes: days ago, then the highest and lowest value of each hour.
static void readOxygen(NimBLERemoteCharacteristic *writer, Reading &reading, const struct tm &now) {
  const uint8_t all[1] = {0xFF};
  size_t size = 0;
  if (!readBig(writer, BIG_OXYGEN, all, 1, size)) return;
  for (size_t record = 0; record + 49 <= size; record += 49) {
    if (bigPayload[record] != 0) continue;  // not today
    for (int hour = now.tm_hour; hour >= 0 && hour >= now.tm_hour - 3; hour--) {
      const uint8_t high = bigPayload[record + 1 + 2 * hour];
      const uint8_t low = bigPayload[record + 2 + 2 * hour];
      if (high == 0) continue;
      reading.oxygen = low ? (high + low + 1) / 2 : high;
      return;
    }
  }
}

// Count of days, then per day: days ago, size, start, end (minutes after
// midnight) and pairs of sleep stage and duration in minutes.
static void readSleep(NimBLERemoteCharacteristic *writer, Reading &reading) {
  const uint8_t today[2] = {0x00, 0x01};
  size_t size = 0;
  if (!readBig(writer, BIG_SLEEP, today, 2, size) || size < 1) return;
  size_t pos = 1;
  for (uint8_t day = 0; day < bigPayload[0] && pos + 2 <= size; day++) {
    const size_t end = pos + 2 + bigPayload[pos + 1];
    if (end > size) return;
    if (bigPayload[pos] == 0 && bigPayload[pos + 1] >= 4) {
      reading.sleepStart = bigPayload[pos + 2] | (bigPayload[pos + 3] << 8);
      reading.sleepEnd = bigPayload[pos + 4] | (bigPayload[pos + 5] << 8);
      for (size_t i = pos + 6; i + 1 < end; i += 2) {
        const uint8_t minutes = bigPayload[i + 1];
        switch (bigPayload[i]) {
          case 2: reading.sleepLight += minutes; break;
          case 3: reading.sleepDeep += minutes; break;
          case 4: reading.sleepRem += minutes; break;
          case 5: reading.sleepAwake += minutes; break;
        }
      }
      reading.hasSleep = reading.sleepLight + reading.sleepDeep + reading.sleepRem > 0;
    }
    pos = end;
  }
}

// Takes about half a minute; the band must be worn and held still.
static void measureBloodPressure(NimBLEClient *client, NimBLERemoteCharacteristic *writer,
                                 Reading &reading) {
  const uint8_t type[3] = {MEASURE_BLOOD_PRESSURE, 0, 0};
  Serial.println("Measuring blood pressure ...");
  xQueueReset(replies);
  if (!sendCommand(writer, CMD_MEASURE_START, type, sizeof(type))) return;

  const uint32_t start = millis();
  while (millis() - start < MEASURE_MS && client->isConnected() && !aborted) {
    Frame reply;
    const Answer answer = nextReply(CMD_MEASURE_START, reply, 2000);
    if (answer == ANSWER_ERROR) break;
    if (answer == ANSWER_NONE || reply.bytes[1] != MEASURE_BLOOD_PRESSURE) continue;
    if (reply.bytes[2] != 0) {
      Serial.printf("Measurement failed, error %u\n", reply.bytes[2]);
      break;
    }
    const uint8_t high = reply.bytes[4], low = reply.bytes[5];
    if (high == 0 || low == 0) continue;  // still measuring
    if (high >= 60 && high <= 200 && low >= 40 && low <= 130 && low < high) {  // as the app
      reading.systolic = high;
      reading.diastolic = low;
    }
    break;
  }
  sendCommand(writer, CMD_MEASURE_STOP, type, sizeof(type));  // always stop the sensor
  delay(200);
}

// Device Information service, firmware revision, printable characters only.
static void readFirmware(NimBLEClient *client, char *text, size_t size) {
  size_t length = 0;
  text[0] = '\0';
  NimBLERemoteService *info = client->getService(NimBLEUUID((uint16_t)0x180A));
  if (info == nullptr) return;
  NimBLERemoteCharacteristic *revision = info->getCharacteristic(NimBLEUUID((uint16_t)0x2A26));
  if (revision == nullptr) return;
  const std::string value = revision->readValue();
  for (char c : value) {
    if (length + 1 >= size) break;
    if (c >= 32 && c < 127 && c != '"' && c != '\\') text[length++] = c;
  }
  text[length] = '\0';
}

// Battery and today's activity must succeed; the rest is added when it works.
static bool queryBand(NimBLEClient *client, Reading &reading, bool measureBp) {
  NimBLERemoteService *service = client->getService(SERVICE_UUID);
  if (service == nullptr) {
    Serial.println("Band service not found");
    return false;
  }
  NimBLERemoteCharacteristic *writer = service->getCharacteristic(WRITE_UUID);
  NimBLERemoteCharacteristic *notifier = service->getCharacteristic(NOTIFY_UUID);
  if (writer == nullptr || notifier == nullptr || !notifier->subscribe(true, onNotify)) {
    Serial.println("Could not set up the band characteristics");
    return false;
  }

  readFirmware(client, reading.firmware, sizeof(reading.firmware));

  Frame reply;
  if (!request(writer, CMD_BATTERY, reply)) return false;
  reading.battery = reply.bytes[1];
  reading.charging = reply.bytes[2] != 0;

  if (!request(writer, CMD_TODAY, reply)) return false;
  const uint8_t *data = reply.bytes + 1;
  reading.steps = bigEndian(data, 3);
  reading.runningSteps = bigEndian(data + 3, 3);
  reading.calories = bigEndian(data + 6, 3);
  reading.distance = bigEndian(data + 9, 3);
  reading.activeMinutes = bigEndian(data + 12, 2);

  // The history is asked for "today", so the clock has to be known.
  struct tm now;
  if (localTimeOf(time(nullptr), now)) {
    readHeartRate(writer, reading, now);
    readStressAndHrv(writer, reading, now);

    NimBLERemoteService *big = client->getService(BIG_SERVICE_UUID);
    NimBLERemoteCharacteristic *bigWriter = big ? big->getCharacteristic(BIG_WRITE_UUID) : nullptr;
    NimBLERemoteCharacteristic *bigNotifier = big ? big->getCharacteristic(BIG_NOTIFY_UUID) : nullptr;
    if (bigWriter && bigNotifier && bigNotifier->subscribe(true, onBigNotify)) {
      readOxygen(bigWriter, reading, now);
      readSleep(bigWriter, reading);
    } else {
      Serial.println("No sleep and oxygen service");
    }
  } else {
    Serial.println("Clock not set (no network time): history skipped");
  }

  if (measureBp) measureBloodPressure(client, writer, reading);
  return true;
}

static bool isBand(const NimBLEAdvertisedDevice *device, const char *address) {
  if (address[0] != '\0') return strcasecmp(device->getAddress().toString().c_str(), address) == 0;
  return device->haveName() && device->getName().rfind(BAND_NAME_PREFIX, 0) == 0;
}

// Listens for a while; the strongest matching device, or nullptr. The result is
// valid until the scan results are cleared.
static const NimBLEAdvertisedDevice *findBand(const char *address) {
  Serial.println("Scanning for the band ...");
  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->setActiveScan(true);  // the name can be in the scan response
  scan->setInterval(100);     // leave WiFi its share of the radio
  scan->setWindow(60);
  NimBLEScanResults results = scan->getResults(SCAN_MS, false);

  const NimBLEAdvertisedDevice *band = nullptr;
  for (int i = 0; i < results.getCount(); i++) {
    const NimBLEAdvertisedDevice *device = results.getDevice(i);
    if (isBand(device, address) && (band == nullptr || device->getRSSI() > band->getRSSI())) {
      band = device;
    }
  }
  if (band == nullptr) {
    Serial.printf("Band not found among %d devices (out of range, or connected to the phone?)\n",
                  results.getCount());
  }
  return band;
}

void bandBegin() {
  replies = xQueueCreate(32, sizeof(Frame));
  bigStream = xStreamBufferCreate(BIG_MAX + 256, 1);
  NimBLEDevice::init("");
}

bool bandScan(const char *address, int &rssi) {
  const NimBLEAdvertisedDevice *band = findBand(address);
  rssi = band != nullptr ? band->getRSSI() : 0;
  NimBLEDevice::getScan()->clearResults();
  return band != nullptr;
}

bool bandRead(const char *address, Reading &reading, bool measureBp) {
  aborted = false;
  const NimBLEAdvertisedDevice *band = findBand(address);

  bool ok = false;
  if (band != nullptr) {
    strlcpy(reading.address, band->getAddress().toString().c_str(), sizeof(reading.address));
    reading.rssi = band->getRSSI();
    Serial.printf("Found %s at %d dBm, connecting ...\n", reading.address, reading.rssi);

    NimBLEClient *client = NimBLEDevice::createClient();
    if (client == nullptr) {
      Serial.println("No free Bluetooth client");
    } else {
      client->setConnectTimeout(10000);
      const uint32_t start = millis();
      if (client->connect(band)) {
        ok = queryBand(client, reading, measureBp);
        Serial.printf("Band was busy with us for %lu ms\n", (unsigned long)(millis() - start));
      } else {
        Serial.printf("Connect failed, error %d\n", client->getLastError());
      }
      NimBLEDevice::deleteClient(client);  // also disconnects
    }
  }

  NimBLEDevice::getScan()->clearResults();
  return ok;
}

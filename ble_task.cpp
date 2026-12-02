// Bluetooth runs in a task of its own, so that web pages and the other pollers are
// served during a reading, which can take over a minute. All Bluetooth calls are
// made by that task; jobs and results go through queues.
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include "app.h"

static const uint32_t STACK_BYTES = 10240;

static QueueHandle_t jobs = nullptr;
static QueueHandle_t results = nullptr;
static volatile bool busy = false;  // set by the loop task, cleared by ours

static void work(void *) {
  static BandJob job;
  static BandOutcome outcome;
  for (;;) {
    if (xQueueReceive(jobs, &job, portMAX_DELAY) != pdTRUE) continue;
    outcome = BandOutcome{};
    outcome.job = job;
    outcome.startedMs = millis();
    outcome.startedAt = time(nullptr);
    if (job.kind == TASK_SCAN) {
      outcome.ok = bandScan(job.band, outcome.reading.rssi);
    } else {
      outcome.ok = bandRead(job.band, outcome.reading, job.bp);
    }
    Serial.printf("Bluetooth task: %u bytes of stack never used\n",
                  (unsigned)uxTaskGetStackHighWaterMark(nullptr));
    xQueueOverwrite(results, &outcome);
    busy = false;
  }
}

void bleBegin() {
  bandBegin();
  jobs = xQueueCreate(1, sizeof(BandJob));
  results = xQueueCreate(1, sizeof(BandOutcome));
  xTaskCreate(work, "band", STACK_BYTES, nullptr, 1, nullptr);
}

bool bleBusy() { return busy; }

bool bleStart(const BandJob &job) {
  // A result that has not been taken yet would be lost.
  if (jobs == nullptr || busy || uxQueueMessagesWaiting(results) > 0) return false;
  busy = true;
  if (xQueueSend(jobs, &job, 0) == pdTRUE) return true;
  busy = false;
  return false;
}

bool bleResult(BandOutcome &outcome) {
  return results != nullptr && xQueueReceive(results, &outcome, 0) == pdTRUE;
}

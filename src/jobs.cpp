// Job runner: runs scans and node/pair tests off the web task. Max 2 jobs queued or running,
// finished results stay readable for 60 s.
#include "jobs.h"

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "net.h"
#include "xrpl_client.h"

namespace {

const int kSlots = 8;
const int kMaxActive = 2;
const uint32_t kKeepMs = 60000;
const uint32_t kScanTimeoutMs = 15000;

struct Job {
  bool used = false;
  bool started = false;
  bool done = false;
  int id = 0;
  JobKind kind = JobKind::Scan;
  String a, b;  // TestNode: url, -; TestPair: currency, issuer
  bool flag = false;  // TestNode: insecure
  uint32_t doneMs = 0;
  String result;
};

Job g_jobs[kSlots];
int g_nextId = 1;
SemaphoreHandle_t g_mutex = nullptr;

struct Lock {
  Lock() {
    if (g_mutex) xSemaphoreTake(g_mutex, portMAX_DELAY);
  }
  ~Lock() {
    if (g_mutex) xSemaphoreGive(g_mutex);
  }
};

// Caller holds the lock.
void purgeExpired() {
  uint32_t now = millis();
  for (int i = 0; i < kSlots; i++) {
    Job &j = g_jobs[i];
    if (j.used && j.done && (uint32_t)(now - j.doneMs) > kKeepMs) {
      j = Job();
    }
  }
}

void runScan(String &out) {
  if (!netScanStart()) {
    out = "{\"networks\":[]}";
    return;
  }
  uint32_t t0 = millis();
  String res;
  while (millis() - t0 < kScanTimeoutMs) {
    if (netScanPoll(res)) {
      out = res;
      return;
    }
    vTaskDelay(pdMS_TO_TICKS(200));
  }
  out = "{\"networks\":[]}";
}

void runJob(Job snapshot, String &out) {
  switch (snapshot.kind) {
    case JobKind::Scan:
      runScan(out);
      break;
    case JobKind::TestNode: {
      JsonDocument r;
      xrplTestNode(snapshot.a, snapshot.flag, r);
      serializeJson(r, out);
      break;
    }
    case JobKind::TestPair: {
      JsonDocument r;
      xrplTestPair(snapshot.a, snapshot.b, r);
      serializeJson(r, out);
      break;
    }
  }
}

void jobTask(void *) {
  for (;;) {
    int pick = -1;
    Job snap;
    {
      Lock l;
      purgeExpired();
      int bestId = 0x7fffffff;
      for (int i = 0; i < kSlots; i++) {
        Job &j = g_jobs[i];
        if (j.used && !j.started && !j.done && j.id < bestId) {
          bestId = j.id;
          pick = i;
        }
      }
      if (pick >= 0) {
        g_jobs[pick].started = true;
        snap = g_jobs[pick];
      }
    }
    if (pick < 0) {
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }
    String out;
    runJob(snap, out);
    {
      Lock l;
      Job &j = g_jobs[pick];
      if (j.used && j.id == snap.id) {
        j.result = out;
        j.done = true;
        j.doneMs = millis();
      }
    }
  }
}

}  // namespace

void jobsBegin() {
  if (!g_mutex) g_mutex = xSemaphoreCreateMutex();
  xTaskCreatePinnedToCore(jobTask, "jobs", 10240, nullptr, 1, nullptr, 1);
}

int jobStart(JobKind kind, JsonVariantConst args) {
  Lock l;
  purgeExpired();
  int active = 0;
  for (int i = 0; i < kSlots; i++) {
    if (g_jobs[i].used && !g_jobs[i].done) active++;
  }
  if (active >= kMaxActive) return -1;

  int slot = -1;
  for (int i = 0; i < kSlots; i++) {
    if (!g_jobs[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    // All slots hold finished results: drop the oldest one.
    uint32_t now = millis();
    uint32_t oldestAge = 0;
    for (int i = 0; i < kSlots; i++) {
      uint32_t age = now - g_jobs[i].doneMs;
      if (g_jobs[i].done && (slot < 0 || age > oldestAge)) {
        slot = i;
        oldestAge = age;
      }
    }
    if (slot < 0) return -1;
  }

  Job j;
  j.used = true;
  j.id = g_nextId++;
  j.kind = kind;
  switch (kind) {
    case JobKind::TestNode:
      j.a = args["url"] | "";
      j.flag = args["insecure"] | false;
      break;
    case JobKind::TestPair:
      j.a = args["currency"] | "";
      j.b = args["issuer"] | "";
      break;
    case JobKind::Scan:
      break;
  }
  g_jobs[slot] = j;
  return j.id;
}

bool jobGet(int id, bool &done, String &resultJson) {
  Lock l;
  purgeExpired();
  for (int i = 0; i < kSlots; i++) {
    const Job &j = g_jobs[i];
    if (j.used && j.id == id) {
      done = j.done;
      resultJson = j.done ? j.result : String();
      return true;
    }
  }
  return false;
}

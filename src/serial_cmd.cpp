// UART0 owner: byte router between Improv packets and "XRPT " text lines, plus the line protocol.
#include "serial_cmd.h"

#include <ArduinoJson.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <stdarg.h>

#include "config_store.h"
#include "display_ui.h"
#include "improv.h"
#include "notify.h"
#include "state.h"

#ifndef FW_VERSION
#define FW_VERSION "0.0.0"
#endif

static const size_t kMaxLine = 4000;
static const size_t kMaxImprov = 300;

static SemaphoreHandle_t s_txMtx = nullptr;

void serialWrite(const uint8_t *data, size_t len) {
  if (s_txMtx) xSemaphoreTake(s_txMtx, portMAX_DELAY);
  Serial.write(data, len);
  if (s_txMtx) xSemaphoreGive(s_txMtx);
}

void serialLine(const String &line) {
  String s = line;
  s += '\n';
  serialWrite((const uint8_t *)s.c_str(), s.length());
}

void xlog(const char *fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  serialLine(String("XRPT LOG ") + buf);
}

static uint8_t s_frame[1024];

static void replyFrame() {
  displayFrame(s_frame);
  static const char *hex = "0123456789abcdef";
  String s;
  s.reserve(8 + 2048);
  s = "XRPT OK ";
  for (size_t i = 0; i < sizeof(s_frame); i++) {
    s += hex[s_frame[i] >> 4];
    s += hex[s_frame[i] & 15];
  }
  serialLine(s);
}

static void replySet(const char *json) {
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok || !doc.is<JsonObject>()) {
    serialLine("XRPT ERR [{\"path\":\"\",\"msg\":\"Invalid JSON\"}]");
    return;
  }
  ApplyResult r = configApply(doc.as<JsonVariantConst>());
  if (!r.ok) {
    serialLine(String("XRPT ERR ") + cfgErrorsJson(r.errs).c_str());
    return;
  }
  if (r.reboot) {
    serialLine("XRPT OK SAVED REBOOT");
    scheduleReboot(1500);
  } else {
    serialLine("XRPT OK SAVED");
  }
}

// line has no trailing CR/LF and starts with "XRPT ".
static void handleLine(const char *line) {
  const char *cmd = line + 5;
  if (strcmp(cmd, "PING") == 0) {
    serialLine(String("XRPT OK PONG ") + FW_VERSION);
  } else if (strcmp(cmd, "GET") == 0) {
    serialLine(String("XRPT OK ") + configJsonMasked());
  } else if (strncmp(cmd, "SET ", 4) == 0) {
    replySet(cmd + 4);
  } else if (strcmp(cmd, "STATE") == 0) {
    serialLine(String("XRPT OK ") + stateJson());
  } else if (strcmp(cmd, "FRAME") == 0) {
    replyFrame();
  } else if (strcmp(cmd, "TEST PAYMENT") == 0 || strcmp(cmd, "TEST PRICE") == 0) {
    notifyTest(strcmp(cmd, "TEST PAYMENT") == 0 ? "payment" : "price");
    serialLine("XRPT OK TEST");
  } else if (strcmp(cmd, "DISMISS") == 0) {
    displayAlertDismiss();
    serialLine("XRPT OK DISMISS");
  } else if (strcmp(cmd, "RESET") == 0) {
    configErase();
    serialLine("XRPT OK FACTORY");
    scheduleReboot(500);
  } else {
    serialLine("XRPT ERR UNKNOWN");
  }
}

enum RxMode : uint8_t { RX_IDLE, RX_IMPROV, RX_LINE, RX_DISCARD, RX_DROPLINE };

static char s_buf[kMaxLine + 8];
static size_t s_n = 0;
static RxMode s_rx = RX_IDLE;

static bool isPrefix(const char *magic, size_t magicLen) {
  size_t n = s_n < magicLen ? s_n : magicLen;
  return memcmp(s_buf, magic, n) == 0;
}

static void feed(uint8_t b) {
  switch (s_rx) {
    case RX_DISCARD:
      if (b == '\n') {
        s_rx = RX_IDLE;
        s_n = 0;
      } else if (b == 'I') {
        s_rx = RX_IDLE;
        s_n = 0;
        s_buf[s_n++] = (char)b;
      }
      return;
    case RX_DROPLINE:
      if (b == '\n') {
        s_rx = RX_IDLE;
        s_n = 0;
      }
      return;
    case RX_IDLE: {
      if (s_n == 0 && b == '\n') return;
      s_buf[s_n++] = (char)b;
      if (s_n >= 6 && isPrefix("IMPROV", 6) && memcmp(s_buf, "IMPROV", 6) == 0) {
        s_rx = RX_IMPROV;
        return;
      }
      if (s_n >= 5 && memcmp(s_buf, "XRPT ", 5) == 0) {
        s_rx = RX_LINE;
        return;
      }
      bool keep = (s_n < 6 && isPrefix("IMPROV", 6)) || (s_n < 5 && isPrefix("XRPT ", 5));
      if (!keep) {
        s_n = 0;
        s_rx = RX_DISCARD;
        if (b != '\n') {
          if (b == 'I') {
            s_rx = RX_IDLE;
            s_buf[s_n++] = (char)b;
          }
        } else {
          s_rx = RX_IDLE;
        }
      }
      return;
    }
    case RX_IMPROV: {
      s_buf[s_n++] = (char)b;
      size_t want = improvPacketLength((const uint8_t *)s_buf, s_n);
      if (want != 0 && s_n >= want) {
        improvHandlePacket((const uint8_t *)s_buf, want);
        s_n = 0;
        s_rx = RX_IDLE;
      } else if (s_n >= kMaxImprov) {
        s_n = 0;
        s_rx = RX_DISCARD;
      }
      return;
    }
    case RX_LINE: {
      if (b == '\n') {
        while (s_n > 0 && s_buf[s_n - 1] == '\r') s_n--;
        s_buf[s_n] = 0;
        handleLine(s_buf);
        s_n = 0;
        s_rx = RX_IDLE;
        return;
      }
      if (s_n >= kMaxLine) {
        serialLine("XRPT ERR TOO_LONG");
        s_n = 0;
        s_rx = RX_DROPLINE;
        return;
      }
      s_buf[s_n++] = (char)b;
      return;
    }
  }
}

static void readerTask(void *) {
  uint8_t chunk[128];
  for (;;) {
    int avail = Serial.available();
    if (avail <= 0) {
      vTaskDelay(pdMS_TO_TICKS(5));
      continue;
    }
    if (avail > (int)sizeof(chunk)) avail = sizeof(chunk);
    int got = Serial.readBytes(chunk, avail);
    for (int i = 0; i < got; i++) feed(chunk[i]);
  }
}

void serialBegin() {
  Serial.setRxBufferSize(4096);
  Serial.begin(115200);
  s_txMtx = xSemaphoreCreateMutex();
  xTaskCreatePinnedToCore(readerTask, "serial", 6144, nullptr, 2, nullptr, 1);
}

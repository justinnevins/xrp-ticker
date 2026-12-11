// UART0 owner: reader task with the byte router (Improv vs XRPT lines) and the XRPT line protocol.
#pragma once
#include <Arduino.h>

void serialBegin();  // Serial.setRxBufferSize(4096) + begin(115200) + reader task
// Thread-safe writes (any task).
void serialWrite(const uint8_t *data, size_t len);
void serialLine(const String &line);  // appends "\n"
void xlog(const char *fmt, ...);      // "XRPT LOG <text>"

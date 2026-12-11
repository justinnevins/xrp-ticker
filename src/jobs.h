// Job runner for long work (scan, test-node, test-pair): max 2 jobs, results expire 60 s after done.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

enum class JobKind : uint8_t { Scan, TestNode, TestPair };

void jobsBegin();
// Returns the new job id (>0), or -1 when 2 jobs are already queued or running (HTTP 429).
int jobStart(JobKind kind, JsonVariantConst args);
// Returns false for an unknown or expired id. done=false while running.
bool jobGet(int id, bool &done, String &resultJson);

// Meshtastic broadcast: sends the price line and payment alerts to one private Meshtastic
// channel over the board's LoRa radio. Send only; runs in its own task.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

void meshBegin();
// Queues a payment line (ignored when the channel is off or payments are off). Any task.
void meshPayment(const String &text);
// Queues a test line now. Returns false when no channel is set up.
bool meshTest();
// Adds {"on","ok","msg","freq","sent","last_s","last"} to o for /api/state.
void meshStateJson(JsonObject o);

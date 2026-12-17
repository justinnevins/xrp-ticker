// Meshtastic broadcast: sends the price line and payment alerts to one private Meshtastic
// channel over the board's LoRa radio, plus ticker data frames for display nodes when
// mesh.data_min is set. Send only; runs in its own task.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

void meshBegin();
// Queues a payment line, and a display alert frame (big + sub) when the display feed is on.
// Ignored when the channel is off or payments are off. Any task.
void meshPayment(const String &text, const String &big, const String &sub);
// Queues a test line now. Returns false when no channel is set up.
bool meshTest();
// Adds {"on","ok","msg","freq","sent","last_s","last"} to o for /api/state.
void meshStateJson(JsonObject o);

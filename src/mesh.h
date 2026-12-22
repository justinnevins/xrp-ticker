// Meshtastic broadcast: sends the price line and payment alerts to one private Meshtastic
// channel over the board's LoRa radio, plus ticker data frames for display nodes when
// mesh.data_min is set. With mesh.role "receive" it instead listens for another ticker's data
// frames, fills the price state from them and never transmits. Runs in its own task.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

void meshBegin();
// Queues a payment line, and a display alert frame (big + sub) when the display feed is on.
// Ignored when the channel is off or payments are off. Any task.
void meshPayment(const String &text, const String &big, const String &sub);
// Queues a test line now. Returns false when no channel is set up.
bool meshTest();
struct MeshRxInfo {
  bool ok = false;     // radio is listening
  String msg;          // why not
  float freq = 0;
  uint32_t heard = 0;  // state and alert frames from the channel
  int rssi = 0;        // of the last one, dBm
};
MeshRxInfo meshRxInfo();

// Adds {"on","ok","msg","freq","sent","last_s","last"} to o for /api/state.
void meshStateJson(JsonObject o);

// T114 color screen (240 x 135 ST7789). Everything is drawn to an off-screen canvas and sent
// in one transfer, so the screen never flickers.
#pragma once
#include <stdint.h>

#include <string>
#include <vector>

#include "../ticker_frame.h"

struct Model {
  enum Mode : uint8_t { NoLink, BadLink, Listening, Price } mode = NoLink;
  std::string status;           // NoLink/BadLink/Listening: detail line
  std::string radioText;        // "906.875 MHz  XRP"
  tf::State state;              // last State frame
  uint32_t ageS = 0;            // seconds since that frame
  uint32_t listenS = 0;         // Listening: seconds since the radio came up
  bool stale = false;
  int shown = 0;                // pair index on screen
  enum View : uint8_t { VPrice, VChart, VPairs, VLogo, VStatus, kViews } view = VPrice;  // tap cycles
  uint32_t rxCount = 0;         // Status view: frames from our ticker
  std::vector<float> spark;     // history of the shown pair, oldest first
  bool alertOn = false;
  tf::Alert alert;
  int rssi = 0;
  float battV = 0;              // battery volts, 0 = no reading
  int battPct = -1;             // rough charge, -1 = no reading
  float snr = 0;
};

void screenBegin(bool flip);
void screenFlip(bool flip);
void screenDraw(const Model &m);

// Improv Serial v1 (in-house): packet parser and responses. Bytes arrive from serial_cmd's router.
#pragma once
#include <Arduino.h>

// Feed one complete packet (starting with "IMPROV"). Returns false if malformed.
bool improvHandlePacket(const uint8_t *pkt, size_t len);
// Expected total packet length once the 9-byte header is in, or 0 if not yet known.
size_t improvPacketLength(const uint8_t *buf, size_t have);
void improvLoop();  // finishes pending provisioning (polls netTryStatus) and sends state/result

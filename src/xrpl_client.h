// XRPL WebSocket client task (core 0, 12 KB stack): failover, ledger stream, price rounds,
// AMM, portfolio. Writes node/pairs/portfolio fields of g_state.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

void xrplBegin();  // starts the task; it idles until g_state.mode == Mode::Run and Wi-Fi is up
void xrplReconfigure();  // config changed live (pairs, price source, wallets): reset slots, refetch
// Closes the node connection and keeps it closed until xrplPause(false). Returns once it is
// closed. A board without PSRAM cannot hold it and an update download at the same time.
void xrplPause(bool pause);

// Blocking helpers for the job runner: separate short-lived connection, 8 s timeout.
// test-node result: {"ok":true,"ms":182,"server_state":"full","build":"3.5.0","ledger":108903222}
//                or {"ok":false,"msg":"TLS failed"|"Timed out after 8 s"|"Not an XRPL node"}
void xrplTestNode(const String &url, bool insecure, JsonDocument &result);
// test-pair result: {"ok":true,"bid":..,"ask":..,"amm":..} (missing parts null)
//                or {"ok":false,"msg":"No offers or AMM pool for this pair"|"Node offline"}
void xrplTestPair(const String &currency, const String &issuer, JsonDocument &result);

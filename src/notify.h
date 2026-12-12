// Turns payments and price level crossings into bold screen alerts (display_ui overlay).
#pragma once
#include <Arduino.h>

#include "payment.h"

// Filters (minimum XRP, tokens only when they match a configured pair, duplicates),
// formats and queues the "PAYMENT RECEIVED" overlay. Safe from any task.
void notifyPayment(const payment::Pay &p);

// Queues the price level overlay for pair idx. dir +1 = crossed above, -1 = crossed below.
void notifyLevel(int idx, int dir, double mid);

// Shows a sample alert so the look can be checked: what = "payment" or "price".
bool notifyTest(const String &what);

// PRG button gestures (GPIO 0, active low, non-blocking).
#pragma once
#include <Arduino.h>

void buttonBegin();
void buttonLoop();     // alert on screen: any press closes it; else < 600 ms next view; 600 ms-8 s next pair; >= 3 s overlay; 8 s setup toggle
bool buttonPressed();  // raw state, for the splash reset hold

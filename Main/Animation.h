#pragma once
#include <Arduino.h>
void animationBegin();
void animationSetTilt(float value);
void animationSetConnected(bool state, const uint8_t *mac);
void animationNextTheme();
void animationGesture(int gesture);  // 1=NOD, 2=SHAKE
void animationUpdate();

#pragma once
#include <Arduino.h>
bool espNowBegin();
void espNowUpdate();
bool espNowFriendConnected();
const uint8_t *espNowPeerMac();

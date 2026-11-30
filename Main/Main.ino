// Pixel Clips: one common sketch for both ESP32-S3 chips.
// Arduino-ESP32 3.x/4.0, Arduino_GFX_Library, USB CDC On Boot enabled.
#include <Arduino.h>
#include "ESPNow.h"
#include "TiltSensor.h"
#include "Animation.h"
#include "TaskBLE.h"

constexpr int CLIP_BOOT_GPIO = 0;
constexpr uint32_t LONG_PRESS_MS = 1200;
constexpr uint32_t DEBOUNCE_MS = 35;

void updateButton()
{
  static bool rawPrevious = HIGH, stable = HIGH;
  static uint32_t rawChangedAt = 0, pressedAt = 0, firstClickAt = 0;
  static bool pendingShort = false;
  const uint32_t DOUBLE_CLICK_MS = 360;
  bool raw = digitalRead(CLIP_BOOT_GPIO);
  uint32_t now = millis();
  if (raw != rawPrevious)
  {
    rawChangedAt = now;
    rawPrevious = raw;
  }
  if (now - rawChangedAt >= DEBOUNCE_MS && raw != stable)
  {
    stable = raw;
    if (stable == LOW)
      pressedAt = now;
    else if (now - pressedAt >= LONG_PRESS_MS)
    {
      pendingShort = false;
      Serial.println("Tilt calibration requested; hold head still");
      tiltRequestCalibration();
    }
    else if (pendingShort && now - firstClickAt <= DOUBLE_CLICK_MS)
    {
      pendingShort = false;
      taskToggleView();
    }
    else
    {
      pendingShort = true;
      firstClickAt = now;
    }
  }
  if (pendingShort && stable == HIGH && now - firstClickAt > DOUBLE_CLICK_MS)
  {
    pendingShort = false;
    if (taskViewVisible())
      taskNextPage();
    else
      animationNextTheme();
  }
}

void setup()
{
  Serial.begin(115200);
  delay(800);
  pinMode(CLIP_BOOT_GPIO, INPUT_PULLUP);
  Serial.println("Pixel Clips unified firmware");
  animationBegin();
  if (!tiltBegin())
    Serial.println("WARNING: tilt unavailable; animation continues");
  if (!espNowBegin())
    Serial.println("WARNING: ESP-NOW unavailable; solo animation continues");
  taskBleBegin();
}

void loop()
{
  updateButton();
  espNowUpdate();
  taskBleUpdate();
  animationSetConnected(espNowFriendConnected(), espNowPeerMac());
  animationSetTilt(tiltValue());
  int gesture = tiltTakeGesture();
  if (gesture)
    animationGesture(gesture);
  animationUpdate();
  delay(1);
}

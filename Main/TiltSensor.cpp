// QMI8658 head-pitch/gesture logic derived from uploaded cat.ino and tilt.ino.
#include "TiltSensor.h"
#include <Arduino.h>
#include <Wire.h>
#include <math.h>
// ---- How the clip sits on your head ----
const int FORWARD_AXIS = 1;     // board axis pointing toward your face: 0=X, 1=Y, 2=Z
const float FORWARD_SIGN = 1.0; // 1 or -1 (flip if "tilt forward" reads as backward)
const bool FLIP_LEFT_RIGHT = false;
// ---- Which way the yarn rolls ----
const float TILT_SIGN = 1.0;      // 1: head forward -> yarn rolls right. -1 to flip.
const float TILT_FULL_DEG = 30.0; // head angle (deg) that gives full yarn force
// ---- Gesture tuning ----
const float GESTURE_DPS = 80.0;
const unsigned long SWING_GAP_MS = 400, GESTURE_COOLDOWN_MS = 600;
int I2C_SDA = 47, I2C_SCL = 48;

struct Vec3
{
  float x, y, z;
};
enum Gesture
{
  NO_GESTURE,
  NOD,
  SHAKE
};
Vec3 add(Vec3 a, Vec3 b)
{
  return {a.x + b.x, a.y + b.y, a.z + b.z};
}
Vec3 sub(Vec3 a, Vec3 b)
{
  return {a.x - b.x, a.y - b.y, a.z - b.z};
}
Vec3 scale(Vec3 a, float s)
{
  return {a.x * s, a.y * s, a.z * s};
}
float dot(Vec3 a, Vec3 b)
{
  return a.x * b.x + a.y * b.y + a.z * b.z;
}
float length(Vec3 a)
{
  return sqrt(dot(a, a));
}
Vec3 normalize(Vec3 a)
{
  float l = length(a);
  return l > 1e-6 ? scale(a, 1.0 / l) : a;
}
Vec3 cross(Vec3 a, Vec3 b)
{
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

const uint8_t REG_WHO_AM_I = 0x00, REG_CTRL1 = 0x02, REG_CTRL2 = 0x03, REG_CTRL3 = 0x04, REG_CTRL7 = 0x08, REG_AX_L = 0x35, REG_RESET = 0x60;
const float ACC_LSB_PER_G = 8192.0, GYRO_LSB_PER_DPS = 64.0;
uint8_t imuAddr = 0;

void writeReg(uint8_t reg, uint8_t val)
{
  Wire.beginTransmission(imuAddr);
  Wire.write(reg);
  Wire.write(val);
  Wire.endTransmission();
}
bool readRegs(uint8_t reg, uint8_t *buf, uint8_t len)
{
  Wire.beginTransmission(imuAddr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0)
    return false;
  if (Wire.requestFrom(imuAddr, len) != len)
    return false;
  for (uint8_t i = 0; i < len; i++)
    buf[i] = Wire.read();
  return true;
}
bool findIMU()
{
  const uint8_t addrs[] = {0x6B, 0x6A};
  for (uint8_t a : addrs)
  {
    imuAddr = a;
    uint8_t id = 0;
    if (readRegs(REG_WHO_AM_I, &id, 1) && id == 0x05)
      return true;
  }
  imuAddr = 0;
  return false;
}
bool connectIMU()
{
  Wire.begin(I2C_SDA, I2C_SCL, 400000);
  return findIMU();
}
void setupIMU()
{
  writeReg(REG_RESET, 0xB0);
  delay(20);
  writeReg(REG_CTRL1, 0x40);
  writeReg(REG_CTRL2, 0x15);
  writeReg(REG_CTRL3, 0x55);
  writeReg(REG_CTRL7, 0x03);
  delay(50);
}
bool readIMU(Vec3 &acc, Vec3 &gyro)
{
  uint8_t b[12];
  if (!readRegs(REG_AX_L, b, 12))
    return false;
  acc.x = (int16_t)(b[1] << 8 | b[0]) / ACC_LSB_PER_G;
  acc.y = (int16_t)(b[3] << 8 | b[2]) / ACC_LSB_PER_G;
  acc.z = (int16_t)(b[5] << 8 | b[4]) / ACC_LSB_PER_G;
  gyro.x = (int16_t)(b[7] << 8 | b[6]) / GYRO_LSB_PER_DPS;
  gyro.y = (int16_t)(b[9] << 8 | b[8]) / GYRO_LSB_PER_DPS;
  gyro.z = (int16_t)(b[11] << 8 | b[10]) / GYRO_LSB_PER_DPS;
  return true;
}

Vec3 headUp = {0, 0, 1}, headFwd = {1, 0, 0}, headSide = {0, 1, 0}, gyroBias = {0, 0, 0};
float getPitch(Vec3 acc)
{
  return atan2(-dot(acc, headFwd), dot(acc, headUp)) * RAD_TO_DEG;
} // + = head tipped forward

struct SwingDetector
{
  int lastSign = 0, swings = 0;
  unsigned long lastActive = 0;
  void reset()
  {
    lastSign = 0;
    swings = 0;
  }
  bool update(float rate, unsigned long now)
  {
    if (swings > 0 && now - lastActive > SWING_GAP_MS)
      reset();
    if (fabs(rate) < GESTURE_DPS)
      return false;
    int sign = rate > 0 ? 1 : -1;
    if (sign != lastSign)
    {
      swings++;
      lastSign = sign;
    }
    lastActive = now;
    if (swings >= 4)
    {
      reset();
      return true;
    }
    return false;
  }
};
SwingDetector nodDetector, shakeDetector;
unsigned long lastGestureTime = 0;
Gesture detectGesture(Vec3 gyro)
{
  unsigned long now = millis();
  if (now - lastGestureTime < GESTURE_COOLDOWN_MS)
  {
    nodDetector.reset();
    shakeDetector.reset();
    return NO_GESTURE;
  }
  float nod = dot(gyro, headSide), shake = dot(gyro, headUp);
  bool nodBigger = fabs(nod) > fabs(shake);
  if (nodDetector.update(nodBigger ? nod : 0, now))
  {
    lastGestureTime = now;
    return NOD;
  }
  if (shakeDetector.update(nodBigger ? 0 : shake, now))
  {
    lastGestureTime = now;
    return SHAKE;
  }
  return NO_GESTURE;
}

void calibrate()
{ // current head pose becomes NEUTRAL
  Serial.println("Calibrating in 1 second - hold still...");
  delay(1000);
  Vec3 accSum = {0, 0, 0}, gyroSum = {0, 0, 0};
  int n = 0;
  for (int i = 0; i < 50; i++)
  {
    Vec3 a, g;
    if (readIMU(a, g))
    {
      accSum = add(accSum, a);
      gyroSum = add(gyroSum, g);
      n++;
    }
    delay(10);
  }
  if (n < 10)
  {
    Serial.println("Calibration failed (IMU read errors)");
    return;
  }
  headUp = normalize(scale(accSum, 1.0 / n));
  gyroBias = scale(gyroSum, 1.0 / n);
  Vec3 axis = {0, 0, 0};
  if (FORWARD_AXIS == 0)
    axis.x = FORWARD_SIGN;
  if (FORWARD_AXIS == 1)
    axis.y = FORWARD_SIGN;
  if (FORWARD_AXIS == 2)
    axis.z = FORWARD_SIGN;
  float d = dot(axis, headUp);
  if (fabs(d) > 0.9)
    Serial.println("WARNING: FORWARD_AXIS points almost straight up/down - choose another axis.");
  headFwd = normalize(sub(axis, scale(headUp, d)));
  headSide = cross(headUp, headFwd);
  if (FLIP_LEFT_RIGHT)
    headSide = scale(headSide, -1);
  nodDetector.reset();
  shakeDetector.reset();
  Serial.println("Calibrated.");
}

volatile float tiltOut = 0;
volatile int gestureEvt = 0;
volatile bool calReq = true;
bool imuOk = false;
void imuTask(void *)
{
  float pitchF = 0;
  for (;;)
  {
    if (calReq)
    {
      calReq = false;
      calibrate();
      pitchF = 0;
    }
    Vec3 acc, raw;
    if (readIMU(acc, raw))
    {
      Vec3 gyro = sub(raw, gyroBias);
      pitchF += (getPitch(acc) - pitchF) * 0.15f;                           // smooth out jitter
      tiltOut = constrain(TILT_SIGN * pitchF / TILT_FULL_DEG, -1.0f, 1.0f); // pitch -> -1..+1
      Gesture g = detectGesture(gyro);
      if (g == NOD)
        gestureEvt = 1;
      else if (g == SHAKE)
        gestureEvt = 2;
    }
    vTaskDelay(10 / portTICK_PERIOD_MS);
  }
}
void startIMU()
{
  if (!connectIMU())
  {
    Serial.println("IMU not found - solo animation continues without tilt. Check I2C_SDA / I2C_SCL.");
    return;
  }
  Serial.printf("Found QMI8658 at 0x%02X\n", imuAddr);
  setupIMU();
  imuOk = true;
  if (xTaskCreatePinnedToCore(imuTask, "imu", 4096, NULL, 1, NULL, 0) != pdPASS)
  {
    imuOk = false;
    Serial.println("IMU task creation failed");
  }
}

bool tiltBegin()
{
  startIMU();
  return imuOk;
}
float tiltValue()
{
  return imuOk ? tiltOut : 0.0f;
}
void tiltRequestCalibration()
{
  if (imuOk)
    calReq = true;
}
int tiltTakeGesture()
{
  int event = gestureEvt;
  if (event)
    gestureEvt = 0;
  return event;
}

/* 
  important:
  pitch = value for how far head is tilted forward/back 
  roll = value for how far head is tilted left/right 
*/

/*
  TiltSensor.ino  -  Interactive hair clip: tilt states + head gestures
  Board: Waveshare ESP32-S3 1.9" LCD (QMI8658 IMU)

  WHAT IT DETECTS
    Tilt states (head held at an angle):  NEUTRAL, FORWARD, BACK, LEFT, RIGHT
    * this script currently switches into a new state when dectects tilt held for TILT_HOLD_MS *
    Gestures (quick movements):           NOD (yes), SHAKE (no)

  HOW TO USE
    1. Clip it on, look straight ahead, press and RELEASE the BOOT button.
       After ~1 s it samples for 0.5 s - hold still. That pose becomes NEUTRAL.
    2. Tilt / nod / shake and watch the Serial Monitor.

  FIRST-TIME SETUP (once, for how the clip sits on your head)
    Set OUTPUT_MODE = 1, calibrate, then tilt your head forward and hold.
    - If it says FORWARD: done.
    - If it says BACK: set FORWARD_SIGN = -1.
    - If it says LEFT or RIGHT: FORWARD_AXIS is wrong - try the next axis
      (0 -> 1 -> 2) and repeat.
    - If LEFT/RIGHT are swapped after that: set FLIP_LEFT_RIGHT = true.

  Arduino IDE: Board "ESP32S3 Dev Module", USB CDC On Boot: Enabled, 115200 baud
*/

#include <Wire.h>
#include <math.h>

// ============================================================================
// SETTINGS
// ============================================================================

// ---- How the clip sits on your head (see FIRST-TIME SETUP above) ----
const int   FORWARD_AXIS    = 1;      // board axis pointing toward your face: 0=X, 1=Y, 2=Z
const float FORWARD_SIGN    = 1.0;    // 1 or -1
const bool  FLIP_LEFT_RIGHT = false;

// ---- What to print in serial monitor ----
// 0 = events only ("TILT: LEFT", "GESTURE: NOD")
// 1 = events + live readout 5x/second (good for setup)
// 2 = numbers for Tools > Serial Plotter (good for tuning gestures)
const int OUTPUT_MODE = 1;

// ---- Tilt tuning ----
const float TILT_ENTER_DEG        = 20.0;  // tilt past this to enter a tilt state
const float TILT_EXIT_DEG         = 12.0;  // come back under this to leave it
const unsigned long TILT_HOLD_MS  = 300;   // must hold the new tilt this long
const float STILL_DPS             = 25.0;  // spinning slower than this = "still"

// ---- Gesture tuning ----
const float GESTURE_DPS               = 80.0;  // rotation speed that counts as a swing
const unsigned long SWING_GAP_MS      = 400;   // max pause between the two swings
const unsigned long GESTURE_COOLDOWN_MS = 600; // ignore movement after a gesture

// ---- Pins ----
int I2C_SDA = 47;
int I2C_SCL = 48;
const int BOOT_BUTTON = 0;  // GPIO0, pressed = LOW

// ============================================================================
// Small 3D vector helpers
// ============================================================================
struct Vec3 { float x, y, z; };

// (Declared up here so Arduino's auto-generated function prototypes can see them)
enum Tilt { NEUTRAL, FORWARD, BACK, LEFT, RIGHT };
enum Gesture { NO_GESTURE, NOD, SHAKE };

Vec3  add(Vec3 a, Vec3 b)      { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3  sub(Vec3 a, Vec3 b)      { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3  scale(Vec3 a, float s)   { return {a.x * s, a.y * s, a.z * s}; }
float dot(Vec3 a, Vec3 b)      { return a.x * b.x + a.y * b.y + a.z * b.z; }
float length(Vec3 a)           { return sqrt(dot(a, a)); }
Vec3  normalize(Vec3 a)        { float l = length(a); return l > 1e-6 ? scale(a, 1.0 / l) : a; }
Vec3  cross(Vec3 a, Vec3 b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

// ============================================================================
// QMI8658 IMU
// ============================================================================
const uint8_t REG_WHO_AM_I = 0x00;
const uint8_t REG_CTRL1    = 0x02;
const uint8_t REG_CTRL2    = 0x03;
const uint8_t REG_CTRL3    = 0x04;
const uint8_t REG_CTRL7    = 0x08;
const uint8_t REG_AX_L     = 0x35;
const uint8_t REG_RESET    = 0x60;
const float ACC_LSB_PER_G    = 8192.0;  // +/-4 g
const float GYRO_LSB_PER_DPS = 64.0;    // +/-512 dps

uint8_t imuAddr = 0;

void writeReg(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(imuAddr);
  Wire.write(reg);
  Wire.write(val);
  Wire.endTransmission();
}

bool readRegs(uint8_t reg, uint8_t *buf, uint8_t len) {
  Wire.beginTransmission(imuAddr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(imuAddr, len) != len) return false;
  for (uint8_t i = 0; i < len; i++) buf[i] = Wire.read();
  return true;
}

bool findIMU() {
  const uint8_t addrs[] = {0x6B, 0x6A};
  for (uint8_t a : addrs) {
    imuAddr = a;
    uint8_t id = 0;
    if (readRegs(REG_WHO_AM_I, &id, 1) && id == 0x05) return true;
  }
  imuAddr = 0;
  return false;
}

// bool connectIMU() {
//   const int pairs[][2] = {
//     {I2C_SDA, I2C_SCL}, {48, 47}, {8, 9}, {9, 8}, {17, 18}, {18, 17},
//     {11, 12}, {12, 11}, {1, 2}, {2, 1}, {38, 39}, {39, 38}, {40, 41}, {41, 40}
//   };
//   for (auto &p : pairs) {
//     Wire.end();
//     Wire.begin(p[0], p[1], 400000);
//     if (findIMU()) { I2C_SDA = p[0]; I2C_SCL = p[1]; return true; }
//   }
//   return false;
// }

bool connectIMU() {
  Wire.begin(47, 48, 400000);
  return findIMU();
}

void setupIMU() {
  writeReg(REG_RESET, 0xB0);  delay(20);
  writeReg(REG_CTRL1, 0x40);  // auto-increment
  writeReg(REG_CTRL2, 0x15);  // accel +/-4 g, ~250 Hz
  writeReg(REG_CTRL3, 0x55);  // gyro +/-512 dps, ~250 Hz
  writeReg(REG_CTRL7, 0x03);  // enable both
  delay(50);
}

// accel in g, gyro in deg/s (raw, before bias correction)
bool readIMU(Vec3 &acc, Vec3 &gyro) {
  uint8_t b[12];
  if (!readRegs(REG_AX_L, b, 12)) return false;
  acc.x  = (int16_t)(b[1]  << 8 | b[0])  / ACC_LSB_PER_G;
  acc.y  = (int16_t)(b[3]  << 8 | b[2])  / ACC_LSB_PER_G;
  acc.z  = (int16_t)(b[5]  << 8 | b[4])  / ACC_LSB_PER_G;
  gyro.x = (int16_t)(b[7]  << 8 | b[6])  / GYRO_LSB_PER_DPS;
  gyro.y = (int16_t)(b[9]  << 8 | b[8])  / GYRO_LSB_PER_DPS;
  gyro.z = (int16_t)(b[11] << 8 | b[10]) / GYRO_LSB_PER_DPS;
  return true;
}

// ============================================================================
// Head axes (set by calibration) - expressed in the board's X/Y/Z
// ============================================================================
Vec3 headUp   = {0, 0, 1};  // top of your head
Vec3 headFwd  = {1, 0, 0};  // toward your face
Vec3 headSide = {0, 1, 0};  // toward your left ear
Vec3 gyroBias = {0, 0, 0};  // gyro reading when perfectly still

// ============================================================================
// Tilt states
// ============================================================================

// with  USB-C towards face

const char *TILT_NAMES[] = {"NEUTRAL", "FORWARD", "BACK", "LEFT", "RIGHT"};

Tilt tiltState = NEUTRAL;
Tilt tiltCandidate = NEUTRAL;
unsigned long tiltCandidateSince = 0;

// + = head tipped forward, - = back
float getPitch(Vec3 acc) {
  return atan2(-dot(acc, headFwd), dot(acc, headUp)) * RAD_TO_DEG;
}
// + = right ear down, - = left ear down
float getRoll(Vec3 acc) {
  return atan2(dot(acc, headSide), dot(acc, headUp)) * RAD_TO_DEG;
}

// Which tilt the current angles point to (with hysteresis around the current state)
Tilt classifyTilt(float pitch, float roll) {
  // Stay in the current tilt until clearly back under the exit angle
  if (tiltState == FORWARD && pitch >  TILT_EXIT_DEG) return FORWARD;
  if (tiltState == BACK    && pitch < -TILT_EXIT_DEG) return BACK;
  if (tiltState == RIGHT   && roll  >  TILT_EXIT_DEG) return RIGHT;
  if (tiltState == LEFT    && roll  < -TILT_EXIT_DEG) return LEFT;

  // Otherwise use the larger of the two angles
  if (fabs(pitch) >= fabs(roll)) {
    if (pitch >  TILT_ENTER_DEG) return FORWARD;
    if (pitch < -TILT_ENTER_DEG) return BACK;
  } else {
    if (roll >  TILT_ENTER_DEG) return RIGHT;
    if (roll < -TILT_ENTER_DEG) return LEFT;
  }
  return NEUTRAL;
}

// Returns true when tiltState changes. A new tilt must be held still for TILT_HOLD_MS.
bool updateTilt(float pitch, float roll, bool still) {
  unsigned long now = millis();
  Tilt want = classifyTilt(pitch, roll);

  if (want == tiltState) { tiltCandidate = tiltState; return false; }
  if (want != tiltCandidate || !still) { tiltCandidate = want; tiltCandidateSince = now; }

  if (still && now - tiltCandidateSince >= TILT_HOLD_MS) {
    tiltState = want;
    return true;
  }
  return false;
}

// ============================================================================
// Gestures
// A gesture = rotation one way, then quickly the other way (e.g. nod down + up).
// ============================================================================
struct SwingDetector {
  int lastSign = 0;               // direction of the last swing (+1 / -1)
  int swings = 0;                 // swings in a row
  unsigned long lastActive = 0;   // last time rotation was above threshold

  void reset() { lastSign = 0; swings = 0; }

  // Feed a rotation rate (deg/s). Returns true when a back-and-forth is done.
  bool update(float rate, unsigned long now) {
    if (swings > 0 && now - lastActive > SWING_GAP_MS) reset();  // too slow, start over
    if (fabs(rate) < GESTURE_DPS) return false;

    int sign = rate > 0 ? 1 : -1;
    if (sign != lastSign) { swings++; lastSign = sign; }
    lastActive = now;

    if (swings >= 4) { reset(); return true; }
    return false;
  }
};

SwingDetector nodDetector, shakeDetector;
unsigned long lastGestureTime = 0;

float nodRate(Vec3 gyro)   { return dot(gyro, headSide); }  // rotating forward/back
float shakeRate(Vec3 gyro) { return dot(gyro, headUp); }    // turning left/right

Gesture detectGesture(Vec3 gyro) {
  unsigned long now = millis();
  if (now - lastGestureTime < GESTURE_COOLDOWN_MS) {
    nodDetector.reset();
    shakeDetector.reset();
    return NO_GESTURE;
  }

  float nod = nodRate(gyro);
  float shake = shakeRate(gyro);
  bool nodBigger = fabs(nod) > fabs(shake);  // only count the dominant motion

  if (nodDetector.update(nodBigger ? nod : 0, now)) {
    lastGestureTime = now;
    return NOD;
  }
  if (shakeDetector.update(nodBigger ? 0 : shake, now)) {
    lastGestureTime = now;
    return SHAKE;
  }
  return NO_GESTURE;
}

// ============================================================================
// Calibration: current pose becomes NEUTRAL
// ============================================================================
void calibrate() {
  if (OUTPUT_MODE != 2) Serial.println("Calibrating in 1 second - hold still...");
  delay(1000);  // let the button-press wobble settle

  Vec3 accSum = {0, 0, 0}, gyroSum = {0, 0, 0};
  int n = 0;
  for (int i = 0; i < 50; i++) {  // ~0.5 s of samples
    Vec3 a, g;
    if (readIMU(a, g)) { accSum = add(accSum, a); gyroSum = add(gyroSum, g); n++; }
    delay(10);
  }
  if (n < 10) { Serial.println("Calibration failed (IMU read errors)"); return; }

  headUp   = normalize(scale(accSum, 1.0 / n));
  gyroBias = scale(gyroSum, 1.0 / n);

  // Forward = chosen board axis, straightened to be exactly 90 deg from "up"
  Vec3 axis = {0, 0, 0};
  if (FORWARD_AXIS == 0) axis.x = FORWARD_SIGN;
  if (FORWARD_AXIS == 1) axis.y = FORWARD_SIGN;
  if (FORWARD_AXIS == 2) axis.z = FORWARD_SIGN;
  float d = dot(axis, headUp);
  if (fabs(d) > 0.9) {
    Serial.println("WARNING: FORWARD_AXIS points almost straight up/down - choose another axis.");
  }
  headFwd  = normalize(sub(axis, scale(headUp, d)));
  headSide = cross(headUp, headFwd);  // points to your left ear
  if (FLIP_LEFT_RIGHT) headSide = scale(headSide, -1);

  // Start fresh
  tiltState = tiltCandidate = NEUTRAL;
  nodDetector.reset();
  shakeDetector.reset();

  if (OUTPUT_MODE != 2) {
    Serial.printf("Calibrated. up=(%.2f, %.2f, %.2f)  gyro bias=(%.1f, %.1f, %.1f)\n",
                  headUp.x, headUp.y, headUp.z, gyroBias.x, gyroBias.y, gyroBias.z);
  }
}

// ============================================================================
// Arduino
// ============================================================================
void setup() {
  Serial.begin(115200);
  delay(1500);
  pinMode(BOOT_BUTTON, INPUT_PULLUP);

  if (!connectIMU()) {
    while (true) {
      Serial.println("IMU not found! Check I2C pins in the schematic and set I2C_SDA / I2C_SCL.");
      delay(2000);
    }
  }
  Serial.printf("Found QMI8658 at 0x%02X (SDA=GPIO%d, SCL=GPIO%d)\n", imuAddr, I2C_SDA, I2C_SCL);
  setupIMU();

  calibrate();  // rough start-up calibration
  Serial.println("Clip it on, look straight ahead, then press BOOT to calibrate.");
}

void loop() {
  Vec3 acc, rawGyro;
  if (!readIMU(acc, rawGyro)) {
    Serial.println("Read failed");
    delay(200);
    return;
  }
  Vec3 gyro = sub(rawGyro, gyroBias);

  // ---- BOOT button -> recalibrate ----
  static bool lastButton = HIGH;
  bool button = digitalRead(BOOT_BUTTON);
  if (button == LOW && lastButton == HIGH) {
    calibrate();
    lastButton = digitalRead(BOOT_BUTTON);
    return;
  }
  lastButton = button;

  // ---- Work out the state ----
  float pitch = getPitch(acc);
  float roll  = getRoll(acc);
  float spin  = length(gyro);
  bool  still = spin < STILL_DPS;

  bool    tiltChanged = updateTilt(pitch, roll, still);
  Gesture gesture     = detectGesture(gyro);

  // ---- React / print ----
  // (This is where you'd trigger animations on the screen, LEDs, etc.)
  if (OUTPUT_MODE == 2) {
    int event = gesture == NOD ? 100 : gesture == SHAKE ? -100 : 0;
    Serial.printf("pitch:%.1f,roll:%.1f,nodRate:%.1f,shakeRate:%.1f,gesture:%d\n",
                  pitch, roll, nodRate(gyro), shakeRate(gyro), event);
  } else {
    if (tiltChanged)        Serial.printf("TILT: %s\n", TILT_NAMES[tiltState]);
    if (gesture == NOD)     Serial.println("GESTURE: NOD (yes)");
    if (gesture == SHAKE)   Serial.println("GESTURE: SHAKE (no)");

    static unsigned long lastPrint = 0;
    if (OUTPUT_MODE == 1 && millis() - lastPrint > 200) {
      lastPrint = millis();
      Serial.printf("  pitch:%6.1f  roll:%6.1f  nod:%7.1f  shake:%7.1f  spin:%6.1f  [%s]\n",
                    pitch, roll, nodRate(gyro), shakeRate(gyro), spin, TILT_NAMES[tiltState]);
    }
  }

  delay(10);  // ~100 checks per second
}

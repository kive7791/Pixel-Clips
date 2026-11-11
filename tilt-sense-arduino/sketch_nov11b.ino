/*
  TiltSensor.ino
  Reads the onboard QMI8658 IMU (accelerometer + gyroscope) on the Waveshare
  ESP32-S3 1.9" LCD board and detects the hair clip's "initial state":
  standing upright (like a TV on a wall) and held still.

  How it works:
    - The accelerometer tells us which way gravity points  -> orientation
    - The gyroscope tells us if the clip is rotating        -> "is it still?"
    - We compare gravity's direction to a saved "upright" direction. If the angle
      between them is small, and the clip is still, it's in the initial state.

  Teaching it the upright position:
    Hold the clip the way you want "initial state" to be, keep it still, and
    press the BOOT button. The position is saved to flash and survives reboots.
    Until you do that, it uses a simple default: "screen is vertical".

  Arduino IDE settings:
    Board: "ESP32S3 Dev Module" (esp32 by Espressif, v3.0.7+)
    USB CDC On Boot: Enabled     Serial Monitor: 115200 baud
*/

#include <Wire.h>
#include <Preferences.h>

// ---- Tuning knobs -----------------------------------------------------------
const float ENTER_ANGLE  = 15.0;  // within this many degrees of upright -> enter initial state
const float EXIT_ANGLE   = 25.0;  // must tilt past this to leave (gap stops flickering)
const float STILL_DPS    = 20.0;  // rotating slower than this (deg/s) counts as "still"
const unsigned long HOLD_MS = 500; // must be upright + still this long to count

// ---- Pins -------------------------------------------------------------------
int I2C_SDA = 47;
int I2C_SCL = 48;
const int BOOT_BUTTON = 0;  // the BOOT button on the board (GPIO0, pressed = LOW)

// ---- QMI8658 registers --------------------------------------------------------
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
Preferences prefs;

// Saved "upright" gravity direction (unit vector). hasRef = false -> use default rule.
float refX = 0, refY = 0, refZ = 0;
bool hasRef = false;

// ============================================================================
// IMU low-level
// ============================================================================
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

bool connectIMU() {
  const int pairs[][2] = {
    {I2C_SDA, I2C_SCL}, {48, 47}, {8, 9}, {9, 8}, {17, 18}, {18, 17},
    {11, 12}, {12, 11}, {1, 2}, {2, 1}, {38, 39}, {39, 38}, {40, 41}, {41, 40}
  };
  for (auto &p : pairs) {
    Wire.end();
    Wire.begin(p[0], p[1], 400000);
    if (findIMU()) { I2C_SDA = p[0]; I2C_SCL = p[1]; return true; }
  }
  return false;
}

void setupIMU() {
  writeReg(REG_RESET, 0xB0);  delay(20);
  writeReg(REG_CTRL1, 0x40);  // auto-increment
  writeReg(REG_CTRL2, 0x15);  // accel +/-4 g, ~250 Hz
  writeReg(REG_CTRL3, 0x55);  // gyro +/-512 dps, ~250 Hz
  writeReg(REG_CTRL7, 0x03);  // enable both
  delay(50);
}

// Reads accel (g) and gyro (deg/s). Returns false on I2C error.
bool readIMU(float &ax, float &ay, float &az, float &gx, float &gy, float &gz) {
  uint8_t b[12];
  if (!readRegs(REG_AX_L, b, 12)) return false;
  ax = (int16_t)(b[1]  << 8 | b[0])  / ACC_LSB_PER_G;
  ay = (int16_t)(b[3]  << 8 | b[2])  / ACC_LSB_PER_G;
  az = (int16_t)(b[5]  << 8 | b[4])  / ACC_LSB_PER_G;
  gx = (int16_t)(b[7]  << 8 | b[6])  / GYRO_LSB_PER_DPS;
  gy = (int16_t)(b[9]  << 8 | b[8])  / GYRO_LSB_PER_DPS;
  gz = (int16_t)(b[11] << 8 | b[10]) / GYRO_LSB_PER_DPS;
  return true;
}

// ============================================================================
// Initial-state detection
// ============================================================================

// Angle (degrees) between current gravity and the "upright" position.
float angleFromUpright(float ax, float ay, float az) {
  float mag = sqrt(ax * ax + ay * ay + az * az);
  if (mag < 0.1) return 180;  // free-fall / bad reading
  ax /= mag; ay /= mag; az /= mag;

  if (hasRef) {
    // Angle between two unit vectors = acos(dot product)
    float dot = ax * refX + ay * refY + az * refZ;
    dot = constrain(dot, -1.0f, 1.0f);
    return acos(dot) * 180.0 / PI;
  }
  // Default rule: "screen is vertical" = gravity lies in the screen's plane,
  // i.e. Z is ~0. This measures how far the screen is tipped away from vertical.
  return asin(fabs(az)) * 180.0 / PI;
}

// Call every loop. Returns true while the clip is in its initial state.
bool isInitialState(float ax, float ay, float az, float gx, float gy, float gz) {
  static bool inState = false;
  static unsigned long candidateSince = 0;

  float angle    = angleFromUpright(ax, ay, az);
  float rotation = sqrt(gx * gx + gy * gy + gz * gz);  // total spin speed
  bool still     = rotation < STILL_DPS;

  if (!inState) {
    // Must be upright AND still for HOLD_MS in a row before we say "yes"
    if (angle < ENTER_ANGLE && still) {
      if (candidateSince == 0) candidateSince = millis();
      if (millis() - candidateSince >= HOLD_MS) inState = true;
    } else {
      candidateSince = 0;
    }
  } else {
    // Once in the state, only leave after a clear tilt
    if (angle > EXIT_ANGLE) { inState = false; candidateSince = 0; }
  }
  return inState;
}

// Save the current orientation as "upright" (called when BOOT is pressed).
void saveReference(float ax, float ay, float az) {
  float mag = sqrt(ax * ax + ay * ay + az * az);
  if (mag < 0.5) return;
  refX = ax / mag; refY = ay / mag; refZ = az / mag;
  hasRef = true;
  prefs.putFloat("x", refX);
  prefs.putFloat("y", refY);
  prefs.putFloat("z", refZ);
  prefs.putBool("has", true);
  Serial.printf(">>> Saved upright position: (%.2f, %.2f, %.2f)\n", refX, refY, refZ);
}

// ============================================================================
// Arduino
// ============================================================================
void setup() {
  Serial.begin(115200);
  delay(1500);
  pinMode(BOOT_BUTTON, INPUT_PULLUP);

  // Load a previously saved upright position, if any
  prefs.begin("hairclip", false);
  hasRef = prefs.getBool("has", false);
  if (hasRef) {
    refX = prefs.getFloat("x", 0);
    refY = prefs.getFloat("y", 0);
    refZ = prefs.getFloat("z", 0);
    Serial.printf("Loaded saved upright position: (%.2f, %.2f, %.2f)\n", refX, refY, refZ);
  } else {
    Serial.println("No saved position - using default 'screen vertical' rule.");
    Serial.println("Hold the clip upright & still, then press BOOT to save it.");
  }

  if (!connectIMU()) {
    while (true) {
      Serial.println("IMU not found! Check I2C pins in the schematic and set I2C_SDA / I2C_SCL.");
      delay(2000);
    }
  }
  Serial.printf("Found QMI8658 at 0x%02X (SDA=GPIO%d, SCL=GPIO%d)\n", imuAddr, I2C_SDA, I2C_SCL);
  setupIMU();
}

void loop() {
  float ax, ay, az, gx, gy, gz;
  if (!readIMU(ax, ay, az, gx, gy, gz)) {
    Serial.println("Read failed");
    delay(200);
    return;
  }

  // BOOT button pressed -> save this orientation as "upright"
  static bool lastButton = HIGH;
  bool button = digitalRead(BOOT_BUTTON);
  if (button == LOW && lastButton == HIGH) saveReference(ax, ay, az);
  lastButton = button;

  bool initial = isInitialState(ax, ay, az, gx, gy, gz);

  // Announce changes
  static bool lastInitial = false;
  if (initial != lastInitial) {
    Serial.println(initial ? "=== INITIAL STATE: upright ===" : "=== left initial state ===");
    lastInitial = initial;
  }

  // Live readout (5x per second)
  static unsigned long lastPrint = 0;
  if (millis() - lastPrint > 200) {
    lastPrint = millis();
    Serial.printf("Accel X:%5.2f Y:%5.2f Z:%5.2f | spin:%6.1f dps | off-upright:%5.1f deg | %s\n",
                  ax, ay, az, sqrt(gx * gx + gy * gy + gz * gz),
                  angleFromUpright(ax, ay, az), initial ? "INITIAL" : "-");
  }

  delay(20);  // ~50 checks per second
}


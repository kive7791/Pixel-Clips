// Tilt calico cat + yarn hairclip with "friend" mode. ESP32-S3 1.9" 170x320 ST7789, Arduino_GFX.
// Flash this SAME sketch on both clips. When they come close (ESP-NOW signal strength), the yarn pops away,
// a heart appears, a visiting cat (different coat) walks on, and they lie down side by side. Tilt is ignored
// while connected. When they separate, the visitor leaves and the yarn comes back.
// Needs Arduino-ESP32 core 3.x. Keep cat_frames.h in the same folder.
//
// MOTION: the yarn is driven by the QMI8658 IMU's forward/back head pitch (from TiltSensor.ino).
//   BOOT short press = next color theme.  BOOT long press (>1.2 s, then hold still) = recalibrate "neutral".
//   Head NOD = cat gets happy (pounce + hearts).  Head SHAKE = next color theme.
//   First-time setup: see FORWARD_AXIS / FORWARD_SIGN / TILT_SIGN below.
#include <Arduino_GFX_Library.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <Wire.h>
#include <math.h>
#include "cat_frames.h"
#define BTN_PIN 0      // BOOT button: cycle color theme
#define NEAR_DBM -60   // connect when smoothed signal is stronger than this (roughly arm's length)
#define FAR_DBM  -72   // disconnect when weaker than this (gap = hysteresis). Tune on your hardware!
#define MAGIC 0xCA7C
#define W 80
#define H 42
#define S 4
#define C(r,g,b) ((((r)&0xF8)<<8)|(((g)&0xFC)<<3)|((b)>>3))

// ---- Display (Waveshare ESP32-S3-LCD-1.9, ST7789V2 170x320 over SPI) ----
#define PINSET 2          // 1 = pins from Waveshare's Arduino demo (try this first). 2 = alternate set, if the screen stays black.
#define LCD_IPS false     // if colors look inverted (black<->white), change to true
#define LCD_BL  -1        // backlight GPIO if your board needs one (Waveshare's demo uses none)
#if PINSET == 1
  #define LCD_DC 6
  #define LCD_CS 7
  #define LCD_SCK 5
  #define LCD_MOSI 4
  #define LCD_RST 14
#else
  #define LCD_DC 11
  #define LCD_CS 12
  #define LCD_SCK 10
  #define LCD_MOSI 13
  #define LCD_RST 9
#endif
Arduino_DataBus *bus = new Arduino_HWSPI(LCD_DC, LCD_CS, LCD_SCK, LCD_MOSI);
Arduino_GFX *gfx = new Arduino_ST7789(bus, LCD_RST, 0 /*rotation*/, LCD_IPS, 170, 320, 35, 0, 35, 0);

#define STRIP 6   // scene rows drawn per transfer (6 rows x 4 = 24 screen rows)
uint16_t fb[W * H], strip[W * S * S * STRIP];



// ---- THE ONLY MOTION INPUT: set from your IMU, -1 (tilt left) .. +1 (tilt right) ----
float tilt = 0;

// Types used in function signatures must be defined BEFORE the first function in the file
// (the Arduino build inserts auto-generated prototypes there).
enum { IDLE, WALK, PLAY, LAYDOWN, LAYING, GETUP };
enum { SOLO, TOGETHER, LEAVE };
struct Actor { float x; int dir, st, fi, ft; };

// ============================================================================
// IMU (QMI8658) - from TiltSensor.ino. Runs in its own task on core 0 at ~100 Hz and
// publishes `tiltOut` (-1..+1, forward/back head pitch) and `gestureEvt` (1 = NOD, 2 = SHAKE).
// ============================================================================
// ---- How the clip sits on your head ----
const int   FORWARD_AXIS    = 1;      // board axis pointing toward your face: 0=X, 1=Y, 2=Z
const float FORWARD_SIGN    = 1.0;    // 1 or -1 (flip if "tilt forward" reads as backward)
const bool  FLIP_LEFT_RIGHT = false;
// ---- Which way the yarn rolls ----
const float TILT_SIGN     = 1.0;      // 1: head forward -> yarn rolls right. -1 to flip.
const float TILT_FULL_DEG = 30.0;     // head angle (deg) that gives full yarn force
// ---- Gesture tuning ----
const float GESTURE_DPS = 80.0;
const unsigned long SWING_GAP_MS = 400, GESTURE_COOLDOWN_MS = 600;
int I2C_SDA = 47, I2C_SCL = 48;

struct Vec3 { float x, y, z; };
enum Gesture { NO_GESTURE, NOD, SHAKE };
Vec3  add(Vec3 a, Vec3 b)    { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3  sub(Vec3 a, Vec3 b)    { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3  scale(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float dot(Vec3 a, Vec3 b)    { return a.x * b.x + a.y * b.y + a.z * b.z; }
float length(Vec3 a)         { return sqrt(dot(a, a)); }
Vec3  normalize(Vec3 a)      { float l = length(a); return l > 1e-6 ? scale(a, 1.0 / l) : a; }
Vec3  cross(Vec3 a, Vec3 b)  { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

const uint8_t REG_WHO_AM_I = 0x00, REG_CTRL1 = 0x02, REG_CTRL2 = 0x03, REG_CTRL3 = 0x04, REG_CTRL7 = 0x08, REG_AX_L = 0x35, REG_RESET = 0x60;
const float ACC_LSB_PER_G = 8192.0, GYRO_LSB_PER_DPS = 64.0;
uint8_t imuAddr = 0;

void writeReg(uint8_t reg, uint8_t val) { Wire.beginTransmission(imuAddr); Wire.write(reg); Wire.write(val); Wire.endTransmission(); }
bool readRegs(uint8_t reg, uint8_t *buf, uint8_t len) {
  Wire.beginTransmission(imuAddr); Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(imuAddr, len) != len) return false;
  for (uint8_t i = 0; i < len; i++) buf[i] = Wire.read();
  return true;
}
bool findIMU() {
  const uint8_t addrs[] = {0x6B, 0x6A};
  for (uint8_t a : addrs) { imuAddr = a; uint8_t id = 0; if (readRegs(REG_WHO_AM_I, &id, 1) && id == 0x05) return true; }
  imuAddr = 0; return false;
}
bool connectIMU() { Wire.begin(I2C_SDA, I2C_SCL, 400000); return findIMU(); }
void setupIMU() {
  writeReg(REG_RESET, 0xB0); delay(20);
  writeReg(REG_CTRL1, 0x40); writeReg(REG_CTRL2, 0x15); writeReg(REG_CTRL3, 0x55); writeReg(REG_CTRL7, 0x03);
  delay(50);
}
bool readIMU(Vec3 &acc, Vec3 &gyro) {
  uint8_t b[12]; if (!readRegs(REG_AX_L, b, 12)) return false;
  acc.x  = (int16_t)(b[1] << 8 | b[0]) / ACC_LSB_PER_G;  acc.y  = (int16_t)(b[3] << 8 | b[2]) / ACC_LSB_PER_G;  acc.z  = (int16_t)(b[5] << 8 | b[4]) / ACC_LSB_PER_G;
  gyro.x = (int16_t)(b[7] << 8 | b[6]) / GYRO_LSB_PER_DPS; gyro.y = (int16_t)(b[9] << 8 | b[8]) / GYRO_LSB_PER_DPS; gyro.z = (int16_t)(b[11] << 8 | b[10]) / GYRO_LSB_PER_DPS;
  return true;
}

Vec3 headUp = {0, 0, 1}, headFwd = {1, 0, 0}, headSide = {0, 1, 0}, gyroBias = {0, 0, 0};
float getPitch(Vec3 acc) { return atan2(-dot(acc, headFwd), dot(acc, headUp)) * RAD_TO_DEG; }   // + = head tipped forward

struct SwingDetector {
  int lastSign = 0, swings = 0; unsigned long lastActive = 0;
  void reset() { lastSign = 0; swings = 0; }
  bool update(float rate, unsigned long now) {
    if (swings > 0 && now - lastActive > SWING_GAP_MS) reset();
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
Gesture detectGesture(Vec3 gyro) {
  unsigned long now = millis();
  if (now - lastGestureTime < GESTURE_COOLDOWN_MS) { nodDetector.reset(); shakeDetector.reset(); return NO_GESTURE; }
  float nod = dot(gyro, headSide), shake = dot(gyro, headUp);
  bool nodBigger = fabs(nod) > fabs(shake);
  if (nodDetector.update(nodBigger ? nod : 0, now)) { lastGestureTime = now; return NOD; }
  if (shakeDetector.update(nodBigger ? 0 : shake, now)) { lastGestureTime = now; return SHAKE; }
  return NO_GESTURE;
}

void calibrate() {   // current head pose becomes NEUTRAL
  Serial.println("Calibrating in 1 second - hold still...");
  delay(1000);
  Vec3 accSum = {0, 0, 0}, gyroSum = {0, 0, 0}; int n = 0;
  for (int i = 0; i < 50; i++) { Vec3 a, g; if (readIMU(a, g)) { accSum = add(accSum, a); gyroSum = add(gyroSum, g); n++; } delay(10); }
  if (n < 10) { Serial.println("Calibration failed (IMU read errors)"); return; }
  headUp = normalize(scale(accSum, 1.0 / n)); gyroBias = scale(gyroSum, 1.0 / n);
  Vec3 axis = {0, 0, 0};
  if (FORWARD_AXIS == 0) axis.x = FORWARD_SIGN; if (FORWARD_AXIS == 1) axis.y = FORWARD_SIGN; if (FORWARD_AXIS == 2) axis.z = FORWARD_SIGN;
  float d = dot(axis, headUp);
  if (fabs(d) > 0.9) Serial.println("WARNING: FORWARD_AXIS points almost straight up/down - choose another axis.");
  headFwd = normalize(sub(axis, scale(headUp, d))); headSide = cross(headUp, headFwd);
  if (FLIP_LEFT_RIGHT) headSide = scale(headSide, -1);
  nodDetector.reset(); shakeDetector.reset();
  Serial.println("Calibrated.");
}

volatile float tiltOut = 0; volatile int gestureEvt = 0; volatile bool calReq = true; bool imuOk = false;
void imuTask(void*) {
  float pitchF = 0;
  for (;;) {
    if (calReq) { calReq = false; calibrate(); pitchF = 0; }
    Vec3 acc, raw;
    if (readIMU(acc, raw)) {
      Vec3 gyro = sub(raw, gyroBias);
      pitchF += (getPitch(acc) - pitchF) * 0.15f;                                  // smooth out jitter
      tiltOut = constrain(TILT_SIGN * pitchF / TILT_FULL_DEG, -1.0f, 1.0f);         // pitch -> -1..+1
      Gesture g = detectGesture(gyro);
      if (g == NOD) gestureEvt = 1; else if (g == SHAKE) gestureEvt = 2;
    }
    vTaskDelay(10 / portTICK_PERIOD_MS);
  }
}
void startIMU() {
  if (!connectIMU()) { Serial.println("IMU not found - running demo tilt instead. Check I2C_SDA / I2C_SCL."); return; }
  Serial.printf("Found QMI8658 at 0x%02X\n", imuAddr);
  setupIMU(); imuOk = true;
  xTaskCreatePinnedToCore(imuTask, "imu", 4096, NULL, 1, NULL, 0);
}

// ---- Color themes: background + complementary yarn. Add rows for more. ----
struct Theme { const char* name; uint8_t wall[3], border[3], yarn[3]; };
const Theme THEMES[] = {
  {"Midnight",    {52,60,104},   {150,160,210}, {110,220,200}},
  {"Cocoa Blush", {152,108,82},  {240,216,190}, {255,140,178}},
  {"Sky Meadow",  {138,200,238}, {236,248,255}, {120,208,100}},
  {"Grape Soda",  {128,98,182},  {226,214,244}, {255,150,60}},
};
const int NTHEMES = sizeof(THEMES) / sizeof(THEMES[0]);
int theme = 0;
Preferences prefs;
const uint16_t HEART = C(225,60,95), HEARTHI = C(255,190,205);
uint16_t WALL, BASEB, FLOOR, PLANK, CREAM, YB, YD, YH, YO, THR;
uint16_t mx(const uint8_t* c, float k) { return C((int)(c[0] * k), (int)(c[1] * k), (int)(c[2] * k)); }
uint16_t lt(const uint8_t* c, float k) { return C((int)(c[0] + (255 - c[0]) * k), (int)(c[1] + (255 - c[1]) * k), (int)(c[2] + (255 - c[2]) * k)); }
void setTheme(int i) {
  theme = i % NTHEMES; const Theme& T = THEMES[theme];
  WALL = mx(T.wall, 1); FLOOR = mx(T.wall, .93f); BASEB = PLANK = mx(T.wall, .85f); CREAM = mx(T.border, 1);
  YB = mx(T.yarn, 1); YD = mx(T.yarn, .68f); YH = lt(T.yarn, .55f); YO = mx(T.yarn, .45f); THR = lt(T.yarn, .28f);
}

// ---- Visiting cat coats (recolors of the calico sprite: palette slots 2..8). Picked from the peer's MAC. ----
const uint8_t COATS[3][7][3] = {
  {{246,176,96},{230,148,66},{204,120,48},{160,88,36},{128,66,28},{255,218,160},{240,190,124}},      // ginger
  {{176,188,206},{148,160,180},{120,132,154},{84,94,116},{64,72,92},{210,218,232},{188,198,216}},    // blue-gray
  {{246,232,208},{226,208,178},{196,174,146},{112,80,62},{86,60,46},{210,176,140},{188,150,114}}};   // siamese
uint16_t VPAL[10];
void makeVisPal(int v) {
  for (int i = 0; i < 10; i++) VPAL[i] = CAT_PAL[i];
  for (int i = 0; i < 7; i++) VPAL[2 + i] = C(COATS[v][i][0], COATS[v][i][1], COATS[v][i][2]);
}

// ---- Proximity link (ESP-NOW broadcast beacons + RSSI) ----
const uint8_t BCAST[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
volatile int lastHeard = 0; volatile float rssiAvg = -100; uint8_t peerMac[6] = {0};
bool linked = false, forceLink = false;   // send 'l' over Serial Monitor to toggle forceLink for bench testing
void onRecv(const esp_now_recv_info_t* info, const uint8_t* d, int len) {
  if (len < 2 || *(const uint16_t*)d != MAGIC) return;
  float r = info->rx_ctrl->rssi;
  rssiAvg = (millis() - lastHeard > 2500) ? r : rssiAvg * 0.7f + r * 0.3f;
  lastHeard = millis(); memcpy(peerMac, info->src_addr, 6);
}
void netSetup() {
  WiFi.mode(WIFI_STA); WiFi.disconnect(); esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);
  if (esp_now_init() != ESP_OK) { Serial.println("ESP-NOW init failed"); return; }
  esp_now_register_recv_cb(onRecv);
  esp_now_peer_info_t p = {}; memcpy(p.peer_addr, BCAST, 6); p.channel = 1; p.encrypt = false; esp_now_add_peer(&p);
}
void updateLink() {
  if (forceLink) { linked = true; return; }
  bool fresh = lastHeard && millis() - lastHeard < 2500;
  if (!fresh) linked = false;
  else if (!linked && rssiAvg > NEAR_DBM) linked = true;
  else if (linked && rssiAvg < FAR_DBM) linked = false;
}

// ---- Actors ----
Actor me = {26, 1, IDLE, 0, 0}, vis = {-20, 1, WALK, 0, 0};
int mode = SOLO, still = 0, playCd = 0, hl = 0, ts = 1, exitDir = 1;
bool visOn = false, meSeated = false, visSeated = false;
float t = 0, yx = 52, yv = 0, rot = 0, yarnR = 5, hs = 0, hx, hy, mySeat, visSeat, tx[14], ty[14];
uint32_t last = 0;

inline void P(int x, int y, uint16_t c) { if ((unsigned)x < W && (unsigned)y < H) fb[y * W + x] = c; }
inline void SH(int x, int y) { if ((unsigned)x < W && (unsigned)y < H) { uint16_t c = fb[y * W + x]; fb[y * W + x] = c - ((c >> 2) & 0x39E7); } }
void shadow(float cx_, float cy_, float rx, float ry) {
  for (int y = floorf(cy_ - ry); y <= ceilf(cy_ + ry); y++) for (int x = floorf(cx_ - rx); x <= ceilf(cx_ + rx); x++) {
    float a = (x + .5f - cx_) / rx, b = (y + .5f - cy_) / ry; if (a * a + b * b <= 1) SH(x, y);
  }
}
void setSt(Actor& a, int s) { if (a.st != s) { a.st = s; a.fi = 0; a.ft = 0; } }
bool walkTo(Actor& a, float g) {   // walks only the way it faces; returns true on arrival
  float d = g - a.x;
  if (fabsf(d) <= 1.5f) { if (a.st == WALK) setSt(a, IDLE); return true; }
  a.dir = d > 0 ? 1 : -1; setSt(a, WALK); a.x += a.dir * constrain(fabsf(d) * 0.12f, 0.3f, 1.0f);
  return false;
}
void tick(Actor& a) {
  if (++a.ft >= ST[a.st]) {
    a.ft = 0; a.fi++;
    if (&a == &me && a.st == PLAY && a.fi == 3) yv += a.dir * 0.4f;   // playful bat
    if (a.fi >= SL[a.st]) {
      if (a.st == PLAY || a.st == GETUP) setSt(a, IDLE);
      else if (a.st == LAYDOWN) setSt(a, LAYING);
      else a.fi = 0;
    }
  }
}
void initDisplay() {
  if (LCD_BL >= 0) { pinMode(LCD_BL, OUTPUT); digitalWrite(LCD_BL, HIGH); }
  if (!gfx->begin()) Serial.println("gfx->begin() failed - check the display pins");
  gfx->setRotation(1);                                  // landscape 320x170 (use 3 if it looks upside down)
  const uint16_t cols[3] = {0xF800, 0x07E0, 0x001F};    // self-test at boot: red, green, blue
  for (int i = 0; i < 3; i++) { gfx->fillScreen(cols[i]); delay(250); }
  gfx->fillScreen(0x0000);
  Serial.println("Display ready");
}

void onGesture(int g) {
  if (g == 2) { setTheme(theme + 1); prefs.putUChar("theme", theme); return; }   // SHAKE ("no"): next theme
  hx = me.x + me.dir * 8; hy = 8; hl = 40;                                       // NOD ("yes"): happy hearts + pounce
  if (mode == SOLO && (me.st == IDLE || me.st == WALK)) setSt(me, PLAY);
}

void setup() {
  Serial.begin(115200);
  delay(1000);
Serial.printf("Reset reason: %d\n", (int)esp_reset_reason());
  pinMode(BTN_PIN, INPUT_PULLUP);
  prefs.begin("clip", false); setTheme(prefs.getUChar("theme", 0));
  initDisplay();
  for (int i = 0; i < 14; i++) { tx[i] = yx - i * 1.5f; ty[i] = 33; }
  netSetup();
  startIMU();
}

void drawBackground() {
  for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
    uint16_t c = y < 26 ? WALL : (y == 26 ? BASEB : FLOOR);
    if (y > 26 && (x + ((y >> 3) & 1) * 6) % 12 == 0) c = PLANK;
    if ((x == 1 || x == W - 2) && y >= 1 && y <= H - 2) c = CREAM;
    if ((y == 1 || y == H - 2) && x >= 1 && x <= W - 2) c = CREAM;
    fb[y * W + x] = c;
  }
  for (int i = 0; i < 4; i++) { int a = (i & 1) ? W - 5 : 3, b = (i & 2) ? H - 5 : 3; for (int k = 0; k < 4; k++) P(a + (k & 1), b + (k >> 1), CREAM); }
}

void drawYarn() {
  float s = yarnR / 5; if (s < 0.12f) return;
  shadow(yx, 35, 7 * s, 1.5f * s + 0.3f);
  if (fabsf(yv) > 0.1f) ts = yv > 0 ? 1 : -1;
  tx[0] = yx - ts * 5 * s; ty[0] = 32;
  for (int i = 1; i < 14; i++) {
    tx[i] += (tx[i - 1] - ts * 1.6f - tx[i]) * 0.3f;
    ty[i] += (33 + sinf(i * 0.7f + tx[i] * 0.2f) * 1.2f - ty[i]) * 0.3f;
    if (s > 0.8f) P(tx[i], min(ty[i], 34.0f), THR);
  }
  float cr = cosf(rot), sr = sinf(rot); int cy0 = (int)(34 - 5 * s);
  for (int dy = -5; dy <= 5; dy++) for (int dx = -5; dx <= 5; dx++) {
    float u = dx / s, w = dy / s, d2 = u * u + w * w; if (d2 > 26) continue;
    uint16_t c = YB;
    if (((int)floorf((u * cr + w * sr + d2 * 0.04f) * 0.55f + 60)) % 3 == 0) c = YD;
    if (u + w > 3) c = YD;
    if (u + w < -5 && d2 < 18) c = YH;
    if (d2 > 17) c = YO;
    P((int)yx + dx, cy0 + dy, c);
  }
}

void drawActor(Actor& a, const uint16_t* pal) {
  shadow(a.x, 35, 11, 1.8f);
  const uint8_t* f = CAT_FR[SQ[a.st][a.fi]];
  int ox = (int)a.x - 10, oy = 16 - ((a.st == WALK && (a.fi & 1)) ? 1 : 0);
  for (int r = 0; r < CH; r++) for (int c = 0; c < CW; c++) {
    uint8_t v = f[r * CW + c]; if (v) P(ox + (a.dir > 0 ? c : CW - 1 - c), oy + r, pal[v]);
  }
}

void drawHearts() {
  const char* big[7] = {".hhh.hhh.", "hwhhhhhhh", "hhhhhhhhh", ".hhhhhhh.", "..hhhhh..", "...hhh...", "....h...."};
  const char* sm[4] = {".h.h.", "hhhhh", ".hhh.", "..h.."};
  int bob = (int)roundf(sinf(t * 4));
  if (hs > 0.6f) { for (int r = 0; r < 7; r++) for (int c = 0; c < 9; c++) { char ch = big[r][c]; if (ch != '.') P(36 + c, 4 + bob + r, ch == 'w' ? HEARTHI : HEART); } }
  else if (hs > 0.15f) { for (int r = 0; r < 4; r++) for (int c = 0; c < 5; c++) if (sm[r][c] == 'h') P(38 + c, 6 + bob + r, HEART); }
  if (hl > 0) {   // small floating hearts
    hy -= 0.2f; hl--;
    for (int r = 0; r < 4; r++) for (int c = 0; c < 5; c++) if (sm[r][c] == 'h') P(hx + c, hy + r, HEART);
  }
}

void startTogether() {
  mode = TOGETHER; bool right = me.x < 40;          // visitor enters from the side away from my cat
  vis.x = right ? 94 : -14; vis.dir = right ? -1 : 1; vis.st = WALK; vis.fi = vis.ft = 0; visOn = true;
  exitDir = right ? 1 : -1; mySeat = right ? 29 : 51; visSeat = right ? 51 : 29;
  meSeated = visSeated = false; makeVisPal(peerMac[5] % 3);
}

void update() {
  updateLink();
  if (mode == SOLO) {
    yarnR += (5 - yarnR) * 0.2f; if (yarnR > 4.9f) yarnR = 5;
    float tl = fabsf(tilt) < 0.08f ? 0 : tilt;      // dead zone
    yv += tl * 0.05f; yv *= 0.975f; yx += yv; rot += yv / 5.0f;
    if (yx < 6) { yx = 6; yv *= -0.5f; } if (yx > 74) { yx = 74; yv *= -0.5f; }
    bool awake = fabsf(tl) > 0.15f || fabsf(yv) > 0.25f;
    if (playCd > 0) playCd--;
    if (me.st == LAYING) { if (awake) setSt(me, GETUP); }
    else if (me.st != LAYDOWN && me.st != GETUP) {
      if (yx > me.x + 3) me.dir = 1; else if (yx < me.x - 3) me.dir = -1;
      float ahead = ((yx - me.dir * 19) - me.x) * me.dir;   // never walk backward
      bool want = ahead > 1.5f;
      if (want) { setSt(me, WALK); me.x += me.dir * constrain(ahead * 0.12f, 0.0f, 1.0f); }
      else if (me.st == WALK) setSt(me, IDLE);
      if (me.st == IDLE && playCd == 0 && fabsf(yv) > 0.3f && fabsf(yx - me.x) < 26) {
        setSt(me, PLAY); playCd = 60; hx = me.x + me.dir * 8; hy = 8; hl = 40;
      }
      still = (!awake && !want) ? still + 1 : 0;
      if (still > 150) { setSt(me, LAYDOWN); still = 0; }
    }
    me.x = constrain(me.x, 12, 68);
    if (linked) startTogether();
  } else if (mode == TOGETHER) {                        // tilt ignored
    yarnR *= 0.8f; if (yarnR < 0.3f) yarnR = 0;
    if (!meSeated) {
      if (me.st == LAYING) setSt(me, GETUP);
      else if (me.st != LAYDOWN && me.st != GETUP && me.st != PLAY && walkTo(me, mySeat)) { me.dir = mySeat < 40 ? 1 : -1; setSt(me, LAYDOWN); meSeated = true; }
    }
    if (!visSeated && walkTo(vis, visSeat)) { vis.dir = visSeat < 40 ? 1 : -1; setSt(vis, LAYDOWN); visSeated = true; }
    if (hl <= 0 && random(0, 90) == 0) { hx = 38 + random(-6, 6); hy = 14; hl = 40; }
    if (!linked) mode = LEAVE;
  } else {                                              // LEAVE: visitor walks off, then yarn returns
    if (me.st == LAYING) setSt(me, GETUP); else if (me.st == WALK) setSt(me, IDLE);
    if (vis.st == LAYING) setSt(vis, GETUP);
    else if (vis.st == IDLE || vis.st == WALK) {
      vis.dir = exitDir; setSt(vis, WALK); vis.x += exitDir * 0.8f;
      if (vis.x < -14 || vis.x > 94) { visOn = false; mode = SOLO; yx = constrain(me.x + me.dir * 19, 8, 72); yv = 0; yarnR = 0; still = 0; }
    }
  }
  hs += ((mode == TOGETHER ? 1 : 0) - hs) * 0.15f;
  tick(me); if (visOn) tick(vis);
  drawBackground(); drawYarn(); drawActor(me, CAT_PAL); if (visOn) drawActor(vis, VPAL); drawHearts();
}

void present() {
  for (int y0 = 0; y0 < H; y0 += STRIP) {
    uint16_t* p = strip;
    int y1 = min(y0 + STRIP, H);
    for (int y = y0; y < y1; y++) {
      for (int x = 0; x < W; x++) { uint16_t c = fb[y * W + x]; uint16_t* q = p + x * S; q[0] = q[1] = q[2] = q[3] = c; }
      for (int k = 1; k < S; k++) memcpy(p + k * W * S, p, W * S * 2);
      p += W * S * S;
    }
    gfx->draw16bitRGBBitmap(0, 1 + y0 * S, strip, W * S, (y1 - y0) * S);
  }
}

void loop() {
  static bool wasDown = false; static uint32_t pressAt = 0, lastBeacon = 0;
  bool down = digitalRead(BTN_PIN) == LOW;
  if (down && !wasDown) pressAt = millis();
  if (!down && wasDown && millis() - pressAt > 40) {                       // on release:
    if (millis() - pressAt >= 1200) calReq = true;                          //   long press -> recalibrate neutral
    else { setTheme(theme + 1); prefs.putUChar("theme", theme); }           //   short press -> next theme
  }
  wasDown = down;
  if (Serial.available() && Serial.read() == 'l') { forceLink = !forceLink; Serial.println(forceLink ? "force link ON" : "force link OFF"); }
  if (millis() - lastBeacon > 400) { lastBeacon = millis(); uint16_t m = MAGIC; esp_now_send(BCAST, (uint8_t*)&m, 2); }
  if (millis() - last < 33) return;  // ~30 fps
  last = millis(); t += 1.0f / 30;
  tilt = imuOk ? tiltOut : sinf(millis() / 2500.0f);   // IMU pitch (falls back to a demo sway if no IMU found)
  int g = gestureEvt; if (g) { gestureEvt = 0; onGesture(g); }
  update(); present();
}
// Animation derived from cat.ino on pixel art animation branch
#include <Arduino.h>
// Arduino-ESP32 3.3.x remaps these global GPIO calls with macros.
// Temporarily hide them while Arduino_GFX declares identically named
// class methods (e.g., Arduino_XL9535SWSPI::pinMode).
#pragma push_macro("pinMode")
#pragma push_macro("digitalWrite")
#pragma push_macro("digitalRead")
#ifdef pinMode
#undef pinMode
#endif
#ifdef digitalWrite
#undef digitalWrite
#endif
#ifdef digitalRead
#undef digitalRead
#endif
// If you are using a different library put it here
#include <Arduino_GFX.h>
#include <databus/Arduino_HWSPI.h>
#include <display/Arduino_ST7789.h>
#pragma pop_macro("digitalRead")
#pragma pop_macro("digitalWrite")
#pragma pop_macro("pinMode")
#include <Preferences.h>
#include <math.h>
#include <string.h>
#include "cat_frames.h"
#include "Animation.h"
#include "ActorTypes.h"
#include "TaskBLE.h"

// These numeric values index SQ, SL, and ST in cat_frames.h.
enum CatState : int { IDLE = 0,
                      WALK = 1,
                      PLAY = 2,
                      LAYDOWN = 3,
                      LAYING = 4,
                      GETUP = 5,
                      SIT = 6 };
enum FriendMode : int { SOLO = 0,
                        TOGETHER = 1,
                        LEAVE = 2 };
#define W 80
#define H 42
#define S 4
#define C(r, g, b) ((((r)&0xF8) << 8) | (((g)&0xFC) << 3) | ((b) >> 3))

// ---- Display (Waveshare ESP32-S3-LCD-1.9, ST7789V2 170x320 over SPI) ----
#define PINSET 2       // 1 = pins from Waveshare's Arduino demo.
#define LCD_IPS false  // if colors look inverted (black<->white), change to true
#define LCD_BL -1      // backlight GPIO if your board needs one (Waveshare's demo uses none)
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

#define STRIP 6  // scene rows drawn per transfer (6 rows x 4 = 24 screen rows)
uint16_t fb[W * H], strip[W * S * S * STRIP];

float tilt = 0;
// ---- Color themes: background + complementary yarn. Add rows for more. ----
struct Theme {
  const char *name;
  uint8_t wall[3], border[3], yarn[3];
};
const Theme THEMES[] = {
  { "Midnight", { 52, 60, 104 }, { 150, 160, 210 }, { 110, 220, 200 } },
  { "Cocoa Blush", { 152, 108, 82 }, { 240, 216, 190 }, { 255, 140, 178 } },
  { "Sky Meadow", { 138, 200, 238 }, { 236, 248, 255 }, { 120, 208, 100 } },
  { "Grape Soda", { 128, 98, 182 }, { 226, 214, 244 }, { 255, 150, 60 } },
};
const int NTHEMES = sizeof(THEMES) / sizeof(THEMES[0]);
int theme = 0;
Preferences prefs;
const uint16_t HEART = C(225, 60, 95), HEARTHI = C(255, 190, 205);
uint16_t WALL, BASEB, FLOOR, PLANK, CREAM, YB, YD, YH, YO, THR;
uint16_t mx(const uint8_t *c, float k) {
  return C((int)(c[0] * k), (int)(c[1] * k), (int)(c[2] * k));
}
uint16_t lt(const uint8_t *c, float k) {
  return C((int)(c[0] + (255 - c[0]) * k), (int)(c[1] + (255 - c[1]) * k), (int)(c[2] + (255 - c[2]) * k));
}
void setTheme(int i) {
  theme = i % NTHEMES;
  const Theme &T = THEMES[theme];
  WALL = mx(T.wall, 1);
  FLOOR = mx(T.wall, .93f);
  BASEB = PLANK = mx(T.wall, .85f);
  CREAM = mx(T.border, 1);
  YB = mx(T.yarn, 1);
  YD = mx(T.yarn, .68f);
  YH = lt(T.yarn, .55f);
  YO = mx(T.yarn, .45f);
  THR = lt(T.yarn, .28f);
}

//Visiting cat coats (recolors of the calico sprite: palette slots 2..8).
const uint8_t COATS[3][7][3] = {
  { { 246, 176, 96 }, { 230, 148, 66 }, { 204, 120, 48 }, { 160, 88, 36 }, { 128, 66, 28 }, { 255, 218, 160 }, { 240, 190, 124 } },    // ginger
  { { 176, 188, 206 }, { 148, 160, 180 }, { 120, 132, 154 }, { 84, 94, 116 }, { 64, 72, 92 }, { 210, 218, 232 }, { 188, 198, 216 } },  // blue-gray
  { { 246, 232, 208 }, { 226, 208, 178 }, { 196, 174, 146 }, { 112, 80, 62 }, { 86, 60, 46 }, { 210, 176, 140 }, { 188, 150, 114 } }
};  // siamese
uint16_t VPAL[10];
void makeVisPal(int v) {
  for (int i = 0; i < 10; i++)
    VPAL[i] = CAT_PAL[i];
  for (int i = 0; i < 7; i++)
    VPAL[2 + i] = C(COATS[v][i][0], COATS[v][i][1], COATS[v][i][2]);
}

static bool linked = false;
static uint8_t peerMac[6] = {};
// ---- Actors ----
Actor me = { 26, 1, IDLE, 0, 0 }, vis = { -20, 1, WALK, 0, 0 };
int mode = SOLO, still = 0, playCd = 0, hl = 0, ts = 1, exitDir = 1;
bool visOn = false, meSeated = false, visSeated = false;
float t = 0, yx = 52, yv = 0, rot = 0, yarnR = 5, hs = 0, hx, hy, mySeat, visSeat, tx[14], ty[14];
uint32_t last = 0;

inline void P(int x, int y, uint16_t c) {
  if ((unsigned)x < W && (unsigned)y < H)
    fb[y * W + x] = c;
}
inline void SH(int x, int y) {
  if ((unsigned)x < W && (unsigned)y < H) {
    uint16_t c = fb[y * W + x];
    fb[y * W + x] = c - ((c >> 2) & 0x39E7);
  }
}
void shadow(float cx_, float cy_, float rx, float ry) {
  for (int y = floorf(cy_ - ry); y <= ceilf(cy_ + ry); y++)
    for (int x = floorf(cx_ - rx); x <= ceilf(cx_ + rx); x++) {
      float a = (x + .5f - cx_) / rx, b = (y + .5f - cy_) / ry;
      if (a * a + b * b <= 1)
        SH(x, y);
    }
}
void setSt(Actor &a, int s) {
  if (a.st != s) {
    a.st = s;
    a.fi = 0;
    a.ft = 0;
  }
}
bool walkTo(Actor &a, float g) {  // walks only the way it faces; returns true on arrival
  float d = g - a.x;
  if (fabsf(d) <= 1.5f) {
    if (a.st == WALK)
      setSt(a, IDLE);
    return true;
  }
  a.dir = d > 0 ? 1 : -1;
  setSt(a, WALK);
  a.x += a.dir * constrain(fabsf(d) * 0.12f, 0.3f, 1.0f);
  return false;
}
void tick(Actor &a) {
  if (++a.ft >= ST[a.st]) {
    a.ft = 0;
    a.fi++;
    if (&a == &me && a.st == PLAY && a.fi == 3)
      yv += a.dir * 0.4f;  // playful bat
    if (a.fi >= SL[a.st]) {
      if (a.st == PLAY || a.st == GETUP)
        setSt(a, IDLE);
      else if (a.st == LAYDOWN)
        setSt(a, LAYING);
      else
        a.fi = 0;
    }
  }
}
void initDisplay() {
  if (LCD_BL >= 0) {
    pinMode(LCD_BL, OUTPUT);
    digitalWrite(LCD_BL, HIGH);
  }
  if (!gfx->begin())
    Serial.println("gfx->begin() failed - check the display pins");
  gfx->setRotation(1);                                  // landscape 320x170 (use 3 if it looks upside down)
  const uint16_t cols[3] = { 0xF800, 0x07E0, 0x001F };  // self-test at boot: red, green, blue
  for (int i = 0; i < 3; i++) {
    gfx->fillScreen(cols[i]);
    delay(250);
  }
  gfx->fillScreen(0x0000);
  Serial.println("Display ready");
}

void onGesture(int g) {
  if (g == 2) {
    animationNextTheme();
    return;
  }
  hx = me.x + me.dir * 8;
  hy = 8;
  hl = 40;
  if (mode == SOLO && (me.st == IDLE || me.st == WALK))
    setSt(me, PLAY);
}
void drawBackground() {
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint16_t c = y < 26 ? WALL : (y == 26 ? BASEB : FLOOR);
      if (y > 26 && (x + ((y >> 3) & 1) * 6) % 12 == 0)
        c = PLANK;
      if ((x == 1 || x == W - 2) && y >= 1 && y <= H - 2)
        c = CREAM;
      if ((y == 1 || y == H - 2) && x >= 1 && x <= W - 2)
        c = CREAM;
      fb[y * W + x] = c;
    }
  for (int i = 0; i < 4; i++) {
    int a = (i & 1) ? W - 5 : 3, b = (i & 2) ? H - 5 : 3;
    for (int k = 0; k < 4; k++)
      P(a + (k & 1), b + (k >> 1), CREAM);
  }
}

void drawYarn() {
  float s = yarnR / 5;
  if (s < 0.12f)
    return;
  shadow(yx, 35, 7 * s, 1.5f * s + 0.3f);
  if (fabsf(yv) > 0.1f)
    ts = yv > 0 ? 1 : -1;
  tx[0] = yx - ts * 5 * s;
  ty[0] = 32;
  for (int i = 1; i < 14; i++) {
    tx[i] += (tx[i - 1] - ts * 1.6f - tx[i]) * 0.3f;
    ty[i] += (33 + sinf(i * 0.7f + tx[i] * 0.2f) * 1.2f - ty[i]) * 0.3f;
    if (s > 0.8f)
      P(tx[i], min(ty[i], 34.0f), THR);
  }
  float cr = cosf(rot), sr = sinf(rot);
  int cy0 = (int)(34 - 5 * s);
  for (int dy = -5; dy <= 5; dy++)
    for (int dx = -5; dx <= 5; dx++) {
      float u = dx / s, w = dy / s, d2 = u * u + w * w;
      if (d2 > 26)
        continue;
      uint16_t c = YB;
      if (((int)floorf((u * cr + w * sr + d2 * 0.04f) * 0.55f + 60)) % 3 == 0)
        c = YD;
      if (u + w > 3)
        c = YD;
      if (u + w < -5 && d2 < 18)
        c = YH;
      if (d2 > 17)
        c = YO;
      P((int)yx + dx, cy0 + dy, c);
    }
}

void drawActor(Actor &a, const uint16_t *pal) {
  shadow(a.x, 35, 11, 1.8f);
  const uint8_t *f = CAT_FR[SQ[a.st][a.fi]];
  int ox = (int)a.x - 10, oy = 16 - ((a.st == WALK && (a.fi & 1)) ? 1 : 0);
  for (int r = 0; r < CH; r++)
    for (int c = 0; c < CW; c++) {
      uint8_t v = f[r * CW + c];
      if (v)
        P(ox + (a.dir > 0 ? c : CW - 1 - c), oy + r, pal[v]);
    }
}

void drawHearts() {
  const char *big[7] = { ".hhh.hhh.", "hwhhhhhhh", "hhhhhhhhh", ".hhhhhhh.", "..hhhhh..", "...hhh...", "....h...." };
  const char *sm[4] = { ".h.h.", "hhhhh", ".hhh.", "..h.." };
  int bob = (int)roundf(sinf(t * 4));
  if (hs > 0.6f) {
    for (int r = 0; r < 7; r++)
      for (int c = 0; c < 9; c++) {
        char ch = big[r][c];
        if (ch != '.')
          P(36 + c, 4 + bob + r, ch == 'w' ? HEARTHI : HEART);
      }
  } else if (hs > 0.15f) {
    for (int r = 0; r < 4; r++)
      for (int c = 0; c < 5; c++)
        if (sm[r][c] == 'h')
          P(38 + c, 6 + bob + r, HEART);
  }
  if (hl > 0) {  // small floating hearts
    hy -= 0.2f;
    hl--;
    for (int r = 0; r < 4; r++)
      for (int c = 0; c < 5; c++)
        if (sm[r][c] == 'h')
          P(hx + c, hy + r, HEART);
  }
}

void startTogether() {
  mode = TOGETHER;
  bool right = me.x < 40;  // visitor enters from the side away from my cat
  vis.x = right ? 94 : -14;
  vis.dir = right ? -1 : 1;
  vis.st = WALK;
  vis.fi = vis.ft = 0;
  visOn = true;
  exitDir = right ? 1 : -1;
  mySeat = right ? 29 : 51;
  visSeat = right ? 51 : 29;
  meSeated = visSeated = false;
  makeVisPal(peerMac[5] % 3);
}

void update() {
  if (mode == SOLO) {
    yarnR += (5 - yarnR) * 0.2f;
    if (yarnR > 4.9f)
      yarnR = 5;
    float tl = fabsf(tilt) < 0.08f ? 0 : tilt;  // dead zone
    yv += tl * 0.05f;
    yv *= 0.975f;
    yx += yv;
    rot += yv / 5.0f;
    if (yx < 6) {
      yx = 6;
      yv *= -0.5f;
    }
    if (yx > 74) {
      yx = 74;
      yv *= -0.5f;
    }
    bool awake = fabsf(tl) > 0.15f || fabsf(yv) > 0.25f;
    if (playCd > 0)
      playCd--;
    if (me.st == LAYING) {
      if (awake)
        setSt(me, GETUP);
    } else if (me.st != LAYDOWN && me.st != GETUP) {
      if (yx > me.x + 3)
        me.dir = 1;
      else if (yx < me.x - 3)
        me.dir = -1;
      float ahead = ((yx - me.dir * 19) - me.x) * me.dir;  // never walk backward
      bool want = ahead > 1.5f;
      if (want) {
        setSt(me, WALK);
        me.x += me.dir * constrain(ahead * 0.12f, 0.0f, 1.0f);
      } else if (me.st == WALK)
        setSt(me, IDLE);
      if (me.st == IDLE && playCd == 0 && fabsf(yv) > 0.3f && fabsf(yx - me.x) < 26) {
        setSt(me, PLAY);
        playCd = 60;
        hx = me.x + me.dir * 8;
        hy = 8;
        hl = 40;
      }
      still = (!awake && !want) ? still + 1 : 0;
      if (still > 150) {
        setSt(me, LAYDOWN);
        still = 0;
      }
    }
    me.x = constrain(me.x, 12, 68);
    if (linked)
      startTogether();
  } else if (mode == TOGETHER) {  // tilt ignored
    yarnR *= 0.8f;
    if (yarnR < 0.3f)
      yarnR = 0;
    if (!meSeated) {
      if (me.st == LAYING)
        setSt(me, GETUP);
      else if (me.st != LAYDOWN && me.st != GETUP && me.st != PLAY && walkTo(me, mySeat)) {
        me.dir = mySeat < 40 ? 1 : -1;
        setSt(me, LAYDOWN);
        meSeated = true;
      }
    }
    if (!visSeated && walkTo(vis, visSeat)) {
      vis.dir = visSeat < 40 ? 1 : -1;
      setSt(vis, LAYDOWN);
      visSeated = true;
    }
    if (hl <= 0 && random(0, 90) == 0) {
      hx = 38 + random(-6, 6);
      hy = 14;
      hl = 40;
    }
    if (!linked)
      mode = LEAVE;
  } else {  // LEAVE: visitor walks off, then yarn returns
    if (me.st == LAYING)
      setSt(me, GETUP);
    else if (me.st == WALK)
      setSt(me, IDLE);
    if (vis.st == LAYING)
      setSt(vis, GETUP);
    else if (vis.st == IDLE || vis.st == WALK) {
      vis.dir = exitDir;
      setSt(vis, WALK);
      vis.x += exitDir * 0.8f;
      if (vis.x < -14 || vis.x > 94) {
        visOn = false;
        mode = SOLO;
        yx = constrain(me.x + me.dir * 19, 8, 72);
        yv = 0;
        yarnR = 0;
        still = 0;
      }
    }
  }
  hs += ((mode == TOGETHER ? 1 : 0) - hs) * 0.15f;
  tick(me);
  if (visOn)
    tick(vis);
  drawBackground();
  drawYarn();
  drawActor(me, CAT_PAL);
  if (visOn)
    drawActor(vis, VPAL);
  drawHearts();
}

void present() {
  for (int y0 = 0; y0 < H; y0 += STRIP) {
    uint16_t *p = strip;
    int y1 = min(y0 + STRIP, H);
    for (int y = y0; y < y1; y++) {
      for (int x = 0; x < W; x++) {
        uint16_t c = fb[y * W + x];
        uint16_t *q = p + x * S;
        q[0] = q[1] = q[2] = q[3] = c;
      }
      for (int k = 1; k < S; k++)
        memcpy(p + k * W * S, p, W * S * 2);
      p += W * S * S;
    }
    gfx->draw16bitRGBBitmap(0, 1 + y0 * S, strip, W * S, (y1 - y0) * S);
  }
}

void animationBegin() {
  prefs.begin("clip", false);
  setTheme(prefs.getUChar("theme", 0));
  initDisplay();
  for (int i = 0; i < 14; i++) {
    tx[i] = yx - i * 1.5f;
    ty[i] = 33;
  }
}
void animationSetTilt(float value) {
  tilt = constrain(value, -1.0f, 1.0f);
}
void animationSetConnected(bool state, const uint8_t *mac) {
  linked = state;
  if (mac)
    memcpy(peerMac, mac, 6);
}
void animationNextTheme() {
  setTheme(theme + 1);
  prefs.putUChar("theme", theme);
  Serial.printf("Theme: %s\n", THEMES[theme].name);
}
void animationGesture(int gesture) {
  if (gesture == 1 || gesture == 2)
    onGesture(gesture);
}


// RGB565 colors
constexpr uint16_t TASK_BG = 0x18C7;
constexpr uint16_t TASK_PINK = 0xFCB2;
constexpr uint16_t TASK_WHITE = 0xFFFF;
constexpr uint16_t TASK_GREEN = 0x4E75;
constexpr uint16_t TASK_MUTED = 0xA534;

void drawTaskScreen() {
  gfx->fillScreen(TASK_BG);

  // Header
  gfx->setTextSize(2);
  gfx->setTextColor(TASK_PINK);
  gfx->setCursor(12, 12);
  gfx->print("TODAY'S TASKS");

  // Divider
  gfx->drawFastHLine(10, 38, gfx->width() - 20, TASK_PINK);

  // Draw tasks
  uint8_t total = taskCount();
  uint8_t start = taskPage() * 5;

  for (uint8_t row = 0; row < 5; ++row) {
    uint8_t index = start + row;
    if (index >= total) break;

    int y = 50 + row * 22;
    bool done = taskIsDone(index);

    gfx->drawRect(12, y, 12, 12,
                  done ? TASK_GREEN : TASK_PINK);

    if (done) {
      gfx->setTextColor(TASK_GREEN);
      gfx->setCursor(14, y + 2);
      gfx->print("X");
    }

    gfx->setTextSize(1);
    gfx->setTextColor(done ? TASK_MUTED : TASK_WHITE);
    gfx->setCursor(32, y + 2);
    gfx->print(taskText(index));
  }

  // Progress indicator
  gfx->setTextSize(1);
  gfx->setTextColor(TASK_PINK);
  gfx->setCursor(12, gfx->height() - 15);
  gfx->printf("%u/%u complete",
              taskDoneCount(), taskCount());
}
// Main.ino entry point. Tasks are static: redraw only when their content,
// page, or visibility changes. Keep the cat's existing animation cadence.
void animationUpdate() {
  static bool previousTaskView = false;
  static uint32_t lastCatDrawAt = 0;
  static uint32_t drawnTaskRevision = UINT32_MAX;
  const uint32_t now = millis();
  const bool taskView = taskViewVisible();

  if (taskView) {
    const uint32_t revision = taskDisplayRevision();
    if (!previousTaskView || revision != drawnTaskRevision) {
      drawTaskScreen();
      drawnTaskRevision = revision;
      Serial.printf("[DISPLAY] Task screen redrawn (revision %lu)\n",
                    (unsigned long)revision);
    }
    previousTaskView = true;
    return;
  }

  // Redraw the cat immediately after leaving tasks, then every ~33 ms.
  if (!previousTaskView && (uint32_t)(now - lastCatDrawAt) < 33) return;
  previousTaskView = false;
  lastCatDrawAt = now;
  update();
  present();
}

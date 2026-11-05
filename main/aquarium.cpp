#include "aquarium.h"

#include <math.h>
#include <string.h>

#include "art.h"
#include "fluid.h"

// ---- Look and feel: the numbers most worth playing with ----
static const int   FILL_PERCENT   = 55;     // how full the screen is
static const float FISH_DEPTH     = 0.46f;  // how far below the surface the fish rides
static const float FISH_CARRY     = 0.30f;  // how far moving water drags the fish
static const float FISH_GRIP      = 16.0f;  // how quickly the fish follows the water
static const float FISH_DRAG      = 5.5f;   // lower overshoots more, like a stronger slosh
static const float WAVE_HEIGHT    = 0.45f;  // 1.0 is ocellus's full height, too wild on these screens
static const float WAVE_SLIDE     = 1.6f;   // how far the wave shapes travel with the water

// Water colors and opacity, from the clownfish animation (out of 32).
struct Band { uint16_t color; uint8_t alpha; };
#define RGB(r, g, b) (uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3))
static const Band BANDS[] = {
    {RGB(0x0A, 0x5F, 0x93), 22},  // deep
    {RGB(0x07, 0x53, 0x7F), 24},  // dark
    {RGB(0x0F, 0x86, 0xBE), 25},  // mid
    {RGB(0x16, 0xB4, 0xF2), 28},  // bright
    {RGB(0x8A, 0xDF, 0xFF), 30},  // light
    {RGB(0xE2, 0xF8, 0xFF), 31},  // foam
};
enum { DEEP, DARK, MID, BRIGHT, LIGHT, FOAM };

// The wave shapes are one image that repeats sideways and fades out with depth.
// Two copies scroll at different speeds, so the pattern keeps changing.
static const int TILE_W = 128, TILE_H = 56;
static uint8_t s_tile_a[TILE_H][TILE_W];
static uint8_t s_tile_b[TILE_H][TILE_W];

static fluid::Sim s_sim;
static int   s_w, s_h;
static float s_radius;             // art pixels from screen center to corner: 1.0 in water units
static float s_slide_a, s_slide_b;
static float s_time;

// The fish lives in water units: (0, 0) is screen center, +x right, +y down.
struct Fish {
    float x, y, vx, vy;
    float tail;         // swim animation clock
    float turn;         // seconds left in the turning animation
    int facing;         // -1 left, +1 right
    int turning_to;
};
static Fish s_fish;

static float wave_shape(float u, float v, float seed)
{
    // Whole numbers of waves across the tile, so it repeats without a seam.
    const float x = 2.0f * fluid::PI_F * u / TILE_W;
    const float warp = 1.5f * sinf(x + v * 0.17f + seed);
    return sinf(2.0f * x + v * 0.52f + warp + seed)
         + 0.7f * sinf(3.0f * x - v * 0.33f - 1.3f * warp + 2.1f * seed)
         + 0.45f * sinf(5.0f * x + v * 0.8f + 4.2f * seed);
}

static void build_tiles(void)
{
    for (int v = 0; v < TILE_H; v++) {
        const float fade = 1.0f - (float)v / TILE_H;
        for (int u = 0; u < TILE_W; u++) {
            uint8_t a = DEEP, b = DEEP;
            if (wave_shape(u, v, 0.0f) > 1.55f - 1.5f * fade) a = MID;
            if (fabsf(wave_shape(u, v * 0.6f, 3.1f)) < 0.20f * fade * fade && v < 34) a = LIGHT;
            const float shape = wave_shape(u + 30.0f, v * 1.1f, 1.7f);
            if (shape > 2.15f - 1.55f * fade) b = BRIGHT;
            else if (shape < -1.9f + 1.4f * fade) b = DARK;
            s_tile_a[v][u] = a;
            s_tile_b[v][u] = b;
        }
    }
}

void aquarium_init(int width, int height, uint32_t seed)
{
    s_w = width;
    s_h = height;
    s_radius = sqrtf(width * width + height * height) * 0.5f;
    fluid::init(s_sim, FILL_PERCENT, seed);
    build_tiles();
    s_slide_a = s_slide_b = s_time = 0.0f;
    s_fish = Fish{0.0f, 0.3f, 0.0f, 0.0f, 0.0f, 0.0f, -1, -1};
}

// Average sideways speed of the water, and its speed at one spot.
static float mean_flow(void)
{
    float sum = 0.0f;
    for (int i = 1; i < fluid::COLS; i++) sum += s_sim.flow[i];
    return sum / (fluid::COLS - 1);
}

static float flow_at(float across)
{
    const float u = (across / s_sim.span + 1.0f) * 0.5f * fluid::COLS;
    return s_sim.flow[(int)fluid::clampf(u, 0.0f, fluid::COLS)];
}

static void fish_step(float dt)
{
    const float c = cosf(s_sim.angle), sn = sinf(s_sim.angle);
    Fish &f = s_fish;
    const float across = -f.x * sn + f.y * c;
    const float depth = f.x * c + f.y * sn - s_sim.level
                      - WAVE_HEIGHT * fluid::waveHeight(s_sim, across / s_sim.span);

    // The fish is anchored to the water: a spot below the middle of the surface. When the
    // water swings toward a new low side, that spot swings with it and pulls the fish along.
    const float want_depth = FISH_DEPTH + 0.04f * sinf(s_time * 1.3f);
    const float wander = 0.07f * sinf(s_time * 0.9f) + 0.04f * sinf(s_time * 2.3f + 1.0f);
    const float want_across = wander + FISH_CARRY * flow_at(across);
    const float push_down = FISH_GRIP * (want_depth - depth);
    const float push_across = FISH_GRIP * (want_across - across);

    // Turn those pushes from the water's directions into screen directions.
    f.vx += (push_down * c - push_across * sn - FISH_DRAG * f.vx) * dt;
    f.vy += (push_down * sn + push_across * c - FISH_DRAG * f.vy) * dt;
    f.x += f.vx * dt;
    f.y += f.vy * dt;

    // Keep the whole fish on the screen.
    const float max_x = (s_w * 0.5f - 18.0f) / s_radius;
    const float max_y = (s_h * 0.5f - 16.0f) / s_radius;
    if (fabsf(f.x) > max_x) { f.x = copysignf(max_x, f.x); f.vx = 0.0f; }
    if (fabsf(f.y) > max_y) { f.y = copysignf(max_y, f.y); f.vy = 0.0f; }

    // Face the way it's moving. The dead zone stops it flipping back and forth.
    if (f.turn > 0.0f) {
        f.turn -= dt;
        if (f.turn <= 0.0f) f.facing = f.turning_to;
    } else if (fabsf(f.vx) > 0.10f && (f.vx > 0.0f) != (f.facing > 0)) {
        f.turning_to = f.vx > 0.0f ? 1 : -1;
        f.turn = 0.24f;
    }
    f.tail += dt * (6.0f + 7.0f * fluid::clampf(hypotf(f.vx, f.vy), 0.0f, 1.0f));
}

void aquarium_step(float gx, float gy, float stir, float dt)
{
    fluid::step(s_sim, gx, gy, stir, dt);
    s_time += dt;

    // The wave shapes ride along with the water, plus a slow drift so they never freeze.
    const float travel = mean_flow() * WAVE_SLIDE * s_radius * dt;
    s_slide_a += travel + 3.0f * dt;
    s_slide_b += travel * 0.7f - 2.0f * dt;
    fish_step(dt);
}

void aquarium_fish_position(float *x, float *y)
{
    *x = s_fish.x * s_radius + s_w * 0.5f;
    *y = s_fish.y * s_radius + s_h * 0.5f;
}

// Mix fg over bg. alpha is 0..32.
static inline uint16_t blend(uint16_t fg, uint16_t bg, uint32_t alpha)
{
    uint32_t f = (fg | ((uint32_t)fg << 16)) & 0x07E0F81F;
    uint32_t b = (bg | ((uint32_t)bg << 16)) & 0x07E0F81F;
    uint32_t m = ((f * alpha + b * (32 - alpha)) >> 5) & 0x07E0F81F;
    return (uint16_t)(m | (m >> 16));
}

static inline int wrap_tile(int u) { return u & (TILE_W - 1); }

static void draw_water(uint16_t *out)
{
    const float c = cosf(s_sim.angle), sn = sinf(s_sim.angle);
    const float per_px = 1.0f / s_radius;
    const float half_w = s_w * 0.5f - 0.5f, half_h = s_h * 0.5f - 0.5f;
    const int slide_a = (int)floorf(s_slide_a), slide_b = (int)floorf(s_slide_b);
    const float inv_span = 1.0f / s_sim.span;

    for (int py = 0; py < s_h; py++) {
        const float y = (py - half_h) * per_px;
        uint16_t *row = out + py * s_w;
        const uint16_t *bg = art_backdrop + py * s_w;
        for (int px = 0; px < s_w; px++) {
            const float x = (px - half_w) * per_px;
            const float down = x * c + y * sn;
            const float across = -x * sn + y * c;
            const float depth = down - s_sim.level - WAVE_HEIGHT * fluid::waveHeight(s_sim, across * inv_span);
            if (depth < 0.0f) {
                row[px] = bg[px];
                continue;
            }
            const float depth_px = depth * s_radius;
            int band = DEEP;
            if (depth_px < 1.0f) {
                band = FOAM;
            } else if (depth_px < 2.0f) {
                band = BRIGHT;
            } else if (depth_px < TILE_H) {
                const int v = (int)depth_px;
                const int u = (int)floorf(across * s_radius);
                const int a = s_tile_a[v][wrap_tile(u - slide_a)];
                const int b = s_tile_b[v][wrap_tile(u - slide_b)];
                band = a != DEEP ? a : b;
            }
            // Deep water thins out, so the ocean floor shows through.
            int alpha = BANDS[band].alpha;
            if (band <= MID && depth_px > 28.0f) {
                alpha -= (int)((depth_px - 28.0f) * 0.2f);
                if (alpha < 13) alpha = 13;
            }
            row[px] = blend(BANDS[band].color, bg[px], alpha);
        }
    }
}

static void draw_droplets(uint16_t *out)
{
    for (int i = 0; i < fluid::DROP_COUNT; i++) {
        const fluid::Droplet &d = s_sim.drops[i];
        if (d.life <= 0.0f) continue;
        const int px = (int)(d.x * s_radius + s_w * 0.5f);
        const int py = (int)(d.y * s_radius + s_h * 0.5f);
        if (px >= 0 && px < s_w && py >= 0 && py < s_h) out[py * s_w + px] = BANDS[FOAM].color;
    }
}

static void draw_fish(uint16_t *out)
{
    const Fish &f = s_fish;
    const ArtSprite *sprite;
    bool face_right = f.facing > 0;
    if (f.turn > 0.0f) {
        // The turn sheet runs from facing left to facing right.
        int step = (int)((1.0f - f.turn / 0.24f) * 4.0f);
        step = step < 0 ? 0 : (step > 3 ? 3 : step);
        sprite = &art_turn[f.turning_to > 0 ? step : 3 - step];
        face_right = false;   // these frames are already drawn facing the right way
    } else {
        const float slope = f.vy / (fabsf(f.vx) + 0.05f);
        const ArtSprite *set = slope < -0.9f ? art_up : (slope > 0.9f ? art_down : art_swim);
        sprite = &set[(int)f.tail & 3];
    }

    float cx, cy;
    aquarium_fish_position(&cx, &cy);
    const int left = (int)lroundf(cx - sprite->w * 0.5f);
    const int top = (int)lroundf(cy - sprite->h * 0.5f);
    for (int sy = 0; sy < sprite->h; sy++) {
        const int py = top + sy;
        if (py < 0 || py >= s_h) continue;
        for (int sx = 0; sx < sprite->w; sx++) {
            const int px = left + sx;
            if (px < 0 || px >= s_w) continue;
            const int from = face_right ? sprite->w - 1 - sx : sx;
            const uint16_t color = sprite->pixels[sy * sprite->w + from];
            if (color != ART_TRANSPARENT) out[py * s_w + px] = color;
        }
    }
}

void aquarium_render(uint16_t *out)
{
    draw_water(out);
    draw_droplets(out);
    draw_fish(out);
}

// Runs the aquarium on a laptop with a scripted tilt, with no board needed.
// Checks that the fish follows the water, and writes frames as image files to look at.
//
// Build and run (use BOARD_19 to try the final screen):
//   clang++ -std=c++17 -O2 -DBOARD_169 -Imain -Imain/third_party/ocellus \
//       tools/preview.cpp main/aquarium.cpp -o /tmp/aquarium_preview
//   /tmp/aquarium_preview <folder for frames>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <vector>

#include "aquarium.h"
#include "art.h"

static const float FPS = 30.0f;
static int s_failed = 0;

static void write_frame(const std::string &folder, int number, const std::vector<uint16_t> &art)
{
    char name[32];
    snprintf(name, sizeof(name), "/frame_%04d.ppm", number);
    FILE *f = fopen((folder + name).c_str(), "wb");
    if (!f) { perror("frame file"); exit(1); }
    fprintf(f, "P6\n%d %d\n255\n", ART_W, ART_H);
    for (uint16_t p : art) {
        const uint8_t rgb[3] = {(uint8_t)((p >> 8) & 0xF8), (uint8_t)((p >> 3) & 0xFC), (uint8_t)(p << 3)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static void check(const char *what, bool ok, float value)
{
    printf("%s  %-46s (%.1f)\n", ok ? "pass" : "FAIL", what, value);
    if (!ok) s_failed++;
}

// A tilt held for a while, as an angle from upright: + leans gravity to the right.
struct Hold { float degrees, seconds; };

int main(int argc, char **argv)
{
    const std::string folder = argc > 1 ? argv[1] : "";
    std::vector<uint16_t> art(ART_W * ART_H);
    aquarium_init(ART_W, ART_H, 12345);

    const Hold script[] = {{0, 1.5f}, {45, 2.0f}, {-45, 2.0f}, {80, 4.0f}, {-80, 4.0f}, {0, 2.0f}, {180, 3.0f}, {0, 3.0f}};
    const float center_x = ART_W * 0.5f;
    float tilt = 0.0f, fx, fy;
    int frame = 0;

    for (const Hold &hold : script) {
        float sum_x = 0.0f, sum_y = 0.0f;
        int samples = 0;
        for (int i = 0; i < (int)(hold.seconds * FPS); i++) {
            // Turn toward the new angle the way a hand would, over about a quarter second.
            tilt += (hold.degrees - tilt) * (1.0f - expf(-(1.0f / FPS) / 0.08f));
            const float r = tilt * (float)M_PI / 180.0f;
            aquarium_step(sinf(r), cosf(r), 0.0f, 1.0f / FPS);
            aquarium_render(art.data());
            if (!folder.empty()) write_frame(folder, frame, art);
            frame++;

            aquarium_fish_position(&fx, &fy);
            if (i >= (int)(hold.seconds * FPS) - (int)FPS) {   // average over the last second
                sum_x += fx;
                sum_y += fy;
                samples++;
            }
            if (fx < 0 || fx >= ART_W || fy < 0 || fy >= ART_H) {
                check("fish stays on the screen", false, fx);
            }
        }
        fx = sum_x / samples;
        fy = sum_y / samples;
        printf("     tilt %+4.0f deg: fish at %3.0f, %3.0f\n", hold.degrees, fx, fy);
        if (hold.degrees > 30 && hold.degrees < 100) check("tilt right: fish is right of center", fx > center_x + 8, fx - center_x);
        if (hold.degrees < -30) check("tilt left: fish is left of center", fx < center_x - 8, fx - center_x);
        if (hold.degrees == 180) check("upside down: fish rises to the top half", fy < ART_H * 0.5f, fy);
    }
    printf("%d frames, %d failed checks\n", frame, s_failed);
    return s_failed ? 1 : 0;
}

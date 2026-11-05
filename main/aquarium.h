// The water, fish, and drawing. Nothing here touches hardware, so the same code
// runs on the ESP32 and in tools/preview.cpp on a laptop.
#pragma once
#include <stdint.h>

// Call once at startup. width and height are in art pixels.
void aquarium_init(int width, int height, uint32_t seed);

// Advance by dt seconds.
// gx, gy: which way gravity pulls across the screen, in g. +x is right, +y is down.
// stir:   how fast the device is spinning, in radians per second.
void aquarium_step(float gx, float gy, float stir, float dt);

// Draw one frame. out holds width * height pixels in normal RGB565.
void aquarium_render(uint16_t *out);

// Fish position in art pixels, for tests and debug logs.
void aquarium_fish_position(float *x, float *y);

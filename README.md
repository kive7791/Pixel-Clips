# Aquarium hair clip firmware

Version 1. Tilt the board and the water, with the clownfish in it, swings to the low side.
Built for the **Waveshare ESP32-S3-Touch-LCD-1.69**, and ready to switch to the
**ESP32-S3-LCD-1.9**.

The water simulation is `fluid.h` from [ocellus](https://github.com/phreakocious/ocellus)
(MIT license, kept in `main/third_party/ocellus/`).

## Build and flash

Plug in the board, then:

```bash
source ~/.espressif/tools/activate_idf_v6.1.sh
cd ~/coding-projects/moshi-prototypes/aquarium
idf.py -p /dev/cu.usbmodem1101 flash monitor
```

Press `Ctrl+]` to leave the monitor. If the port name is different, run `ls /dev/cu.usb*` to
find it. The build folder takes about 130 MB of disk space.

## First test

1. **Screen:** you should see sky, clouds, water, and the fish. If the colors or position are
   wrong, the settings are in `main/board.h`.
2. **Motion sensor:** the monitor should print `motion sensor found`. If it can't find one, the
   screen plays a demo tilt, so you can still check the display.
3. **Tilt direction:** hold the board upright. The water should sit at the bottom of the screen.
   The direction the sensor is mounted hasn't been checked on real hardware, so this may be
   wrong the first time. Press **BOOT** to try each of the 8 options until the water stays low
   whichever way you tilt. The monitor prints the number each time, so put the one that works
   in `IMU_AXIS_MAP` in `main/board.h`.

The monitor also prints the frame rate, the gravity reading, and the fish's position once a
second.

## Change how it feels

These are at the top of `main/aquarium.cpp`:

| Setting | What it does |
|---|---|
| `FILL_PERCENT` | How full the screen is |
| `WAVE_HEIGHT` | How tall the waves are drawn |
| `FISH_DEPTH` | How far below the surface the fish rides. Deeper means it swings farther. |
| `FISH_GRIP`, `FISH_DRAG` | How tightly the fish follows the water, and how much it overshoots |
| `FISH_CARRY` | How far moving water drags the fish |
| `WAVE_SLIDE` | How far the wave shapes travel with the water |

## Try it without a board

This runs the same water and fish code on a laptop with a scripted tilt, and checks that the fish
goes to the correct side. Pass a folder at the end to also save every frame as an image.

```bash
clang++ -std=c++17 -O2 -DBOARD_169 -Imain -Imain/third_party/ocellus tools/preview.cpp main/aquarium.cpp -o /tmp/aquarium_preview
```

```bash
/tmp/aquarium_preview
```

## Switch to the 1.9 screen

1. In `main/CMakeLists.txt`, change `BOARD_169` to `BOARD_19`.
2. Run `idf.py fullclean build`.
3. Check the tilt direction again, because the sensor sits differently on this board.

This has only been compiled, not run on a real 1.9 board. Its pins come from Waveshare's
schematic. The screen offset comes from Waveshare's wiki, and the mirroring and color inversion
are best guesses, so those are the first things to check in `main/board.h` if the picture looks
wrong.

## Files

| File | What it is |
|---|---|
| `main/main.cpp` | Hardware: screen, motion sensor, BOOT button, main loop |
| `main/aquarium.cpp` | Water drawing and fish behavior, with no hardware code |
| `main/board.h` | Pins and settings for each board |
| `main/art.h` | Fish and background art. Generated, so don't edit it by hand. |
| `tools/make_assets.py` | Rebuilds `art.h` from the art in `../mochi-characters` (needs Pillow) |
| `tools/preview.cpp` | The laptop test |

## Known limits

- The fish and background stay upright relative to the screen, so the fish is sideways when the
  board is held sideways.
- The sand and rocks stay on screen even when the water leaves them.
- Frame rate hasn't been measured on a board. Sending a full frame takes about 27 ms at the
  current 40 MHz screen clock, so expect about 30 frames per second at best.

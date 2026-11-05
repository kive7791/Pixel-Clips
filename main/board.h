// Everything that differs between screens. To switch boards, change BOARD in
// main/CMakeLists.txt, then run: idf.py fullclean build
#pragma once

#if defined(BOARD_169)
// Waveshare ESP32-S3-Touch-LCD-1.69: the board we're testing on.
// Pins and display settings come from ../pendant, confirmed working on this device.
#define BOARD_NAME      "ESP32-S3-Touch-LCD-1.69"
#define LCD_W           240
#define LCD_H           280
#define PIN_LCD_SCLK    6
#define PIN_LCD_MOSI    7
#define PIN_LCD_DC      4
#define PIN_LCD_CS      5
#define PIN_LCD_RST     8
#define PIN_LCD_BL      15
#define LCD_BL_ON       1
#define LCD_GAP_X       0
#define LCD_GAP_Y       20
#define LCD_MIRROR_X    true
#define LCD_MIRROR_Y    true
#define PIN_I2C_SDA     11
#define PIN_I2C_SCL     10
#define PIN_POWER_HOLD  41    // keeps the board on when running from battery

#elif defined(BOARD_19)
// Waveshare ESP32-S3-LCD-1.9: the final board. NOT TESTED ON HARDWARE YET.
// Pins come from Waveshare's schematic. Its wiki shows different LCD pins in one
// example, but those don't match the schematic.
#define BOARD_NAME      "ESP32-S3-LCD-1.9"
#define LCD_W           170
#define LCD_H           320
#define PIN_LCD_SCLK    10
#define PIN_LCD_MOSI    13
#define PIN_LCD_DC      11
#define PIN_LCD_CS      12
#define PIN_LCD_RST     9
#define PIN_LCD_BL      14
#define LCD_BL_ON       0     // this board's backlight turns on when the pin is low
#define LCD_GAP_X       35
#define LCD_GAP_Y       0
#define LCD_MIRROR_X    false
#define LCD_MIRROR_Y    false
#define PIN_I2C_SDA     47
#define PIN_I2C_SCL     48
#define PIN_POWER_HOLD  -1    // none on this board

#else
#error "Set BOARD_169 or BOARD_19 in main/CMakeLists.txt"
#endif

#define PIN_BOOT_BUTTON 0

// How the motion sensor is turned relative to the screen. We can't know this until the
// board is running, so press BOOT to try each option, then put the one that works here.
#define IMU_AXIS_MAP    0

# Pixelclips hair clip esp-now feature

==================
FILES EXPLAINED
==================

ESP_NOW_A.ino: Working ESP-NOW implementation for Board A
ESP_NOW_B.ino: Working ESP-NOW implementation for Board B
tilt-sense.ino: QMI8658 accelerometer/gyroscope, upright calibration, hysteresis
cat_sprite_clip: Animated cat, yarn physics, themes, friendship animation, display rendering


Architecture

Main.ino (single application entry point: setup(), loop(), state coordination
|                                             |                                    |
ESPNow                                   Tiltsensor                            Animation
peer detection and heartbeats        IMU reading and orientation         Sprites and LCD rendering


Runtime behavior 
1. Power on the hair clip.
2. Initialize the display and IMU.
3. Initialize ESP-NOW.
4. Immediately start the idle cat animation.
5. Continuously read tilt data and update the cat/yarn movement.
6. Detect another hair clip and transition to the friendship animation.
7. Return to the solo animation when the other clip disconnects.
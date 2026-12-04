# Pixel Clips — Interactive ESP32-S3 Hair Clips
<img width="463" height="332" alt="Screenshot 2026-12-03 at 11 54 20 PM" src="https://github.com/user-attachments/assets/8abe8f83-5276-4ade-bd2c-c6f84dd36bcb" />

A project that involves building two interactive ESP32-S3 hair clips with animated cats on small screens. Each clip responds to head tilts by moving a ball of yarn. The clips communicate using ESP-NOW; when they detect and confirm one another, the solo animation changes to a friendship animation with two cats. When communication is lost, the clips return to the solo animation.

## Daily tasks website

The `index.html`, `style.css`, and `script.js` files provide a browser-based daily task list. Tasks are stored in the browser's local storage by calendar day (they are **not** backed up or shared between browsers). The website connects directly to one clip using **Web Bluetooth (BLE)**. Use Chrome or Edge with Web Bluetooth support and serve the files from `[https://kive7791.github.io/Pixel-Clips/]` or in terminal `python/python3 -m http.server 8000` in the project folder, then open `http://localhost:8000`. Select **Connect clip** and choose **your device**. Add or edit tasks on the page; the list synchronizes to the connected clip. The page can only connect to one clip at a time.

- **Double-click BOOT:** Open or close the daily task screen on the clip. The clip requests a fresh list from the connected website.
- **Single-click BOOT:** Change the animation theme while the task screen is closed; advance to the next group of five tasks while open.
- **Hold BOOT (1.2 seconds):** Request IMU calibration.
- Up to 12 tasks per day, with a maximum of 30 plain ASCII characters per task on the display.
- Task list resides in ESP32 RAM; rebooting the clip requires reconnecting the website to sync it again.
- The website's checkboxes update the display; checking off tasks *from the physical clip* is not implemented.
- BLE and ESP-NOW share the ESP32-S3 radio. Test friendship reliability with BLE active; this is not a verified hardware build.

## Demo Video link

 **!!!!!!!!!!!! A demo video !!!!!!!!!!!!!!**
[Demo Video Link](https://youtu.be/fD9BB9F7g7Y)

## What is the interactive system

Each Pixel Clip uses an ESP32-S3, a display, and a QMI8658 accelerometer/gyroscope. The IMU measures movement and orientation, which the software uses to control the cat animation. The display renders the animated sprites, while ESP-NOW allows the two clips to exchange heartbeat messages without joining a Wi-Fi network.

- **Solo mode:** A cat plays with yarn; tilting the clip affects the yarn movement/speed.
- **Friendship mode:** After the two clips confirm communication, a second cat appears and the friendship animation plays.
- **Disconnected mode:** If the peer's heartbeat is lost for long enough, the animation returns to solo mode.
- **BOOT button:** A short press changes the animation theme. A long press requests tilt calibration; hold the clip still.
- **Gestures:** The tilt module recognizes nod and shake gestures for animation interactions.

## How it runs

To run the system:

1. Install the **ESP32 boards** package in Arduino IDE and select the appropriate **ESP32-S3 Dev Module** board.
2. Install **GFX Library for Arduino** by Moon on Our Nation, version **1.7.0**.
3. Open `Main/Main.ino` in Arduino IDE. Keep all the `.cpp`, `.h`, and `cat_frames.h` files together in the `Main` folder.
4. Enable **USB CDC On Boot** if you want to view serial output over USB, then connect the first ESP32-S3 to the computer and upload the sketch.
5. Upload the **same sketch** to the second ESP32-S3. Both clips need the same ESP-NOW protocol version.
6. Power both clips. Each should start in solo mode and react to tilting. When both clips establish a confirmed ESP-NOW connection, they should switch to the friendship animation.
7. To troubleshoot communication, open Serial Monitor at **115200 baud** and look for ESP-NOW `SOLO`, `CANDIDATE`, or `FRIEND` status messages.

## Files explained

The current application uses one main sketch and separate modules:

- `Main/Main.ino` — Starts the system, handles the BOOT button, and coordinates the modules.
- `Main/ESPNow.cpp` and `Main/ESPNow.h` — ESP-NOW peer discovery, heartbeats, connection confirmation, timeouts, and status messages.
- `Main/TiltSensor.cpp` and `Main/TiltSensor.h` — QMI8658 IMU readings, tilt calibration, and gesture detection.
- `Main/Animation.cpp` and `Main/Animation.h` — Cat and yarn behavior, animation modes, themes, and LCD rendering.
- `Main/ActorTypes.h` — Animation actor types.
- `Main/TaskBLE.cpp` and `Main/TaskBLE.h` — BLE UART-style task synchronization and task-screen state.
- `index.html`, `style.css`, `script.js` — Daily task website (separated frontend files).
- `Main/cat_frames.h` — Cat sprite frame data.
- `Old_documents/` — Earlier experiments and sketches, including separate ESP-NOW A/B implementations, tilt sensing, and cat animation. These are reference files, not the current upload entry point.

## How the code is organized

`Main.ino` coordinates three modules:

- **ESPNow:** Detects the other clip and determines whether the connection is confirmed.
- **TiltSensor:** Reads orientation and gestures from the IMU.
- **Animation:** Draws the cats and yarn, using tilt data and connection state to select behavior.

### Runtime behavior

1. Power on the hair clip.
2. Initialize the display and IMU.
3. Initialize ESP-NOW.
4. Start the solo cat animation immediately.
5. Continuously read tilt data and update the cat/yarn movement.
6. Detect and confirm another hair clip, then transition to the friendship animation.
7. Return to the solo animation after the other clip disconnects.

## Extra things used in order to complete this project

- **GFX Library for Arduino** by Moon on Our Nation — Version **1.7.0**; used for LCD graphics.
- **ESP-NOW** — Built into the ESP32 software ecosystem; used for communication between clips.
- **QMI8658 accelerometer/gyroscope** — Used for tilt sensing, calibration, and gesture input.
- **Arduino IDE and ESP32 board support** — Used to build and upload the firmware.

The `Old_documents` folder retains the separate prototypes that were combined into the unified project.

## AI Use

- We utilised AI to help combine our separately written code parts (tilt sensing with animation, and then both of those with ESP Now).
- We also asked it questions for information about ESP now, its constraints, limitations, and features.
  

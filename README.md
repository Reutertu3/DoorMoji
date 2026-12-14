# DoorMoji

DoorMoji is a 5-inch display for a door. It shows text, pixel art, emotes, images and animated GIFs. You send
the content from your phone over Bluetooth LE with the companion app, DoorMoji Studio (Android), or from a
browser in your Wi-Fi network. DoorMoji is a
loose part of the Oxide family (OxideFPV, OxideGroundControl).

The text follows ASD-STE100 (Simplified Technical English).

| Text | Pixel art | Touch menu |
| --- | --- | --- |
| ![Text on the display](docs/display-text.png) | ![An emote on the display](docs/display-emote.png) | ![The touch menu](docs/display-menu.png) |

| Settings (behind the PIN) | Wi-Fi | Web page |
| --- | --- | --- |
| ![The Settings page](docs/display-settings.png) | ![The Wi-Fi page](docs/display-wifi.png) | ![The web page](docs/web-page.png) |

The screenshots come from the simulator (`sim/`). It uses the same drawing code and the same web page as the
firmware.

## Hardware

| Item | Value |
| --- | --- |
| Board | Guition JC8048W550 (`Doc/`) |
| Processor | ESP32-S3-WROOM-1 N16R8: 16 MB flash, 8 MB octal PSRAM |
| Display | 5.0 in, 800 × 480, RGB565 parallel interface |
| Backlight | GPIO 2, PWM (LEDC) |
| Touch | GT911 on I²C (SDA GPIO 19, SCL GPIO 20) |

The pins and the panel timings are in `main/board.c`. They come from `Doc/5.0 inches IO pin distribution.xlsx` and
the vendor example. The vendor documents in `Doc/` are not in the repository (third-party copyright). Get them
from the vendor of the board.

## Function

- The display shows the last content that it received. It keeps the content, the brightness, the screen-off time,
  the PIN and the Wi-Fi network after a power cycle.
- Text uses the B612 Bold font at each size from 8 to 480 pixels. Long text can scroll in one line.
- Pixel art, emotes, images and GIFs use one format: an indexed image with up to 256 colours and one or more
  frames. The display enlarges a small image by a whole number. Thus the pixels stay sharp.
- A sequence is a list of up to 64 screens (text or image). Each screen has a hold time and a transition: Cut,
  Fade, Slide, Flip clock, Flip disc, Dissolve or Blinds. The display plays the sequence in order or in a random
  order. It keeps the sequence in flash and plays it again after power-on. New content from the phone, the web
  page or a quick status stops the sequence.
- Effects: snow, fireworks, sparkle and fairy lights above a text or an image (EFFECT in PROTOCOL.md). One screen
  can have two effects at the same time, for example snow and fairy lights. The display draws them live, so the
  picture below keeps its full size. A sequence screen can have effects too.
- When the display has no content from the phone yet (first start), it plays a built-in sequence "Welcome": a
  smile that winks, "Hello!", a heart, "Welcome". The first content from the phone, the web page or a quick
  status replaces it.
- Before a phone can send, it must pair. The display shows a 6-digit code. Type this code on the phone.
- A new phone can pair only in two conditions:
  - No phone is paired yet.
  - The display was switched on less than 2 minutes ago.

  This prevents a person at the door from taking control of the display.

### Touch menu

While a quick status or the built-in sequence shows, tap the screen to show the next quick status. You do not
need the phone. Content from the phone or the web page stays: a tap does not change it. A tap that switches the
screen on does not change the status. To disable the tap, open **Settings**, **Display**, **A tap on the screen**.

Hold a finger on the screen for 1 second. The menu opens:

| Item | Function |
| --- | --- |
| **Show** | Six quick statuses: Come in, Busy, Do not disturb, Back soon, Away, In a meeting. A status replaces the content, as a message from the phone does. |
| **Screen off now** | Switches off the backlight. Touch the screen to switch it on again. |
| **Brightness** | The brightness of the backlight. The phone can also set it. |
| **Screen off after** | Never, 1, 5 or 15 minutes, or 1 hour without a touch. New content from the phone switches the screen on again. |
| **Status** | The sequence that plays (name and step), the phone connection, the number of paired phones, the pairing window, the address of the web page, the free memory, the time since power-on, the firmware version. |
| **Settings** | Type the PIN to open the Settings page. |

The menu closes after 30 seconds without a touch (**Settings**, **Display** can make this longer).

### Settings page and PIN

The Settings page is behind a PIN of 4 to 8 digits. The default PIN is `1234` (`DM_DEFAULT_PIN` in
`main/config.h`). The **Security** tab shows a warning until you change it. **Back** at the top goes to the main
page of the menu.

| Tab | Items |
| --- | --- |
| **Display** | **A tap on the screen**: shows the next quick status, or does nothing. **The menu closes after**: 30 s, 1, 2 or 5 minutes without a touch. |
| **Wi-Fi** | **Search networks**, connect, **Forget this network**. See "Wi-Fi and web page". |
| **Bluetooth** | **Allow a new phone (120 s)**: opens the pairing window again. **Forget all phones**: push two times. The status of the phone link. |
| **Security** | **Change PIN**: type the new PIN two times. **Ask for the PIN again after**: each time (default), 1, 5 or 15 minutes, or 1 hour. |
| **Info** | The status: sequence, phone, pairing, Wi-Fi, free memory, time since power-on, firmware version. |

- **Ask for the PIN again after**: in this time after the last use of Settings, **Settings** opens without the
  PIN. A person at the door can also open it in this time. The time starts again each time you leave Settings.
- The display keeps these settings in NVS. `main/config.h` has their defaults.

- You can also change the PIN in DoorMoji Studio (**Settings**, **PIN**) and on the web page. The old PIN is not
  necessary there: the phone is paired, and the web page needs a login with the PIN.
- The display keeps the PIN in NVS. It stays after a power cycle.
- After 3 wrong PINs, each wrong PIN locks the keypad and the web login for 30 s. Each lock doubles the time, up
  to 1 hour. The keypad and the web page count the wrong PINs together.

### Wi-Fi and web page

1. Open **Settings**, then the **Wi-Fi** tab. The display searches the networks.
2. Select your network. Type the password and push the check key. A network with a check mark is saved: it
   connects without the password.
3. When the display has a connection, it shows the address of the web page: `http://<IP address>` and
   `http://doormoji.local`. The **Status** of the menu also shows it.
4. Open the address in a browser. Log in with the PIN.

The web page can show a quick status, text and images (the browser converts the image), set the brightness and
the screen-off time, change the PIN, open the pairing window and forget all phones.

**Open DoorMoji Studio** on the web page opens the app in the browser (`http://<IP address>/studio/`): effects,
sequences, emotes, layers and GIFs, as on the phone. It uses the login of the web page. The browser keeps the
settings, the history and the sequence presets of the app. The first load takes some seconds; after that
the browser keeps the files until the firmware gets a new version of them.

- The display saves each network that connects, with its password: the last 5 networks. After a power cycle it
  tries them in order, the last connection first, and goes to the next one when a network does not answer.
  Without a saved network, Wi-Fi stays off.
- A new network with a wrong password does not replace a saved network. After 3 failed tries, the display tries
  the saved networks again. If the password of a saved network changed, select the network again: when its
  password failed, the display asks for the new password.
- **Forget this network** removes the network in use from the saved networks. The display then tries the next
  saved network, or switches Wi-Fi off.
- The web page uses HTTP, not HTTPS. Use it only in a network that you trust. The web API is in
  [PROTOCOL.md](PROTOCOL.md).
- Wi-Fi uses more power than Bluetooth. If you do not use the web page, forget the network.

### Power and speed

- The CPU runs at 240 MHz when it draws, and at a lower frequency when it has nothing to do (`PM_MIN_MHZ`).
- An animation draws only the part of the image that changed since the frame before.
- When the screen is off, the backlight is off and the animation stops.
- While the menu is open, the content stops. The display then refreshes and reads the touch each 10 ms, not each
  33 ms (`DM_MENU_REFR_MS`). The keys answer sooner.
- The radio sleeps between Bluetooth events. After the pairing window, the display advertises each second, not
  each 100 ms. When the phone sends nothing for 5 seconds, the display asks for a slow connection interval.

### Drawing speed and its limit

The effects step 30 times per second. The display can show each step only when it draws a frame in less than one
panel frame (24 ms at 18 MHz). The panel changes the picture only at the start of a panel frame, so a frame that
needs 25 ms takes two panel frames (48 ms, about 21 frames per second).

How the display draws (`main/board.c`):

1. LVGL draws each changed area in strips of `DM_DRAW_LINES` lines. The two strip buffers are in internal RAM, so
   LVGL does not read or write PSRAM.
2. A copy task on the other CPU core copies each strip into one of three frame buffers (768 KB each) in PSRAM.
   LVGL draws the next strip at the same time.
3. Before the first strip of a frame, the copy task copies the areas of the two frames before from the newest
   frame buffer. The areas of the new frame are not copied, because the strips write them.
4. After the last strip, the panel shows the frame buffer at the start of the next panel frame. With three frame
   buffers, LVGL does not wait for the panel.

While the touch menu is open, the content and the sequence below it stop.

The panel reads its lines from PSRAM all the time: an interrupt copies 10 lines into a bounce buffer every 0.5 ms.
A long write to PSRAM without a break (a new image, the two pictures of a transition) made that copy up to 1.5 ms
late, and the panel showed wrong lines for a frame: a flicker at each sequence step. These writes now go in bands of
16 lines with a pause of `DM_PACE_US` after each band (`dm_pace`).

A transition of a sequence uses two frozen pictures: the last picture of the old screen and the first picture of
the new screen without its effects, as in the preview of the app. The effects and animations stop during the
transition; the effects of the new screen start when it ends. At the end the overlay goes without a full redraw:
its last picture is the new screen. The transition draws its pixels from the two
pictures directly into the strips (`dm_transition_area` in `main/seq.c`): there is no third full-screen picture in
PSRAM. A fade changes the full screen in each step, so this saves about 1.5 MB of PSRAM traffic for each step.

Measured on the board, with a 120 px text below the effect:

| Effect | Frames per second (two frame buffers, LVGL in PSRAM) | Frames per second (now) |
| --- | --- | --- |
| Snow, amount 6 | 21.3 | 28.7 |
| Christmas | 21.0 | 26.3 |
| Fireworks, sparkle, New Year | 28 | 28.5 |
| Fairy lights, amount 6 | 27.7 | 28.7 |
| All four at amount 10 (now not possible: two effects at most) | 12.0 | 13.0 |

The limit is now the work of LVGL for each area and each object: the code runs from PSRAM, and the particles of
many effects are many small areas. The CPU writes to PSRAM at about 25 MB/s through the data cache, so the copy
task needs about 1 ms for each 25 KB that changed.

These tests show what is not the limit:

| Test | Result |
| --- | --- |
| Pixel clock 14 MHz instead of 18 MHz (22 % less PSRAM traffic for the panel) | Draw time 2 to 4 % shorter. A panel frame is then 31 ms, so the frames per second decrease. |
| No bounce buffers | The picture loses its sync and moves. |
| SIMD (PIE) fill and copy of esp_lvgl_port | Draw time 5 to 13 % shorter. It stays on, because it costs no RAM. |
| CPU frequency locked at 240 MHz | No change. |
| 6 lines in each strip instead of 12 | A little slower. |
| Data cache 64 KB instead of 32 KB | No change. The 32 KB go to the strip buffers. |
| Instruction cache 32 KB instead of 16 KB | Faster: the code runs from PSRAM. It stays on. |

## Structure

| Path | Content |
| --- | --- |
| `main/config.h` | Settings to change before the build: name, pairing window, PIN, quick statuses, timings |
| `main/main.c` | Start, message queue, persistent storage (flash partitions `content` and `sequence`, NVS) |
| `main/board.c` | RGB panel, the draw path (strips, copy task, three frame buffers), LVGL (esp_lvgl_port), backlight |
| `main/ble.c` | NimBLE GATT server, pairing |
| `main/proto.c` | Frame parser, CRC-32, text and image decoder. No platform code. |
| `main/content.c` | The screen content (LVGL 9). No platform code. |
| `main/menu.c` | The touch menu, the Settings page and the screen-off timer (LVGL 9). No platform code. |
| `main/seq.c` | Sequences: receive, store and check; the transitions. No platform code. |
| `main/player.c` | Plays the stored sequence with its transitions (LVGL 9). No platform code. |
| `main/demo.c` | The built-in sequence for the first start. No platform code. |
| `main/effect.c` | The effects: a particle simulation that gives rectangles to draw. No platform code. |
| `main/lv_blend_simd.h` | Connects the SIMD fill and copy of esp_lvgl_port to LVGL 9.2 |
| `main/pin.c` | PIN check and lock after wrong PINs. No platform code. |
| `main/web.c` | The web page and its API. No platform code. |
| `main/web/index.html` | The web page. The build puts it into the firmware. |
| `main/net.c` | Wi-Fi, mDNS, the HTTP server and the files of the partition `studio` |
| `main/font_b612.c` | B612 Bold (SIL OFL 1.1, `main/font_OFL.txt`) |
| `sim/` | The simulator and the tests for the computer |
| `PROTOCOL.md` | The protocol between the app and the display |
| `partitions.csv` | Flash layout |
| `tools/studio_image.py` | Packs the browser version of DoorMoji Studio into the image of the partition `studio` |

## Build and flash

Each release on GitHub has the built firmware (`doormoji-vX.Y.Z.zip`) with flash instructions. The workflow
`.github/workflows/firmware.yml` makes it from a tag `v*`. Changes are in [CHANGELOG.md](CHANGELOG.md).

You need ESP-IDF 6.0 or later. The firmware is tested with 6.2-beta1, installed with EIM (ESP-IDF Installation
Manager), so that the ESP-IDF extension of VS Code finds it.

1. Load the ESP-IDF environment:

   ```sh
   source ~/.espressif/tools/activate_idf_v6.2-beta1.sh
   ```

2. Build the firmware:

   ```sh
   idf.py build
   ```

3. Connect the board with USB. Flash the firmware and start the monitor:

   ```sh
   idf.py -p /dev/ttyACM0 flash monitor
   ```

4. Optional: DoorMoji Studio for the browser. Build it in DoorMoji Studio into `studio-web/` of this project, then
   flash again. `idf.py flash` writes it to the partition `studio` (2.9 MB) when `studio-web/index.html` exists:

   ```sh
   /path/to/DoorMoji_Studio/web.sh "$PWD/studio-web"
   idf.py -p /dev/ttyACM0 flash
   ```

   The environment variable `DOORMOJI_STUDIO_WEB` selects another folder. Without it, `/studio/` answers 404.

The first build downloads LVGL 9.2.2 and esp_lvgl_port. `sdkconfig.defaults` holds all settings. If you change it,
delete `sdkconfig` and build again.

## Test without hardware

The simulator runs the firmware code (`main/proto.c`, `main/content.c`, `main/menu.c`, `main/pin.c`,
`main/web.c`) on the computer. It shows the display in an 800 × 480 window. A TCP socket on `127.0.0.1:7777`
replaces Bluetooth. DoorMoji Studio connects to it. The web page is on `http://127.0.0.1:8780`.

The Wi-Fi of the simulator is not real. It shows four networks. A password of 8 or more characters connects.

You need CMake, a C compiler, SDL2 and zlib.

1. Build the simulator and the tests:

   ```sh
   cmake -S sim -B sim/build
   cmake --build sim/build -j
   ```

2. Run the tests of the parser, the decoder, the PIN, the web API, the sequences, the transitions, the animation
   and the player:

   ```sh
   sim/build/proto-test
   sim/build/content-test
   ```

3. Start the simulator:

   ```sh
   sim/build/doormoji-sim
   ```

4. Start DoorMoji Studio on the computer (`cargo run --features desktop` in the DoorMoji Studio project). Push
   **Connect**.

Options of the simulator:

| Option | Function |
| --- | --- |
| `--port N` | The TCP port. The default is 7777. |
| `--web-port N` | The port of the web page. The default is 8780. |
| `--store FILE` | The file for the last content. The default is `doormoji-sim.bin`. |
| `--sequence FILE` | The file for the sequence (the `sequence` partition). The default is `doormoji-sim.seq`. |
| `--studio FILE` | The image of the partition `studio` (`build/studio.bin`): the web server then serves DoorMoji Studio at `/studio/`. |
| `--settings FILE` | The file for the settings (brightness, screen-off time, PIN). The default is `doormoji-sim.settings`. |
| `--shot FILE.ppm` | Writes the screen to a PPM file after each new content. |
| `--menu` | Opens the touch menu at start. |

The mouse is the touch screen. Hold the left button for 1 second to open the menu.

To run the simulator without a window, set `SDL_VIDEODRIVER=offscreen`.

### End-to-end test

This test sends text, an emote, a GIF, the brightness, the PIN, a damaged frame and a sequence from the DoorMoji
Studio code to the simulator:

```sh
SDL_VIDEODRIVER=offscreen sim/build/doormoji-sim --shot /tmp/doormoji.ppm &
cd <DoorMoji Studio>
DOORMOJI_SIM=127.0.0.1:7777 cargo test --test simulator -- --nocapture
```

### Android emulator

The Android emulator reaches the computer at `10.0.2.2`. In DoorMoji Studio, open **Settings**. Set **Link** to
**Simulator** and the address to `10.0.2.2:7777`.

## Calibration

These values depend on the hardware. Change them in `main/config.h` if necessary.

| Value | Default | When to change |
| --- | --- | --- |
| `DM_PCLK_HZ` | 18 MHz | The picture moves sideways or flickers: decrease it. |
| `DM_BOUNCE_LINES` | 10 | Increase it together with `DM_PCLK_HZ`. Do not set 0: the picture then moves when the PSRAM is busy. |
| `DM_DRAW_LINES` | 12 | Lines of each strip buffer in internal RAM. More lines need less steps, but leave less RAM for Wi-Fi. |
| `DM_PACE_US` | 300 | The screen flickers when a sequence step changes: increase it. |
| `DM_MENU_REFR_MS` | 10 | The keys of the menu answer slowly: decrease it. |
| `DM_BACKLIGHT_HZ` | 5 kHz | The backlight makes a noise or flickers on a camera. |
| `DM_PM_MIN_MHZ` | 160 | The lowest CPU frequency. Try 80 for less power. If the picture drifts, set 160 again. |

## Known limits

- If you forget the PIN, erase the flash: `idf.py erase-flash`. This also erases the content, the paired phones
  and the Wi-Fi network.
- The simulator and the tests use the same protocol, rendering, menu and web code as the firmware. `board.c`
  (panel, touch, power), `ble.c` and `net.c` have no automatic tests: test them on the board.
- The display keeps the passwords of the saved Wi-Fi networks in NVS without encryption. A person who can read the
  flash can read them.

## Licence

The firmware: [Apache License 2.0](LICENSE). You can use it for any purpose, also commercial. When you share the
firmware or a changed version, keep the copyright notices and give the licence and the [NOTICE](NOTICE) file with it.

The B612 font: SIL Open Font License 1.1 (`main/font_OFL.txt`). The old firmware (EEZ Studio speedometer demo) is in
`../DoorMoji-legacy-2025.tar.gz`.

# DoorMoji

DoorMoji is a 5-inch display for a door. It shows text, pixel art, emotes, images and animated GIFs. You send
the content from your phone over Bluetooth LE with the companion app, DoorMoji Studio (Android). DoorMoji is a
loose part of the Oxide family (OxideFPV, OxideGroundControl).

The text follows ASD-STE100 (Simplified Technical English).

| Text | Pixel art | Touch menu |
| --- | --- | --- |
| ![Text on the display](docs/display-text.png) | ![An emote on the display](docs/display-emote.png) | ![The touch menu](docs/display-menu.png) |

The screenshots come from the simulator (`sim/`). It uses the same drawing code as the firmware.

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

- The display shows the last content that it received. It keeps the content and the brightness after a power cycle.
- Text uses the B612 Bold font at each size from 8 to 480 pixels. Long text can scroll in one line.
- Pixel art, emotes, images and GIFs use one format: an indexed image with up to 256 colours and one or more
  frames. The display enlarges a small image by a whole number. Thus the pixels stay sharp.
- Before a phone can send, it must pair. The display shows a 6-digit code. Type this code on the phone.
- A new phone can pair only in two conditions:
  - No phone is paired yet.
  - The display was switched on less than 2 minutes ago.

  This prevents a person at the door from taking control of the display.

### Touch menu

Hold a finger on the screen for 1 second. The menu opens:

| Item | Function |
| --- | --- |
| **Show** | Six quick statuses: Come in, Busy, Do not disturb, Back soon, Away, In a meeting. A status replaces the content, as a message from the phone does. |
| **Screen off now** | Switches off the backlight. Touch the screen to switch it on again. |
| **Brightness** | The brightness of the backlight. The phone can also set it. |
| **Screen off after** | Never, 1, 5 or 15 minutes, or 1 hour without a touch. New content from the phone switches the screen on again. |
| **Status** | The phone connection, the number of paired phones, the pairing window, the free memory, the time since power-on, the firmware version. |

The menu closes after 30 seconds without a touch. The menu has no Bluetooth functions: a person at the door
cannot pair a phone or remove a paired phone.

### Power and speed

- The CPU runs at 240 MHz when it draws, and at a lower frequency when it has nothing to do (`PM_MIN_MHZ`).
- An animation draws only the part of the image that changed since the frame before.
- When the screen is off, the backlight is off and the animation stops.
- The radio sleeps between Bluetooth events. After the pairing window, the display advertises each second, not
  each 100 ms. When the phone sends nothing for 5 seconds, the display asks for a slow connection interval.

## Structure

| Path | Content |
| --- | --- |
| `main/main.c` | Start, message queue, persistent storage (flash partition `content`, NVS) |
| `main/board.c` | RGB panel, LVGL (esp_lvgl_port), backlight |
| `main/ble.c` | NimBLE GATT server, pairing |
| `main/proto.c` | Frame parser, CRC-32, text and image decoder. No platform code. |
| `main/content.c` | The screen content (LVGL 9). No platform code. |
| `main/menu.c` | The touch menu and the screen-off timer (LVGL 9). No platform code. |
| `main/font_b612.c` | B612 Bold (SIL OFL 1.1, `main/font_OFL.txt`) |
| `sim/` | The simulator and the tests for the computer |
| `PROTOCOL.md` | The protocol between the app and the display |
| `partitions.csv` | Flash layout |

## Build and flash

You need ESP-IDF 6.0 or later.

1. Load the ESP-IDF environment:

   ```sh
   . ~/esp-idf/esp-idf_v6.0.1/export.sh
   ```

2. Build the firmware:

   ```sh
   idf.py build
   ```

3. Connect the board with USB. Flash the firmware and start the monitor:

   ```sh
   idf.py -p /dev/ttyACM0 flash monitor
   ```

The first build downloads LVGL 9.2.2 and esp_lvgl_port. `sdkconfig.defaults` holds all settings. If you change it,
delete `sdkconfig` and build again.

## Test without hardware

The simulator runs the firmware code (`main/proto.c`, `main/content.c`, `main/menu.c`) on the computer. It shows the display in
an 800 × 480 window. A TCP socket on `127.0.0.1:7777` replaces Bluetooth. DoorMoji Studio connects to it.

You need CMake, a C compiler, SDL2 and zlib.

1. Build the simulator and the tests:

   ```sh
   cmake -S sim -B sim/build
   cmake --build sim/build -j
   ```

2. Run the tests of the parser, the decoder and the animation:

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
| `--store FILE` | The file for the last content. The default is `doormoji-sim.bin`. |
| `--shot FILE.ppm` | Writes the screen to a PPM file after each message. |
| `--menu` | Opens the touch menu at start. |

The mouse is the touch screen. Hold the left button for 1 second to open the menu.

To run the simulator without a window, set `SDL_VIDEODRIVER=offscreen`.

### End-to-end test

This test sends text, an emote, a GIF, the brightness and a damaged frame from the DoorMoji Studio code to the
simulator:

```sh
SDL_VIDEODRIVER=offscreen sim/build/doormoji-sim --shot /tmp/doormoji.ppm &
cd <DoorMoji Studio>
DOORMOJI_SIM=127.0.0.1:7777 cargo test --test simulator -- --nocapture
```

### Android emulator

The Android emulator reaches the computer at `10.0.2.2`. In DoorMoji Studio, open **Settings**. Set **Link** to
**Simulator** and the address to `10.0.2.2:7777`.

## Calibration

These values depend on the hardware. Change them in `main/board.c` if necessary.

| Value | Default | When to change |
| --- | --- | --- |
| `PCLK_HZ` | 18 MHz | The picture moves sideways or flickers: decrease it. |
| `BOUNCE_LINES` | 10 | Increase it together with `PCLK_HZ`. |
| `BACKLIGHT_HZ` | 5 kHz | The backlight makes a noise or flickers on a camera. |
| `PM_MIN_MHZ` | 160 | The lowest CPU frequency. Try 80 for less power. If the picture drifts, set 160 again. |

## Known limits

- To remove all paired phones, erase the NVS partition: `idf.py erase-flash` (this also erases the content).
- The firmware was not tested on the hardware yet. The simulator and the tests use the same protocol, rendering
  and menu code. `board.c` (panel, touch, power) and `ble.c` only compile.

## Licence

The B612 font: SIL Open Font License 1.1. The old firmware (EEZ Studio speedometer demo) is in
`../DoorMoji-legacy-2025.tar.gz`.

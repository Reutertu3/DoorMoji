<div align="center">

# DoorMoji

**A 5-inch display for your door.**

Send text, pixel art, images, GIFs and live effects from your phone or your browser.

[![Release](https://img.shields.io/github/v/release/Reutertu3/DoorMoji)](https://github.com/Reutertu3/DoorMoji/releases)
[![Firmware](https://github.com/Reutertu3/DoorMoji/actions/workflows/firmware.yml/badge.svg)](https://github.com/Reutertu3/DoorMoji/actions/workflows/firmware.yml)
[![Web flasher](https://img.shields.io/badge/web%20flasher-install-f29c72?logo=googlechrome&logoColor=white)](https://reutertu3.github.io/DoorMoji/)
[![Licence](https://img.shields.io/badge/licence-Apache%202.0-blue)](LICENSE)

[![DoorMoji: the display and DoorMoji Studio](docs/reel.webp)](https://github.com/Reutertu3/DoorMoji/releases/download/v0.2.0/doormoji-reel.mp4)

*The first 20 seconds of the reel. Click it to see the full reel (85 s).*

</div>

## Contents

- [Features](#features)
- [Get started](#get-started)
- [Touch menu](#touch-menu)
- [Settings and PIN](#settings-and-pin)
- [Wi-Fi and web page](#wi-fi-and-web-page)
- [Hardware](#hardware)
- [Build](#build)
- [Simulator](#simulator)
- [Project structure](#project-structure)
- [Known limits](#known-limits)
- [Licence](#licence)

## Features

| | |
| :--- | :--- |
| 🔤 **Text** | B612 Bold, 8 to 480 px. A long text can scroll. |
| 👾 **Pixel art and images** | Up to 256 colours, one or more frames. Small images stay sharp. |
| ❄️ **Effects** | Snow, fireworks, sparkle and fairy lights. Two effects on one screen. |
| 🎞️ **Sequences** | Up to 64 screens, each with a hold time and one of 7 transitions. |
| ⭐ **Quick statuses** | Six buttons on the display. Change each one in DoorMoji Studio. |
| 🎨 **Colour calibration** | Saturation, contrast, gamma, and the gain of red, green and blue. |
| 📶 **Web page** | Control the display, or open DoorMoji Studio, in a browser in your Wi-Fi network. |
| 🔒 **Safe pairing** | A person at the door cannot pair a phone. |

The display keeps all content and settings after a power cycle.

<table>
  <tr>
    <td><img src="docs/display-text.png" alt="Text"></td>
    <td><img src="docs/display-emote.png" alt="Pixel art"></td>
    <td><img src="docs/display-menu.png" alt="Touch menu"></td>
  </tr>
  <tr>
    <td align="center">Text</td><td align="center">Pixel art</td><td align="center">Touch menu</td>
  </tr>
  <tr>
    <td><img src="docs/display-settings.png" alt="Settings"></td>
    <td><img src="docs/display-colour.png" alt="Colour calibration"></td>
    <td><img src="docs/web-page.png" alt="Web page"></td>
  </tr>
  <tr>
    <td align="center">Settings</td><td align="center">Colour calibration</td><td align="center">Web page</td>
  </tr>
</table>

## Get started

1. Get a **Guition JC8048W550** board. See [Hardware](#hardware).
2. Connect the board to the computer with a USB cable. Open the [web flasher](https://reutertu3.github.io/DoorMoji/)
   in Chrome or Edge and click **Install**. For the first installation, select **Erase device**. For an update,
   do not erase: the settings, the content and the paired phones stay.
   Without Chrome or Edge: download `doormoji-vX.Y.Z.zip` from the
   [releases](https://github.com/Reutertu3/DoorMoji/releases). The release notes have the `esptool` commands.
3. Use the normal build. The `-120mhz_ex` build is experimental and faster: see "Build".
4. Install [DoorMoji Studio](https://github.com/Reutertu3/DoorMoji_Studio/releases) on your Android phone.
5. In the app, push **Connect**.
6. Type the 6-digit code from the display on the phone.
7. Type a text and push **Send**.

The app connects again automatically when the display is near.

> [!IMPORTANT]
> The default PIN is `1234`. Change it immediately: **Settings** → **Security** → **Change PIN**.

## Touch menu

To open the menu, hold a finger on the screen for 1 second.

| Item | Function |
| :--- | :--- |
| **Show** | Shows one of the six quick statuses. |
| **Screen off now** | Switches the backlight off. Touch the screen to switch it on. |
| **Brightness** | Sets the brightness of the backlight. |
| **Screen off after** | Never, 1, 5 or 15 minutes, or 1 hour without a touch. |
| **Status** | Name, phone link, pairing window, web address, free memory, firmware version. |
| **Settings** | Opens the Settings page. You must type the PIN. |

- The menu closes after 30 seconds without a touch.
- A tap on the screen shows the next quick status. A tap does not change content from the phone.
- To change a quick status, use DoorMoji Studio: **Settings** → **Quick statuses**. One quick status can be 164 KB.

## Settings and PIN

The Settings page is behind a PIN of 4 to 8 digits. **Back** goes one page back.

| Tab | Function |
| :--- | :--- |
| **Display** | The tap function. The time until the menu closes. |
| **Colour** | Saturation, contrast, gamma and the RGB gain. **Reset** sets all values to 100 %. |
| **Wi-Fi** | Search networks, connect (also to a hidden network), forget a network. |
| **Bluetooth** | **Allow a new phone (120 s)**. **Forget all phones** (push two times). |
| **Security** | **Change PIN**. The time until the PIN is necessary again. |
| **Info** | The status, as in the menu. |

> [!TIP]
> **Colour calibration:** Each panel drifts differently. If the grey ramp is not grey, decrease the gain of the
> colour that is too strong. For example, decrease **Green** if the panel is green.
> DoorMoji Studio can set the same values: **Settings** → **Screen colours**.

**PIN rules**

- After 3 wrong PINs, the keypad and the web login lock for 30 s.
- Each new lock doubles the time, up to 1 hour.
- You can also change the PIN in DoorMoji Studio and on the web page.

**Name**

To give the display a new name, use DoorMoji Studio: **Settings** → **Display** → **Name**.
The name shows in the Bluetooth list and in mDNS.

## Wi-Fi and web page

1. Open **Settings** → **Wi-Fi**.
2. Select your network. For a hidden network, push **Hidden network…** and type its name.
3. Type the password and push the check key. For an open network, push the check key with no password.
4. Wait for the green text. The orange text shows the stage of the connection. The yellow text shows the reason
   for a failure, for example a wrong password or a network that the display cannot find.
5. Open the address that the display shows (`http://<IP address>` or `http://doormoji.local`).
6. Log in with the PIN.

The web page shows the quick statuses, text and images. **Open DoorMoji Studio** opens the full app in the browser.

- The display saves the last 5 networks.
- A wrong password does not replace a saved network.
- **Forget this network** removes the network in use.

> [!WARNING]
> The web page uses HTTP, not HTTPS. Use it only in a network that you trust.

## Hardware

| Item | Value |
| :--- | :--- |
| Board | Guition JC8048W550 |
| Processor | ESP32-S3-WROOM-1 N16R8 (16 MB flash, 8 MB PSRAM) |
| Display | 5.0 in, 800 × 480, RGB565 |
| Touch | GT911 on I²C |

The pins and the panel timings are in `main/board.c`. The vendor documents are not in this repository.

For the draw path, the frame rate and the hardware values, see [GRAPHICS.md](GRAPHICS.md).

## Build

Each [release](https://github.com/Reutertu3/DoorMoji/releases) has the built firmware. To build it yourself, you
need ESP-IDF 6.0 or later (tested with 6.2-beta1).

```sh
source ~/.espressif/tools/activate_idf_v6.2-beta1.sh
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

<details>
<summary><b>Experimental build: PSRAM at 120 MHz</b></summary>

`sdkconfig.psram120` sets PSRAM and flash to 120 MHz. The transitions are 25 to 40 % faster, but the firmware can
crash when the temperature changes by approximately 20 °C after the start. Each release has this build as
`doormoji-vX.Y.Z-120mhz_ex.zip`. To build it next to the normal build:

```sh
idf.py -B build-psram120 -D SDKCONFIG=build-psram120/sdkconfig \
    -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.psram120" build
idf.py -B build-psram120 -D SDKCONFIG=build-psram120/sdkconfig -p /dev/ttyACM0 flash
```

The reasons and the measurements are in [GRAPHICS.md](GRAPHICS.md#fourth-round-psram-at-120-mhz).

</details>

<details>
<summary><b>Add DoorMoji Studio for the browser</b></summary>

Build DoorMoji Studio into `studio-web/`, then flash again:

```sh
/path/to/DoorMoji_Studio/web.sh "$PWD/studio-web"
idf.py -p /dev/ttyACM0 flash
```

`DOORMOJI_STUDIO_WEB` selects a different folder. Without the folder, `/studio/` gives 404.

</details>

> [!NOTE]
> `sdkconfig.defaults` holds all settings. If you change it, delete `sdkconfig` and build again.

Changes are in [CHANGELOG.md](CHANGELOG.md). The protocol and the web API are in [PROTOCOL.md](PROTOCOL.md).

## Simulator

The simulator runs the firmware code on the computer. It uses the same drawing code and the same web page.
You need CMake, a C compiler, SDL2 and zlib.

```sh
cmake -S sim -B sim/build && cmake --build sim/build -j
sim/build/proto-test && sim/build/content-test   # tests
sim/build/doormoji-sim                           # simulator
```

| Address | Function |
| :--- | :--- |
| `127.0.0.1:7777` | TCP, in place of Bluetooth |
| `http://127.0.0.1:8780` | The web page |

To connect, start DoorMoji Studio on the computer (`cargo run --features desktop`) and push **Connect**.
To open the menu, hold the left mouse button for 1 second.

<details>
<summary><b>Simulator options</b></summary>

| Option | Function |
| :--- | :--- |
| `--port N` | The TCP port (default 7777). |
| `--web-port N` | The port of the web page (default 8780). |
| `--store FILE` | The file for the last content. |
| `--sequence FILE` | The file for the sequence and the quick statuses. |
| `--settings FILE` | The file for the settings. |
| `--studio FILE` | The image of the partition `studio`. The simulator serves it at `/studio/`. |
| `--shot FILE.ppm` | Writes the screen to a file after each new content. |
| `--menu` | Opens the touch menu at start. |
| `--record FILE.mkv` | Records each frame. Use with `--fps N`, `--length MS` and `--touch FILE`. |

`SDL_VIDEODRIVER=offscreen` runs the simulator without a window.

</details>

<details>
<summary><b>End-to-end test</b></summary>

```sh
SDL_VIDEODRIVER=offscreen sim/build/doormoji-sim &
cd /path/to/DoorMoji_Studio
DOORMOJI_SIM=127.0.0.1:7777 cargo test --test simulator -- --nocapture
```

</details>

## Project structure

<details>
<summary><b>Files</b></summary>

| Path | Content |
| :--- | :--- |
| `main/config.h` | Values to change before the build |
| `main/main.c` | Start, message queue, storage |
| `main/board.c` | Panel, draw path, backlight, colour table |
| `main/ble.c` | Bluetooth and pairing |
| `main/net.c` | Wi-Fi, mDNS, HTTP server |
| `main/proto.c` | Frame parser and decoders |
| `main/content.c` | The screen content |
| `main/menu.c` | The touch menu and the Settings page |
| `main/preset.c` | The quick statuses |
| `main/calib.c` | The colour calibration |
| `main/seq.c`, `main/player.c` | Sequences and transitions |
| `main/fade_s3.S` | The Fade with the SIMD instructions of the ESP32-S3 |
| `main/effect.c` | The effects |
| `main/pin.c` | The PIN and the lock |
| `main/web.c`, `main/web/` | The web page and its API |
| `sim/` | The simulator and the tests |
| `flasher/` | The web flasher. `.github/workflows/pages.yml` publishes it on GitHub Pages with the latest release. |
| `tools/reel/` | Makes the reel |

</details>

## Known limits

- If you forget the PIN, erase the flash (`idf.py erase-flash`). This erases all content and settings.
- `board.c`, `ble.c` and `net.c` have no automatic tests.
- The Wi-Fi passwords are in NVS without encryption.

## Licence

- Firmware: [Apache License 2.0](LICENSE). Keep the copyright notices and the [NOTICE](NOTICE) file.
- B612 font: SIL Open Font License 1.1 (`main/font_OFL.txt`).

DoorMoji is a part of the Oxide family (OxideFPV, OxideGroundControl). The documentation follows ASD-STE100.

# Changes

The text follows ASD-STE100 (Simplified Technical English).

## 0.2.8 (2026-12-15)

### Added

- **Hidden Wi-Fi networks.** Settings → Wi-Fi → **Hidden network…**: type the name, then the password.
- **Better Wi-Fi status.** During the connection, the Wi-Fi tab shows the stage (the display looks for the network,
  then gets an IP address), the time and the try. After a failure, it shows the reason (wrong password, network not
  found, weak signal, security does not agree) and the time to the next try. The colour of the text shows the state.

## 0.2.7 (2026-12-14)

### Changed

- **New name for the experimental build.** The 120 MHz build is now `doormoji-vX.Y.Z-120mhz_ex.zip` (0.2.6:
  `doormoji-v0.2.6-psram120.zip`). Its Status page shows `0.2.7-120mhz_ex`. The firmware does not change.

## 0.2.6 (2026-12-14)

### Added

- **Experimental build with PSRAM at 120 MHz.** This release also has `doormoji-v0.2.6-psram120.zip`. The
  transitions are 25 to 40 % faster (Slide: 28 pictures per second in place of 22). The firmware can crash when
  the temperature changes by approximately 20 °C after the start. The Status page shows the version as
  `0.2.6-psram120`. The normal build does not change. [GRAPHICS.md](GRAPHICS.md) has the details.

## 0.2.5 (2026-12-14)

Use it with DoorMoji Studio 0.5.3 or later: its preview has the same Slide.

### Changed

- **Smoother Slide.** Slide eases in and out. The steps between the pictures are small at the start and at the end.

## 0.2.4 (2026-12-14)

### Changed

- **SIMD Fade.** A Fade between two full-screen pictures shows 17 pictures per second (before: 14). The ESP32-S3
  blends 8 pixels in each step (`main/fade_s3.S`). At the start, the firmware compares the result with the C
  formula, and uses the C blend if they are different. [GRAPHICS.md](GRAPHICS.md) has the measurements.

## 0.2.3 (2026-12-14)

### Changed

- **Faster Flip clock and Flip disc.** Flip clock shows up to 25 pictures per second (before: 15), Flip disc 16
  (before: 11). They redraw only the rows that change. [GRAPHICS.md](GRAPHICS.md) has the measurements, also of the
  ideas that did not help.
- `DM_BENCH` in `main/config.h` makes a test build that logs the frame rate of each transition.

## 0.2.2 (2026-12-14)

### Changed

- **Faster transitions.** Fade shows up to 27 pictures per second (before: 10), Blinds 28 (before: 20), Slide 22
  (before: 20). The GDMA copies full-width strips into PSRAM, Fade and the shading use a packed blend, and Fade,
  Dissolve and Blinds draw only the box where the two screens are different. [GRAPHICS.md](GRAPHICS.md) has the
  measurements.

## 0.2.1 (2026-12-14)

Use it with DoorMoji Studio 0.5.1 or later.

### New

- **Colour calibration from the app.** DoorMoji Studio can set the saturation, the contrast, the gamma and the gain
  of red, green and blue (PROTOCOL.md, CALIB). The **Colour** tab of the Settings page shows the new values.

## 0.2.0 (2026-12-14)

Use it with DoorMoji Studio 0.5.0 or later.

### New

- **Quick statuses from the app.** DoorMoji Studio can replace each of the 6 quick statuses of the touch menu and of
  the web page with a text, an image or an effect and its own label (PROTOCOL.md, PRESET). **Back to the built-in
  one** in the app restores the default. The display keeps them in the last 1008 KB of the partition `sequence`.
- **A new name for the display.** DoorMoji Studio can rename the display (PROTOCOL.md, RENAME). The display uses the
  name for Bluetooth, mDNS and on the Status page, and keeps it after a power cycle.
- **Colour calibration.** Settings has a new **Colour** tab: saturation, contrast, gamma and the gain of red, green
  and blue, with a grey ramp and colour bars. Use it when the panel drifts, for example to green.
- The web page shows the labels of the quick statuses from the app (`POST /api/preset`).

### Fixes

- The Wi-Fi password keyboard has **Back** at the top. It goes back to the **Wi-Fi** tab without a connection.

### Changes

- A sequence can now be 8 MB − 1012 KB, about 7 MB (was 8 MB − 4 KB): the quick statuses use the rest of the partition. A stored
  sequence that is larger does not play after the update; send it again.

## 0.1.0 (2026-12-14)

The first release of the DoorMoji firmware for the Guition JC8048W550 (ESP32-S3, 800 × 480). Use it with
DoorMoji Studio 0.4.0 or later.

### Content

- Text in the B612 Bold font at each size from 8 to 480 pixels. Long text can scroll in one line.
- Pixel art, emotes, images and animated GIFs in one indexed format (up to 256 colours, one or more frames). Small
  images are enlarged by a whole number, so the pixels stay sharp.
- Sequences of up to 64 screens, in order or in a random order. Each screen has a hold time and a transition: Cut,
  Fade, Slide, Flip clock, Flip disc, Dissolve or Blinds. The display keeps the sequence in flash.
- Effects above a text or an image: snow, fireworks, sparkle and fairy lights. One screen can have two effects.
- A built-in sequence "Welcome" plays until the first content arrives.

### Connections

- Bluetooth LE with DoorMoji Studio for Android. Encrypted and authenticated pairing with a 6-digit code. A new
  phone can pair only when no phone is paired, or in the first 2 minutes after power-on, or after **Allow a new
  phone** on the Settings page.
- Wi-Fi with up to 5 saved networks. The display tries them in order after a power cycle.
- A web page (`http://doormoji.local`) with a PIN login: quick status, text, images, brightness, screen-off time,
  PIN, pairing.
- DoorMoji Studio in the browser (`http://doormoji.local/studio/`), served from the display.

### Touch menu

- Hold the screen for 1 second: quick statuses, screen off, brightness, screen-off time, status.
- A tap shows the next quick status (you can disable this).
- The Settings page is behind a PIN of 4 to 8 digits. It has the tabs Display, Wi-Fi, Bluetooth, Security and
  Info. A grace time can keep Settings open without the PIN for some minutes.
- Wrong PINs lock the keypad and the web login, from 30 s up to 1 hour.
- A full keyboard for Wi-Fi passwords.

### Display and speed

- LVGL draws in strips in internal RAM. A task on core 0 copies them to three frame buffers in PSRAM. The screen
  does not tear.
- Large writes to PSRAM are paced, so the panel always gets its data in time: no flicker at sequence steps.
- Animations draw only the part of the image that changed.
- While the menu is open, the content stops and the menu refreshes each 10 ms: the keys answer quickly.
- The CPU lowers its frequency when it has nothing to do. The radio sleeps between Bluetooth events.

### Known limits

- The web page uses HTTP, not HTTPS. Use it only in a network that you trust.
- The passwords of the saved Wi-Fi networks are in NVS without encryption.
- If you forget the PIN, erase the flash (`idf.py erase-flash`).

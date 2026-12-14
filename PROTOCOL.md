# DoorMoji protocol

This document is the specification of the data between DoorMoji Studio (the app) and the DoorMoji (the display).
`main/proto.c` (firmware) and `src/proto.rs` (DoorMoji Studio) implement it. If you change it, change the two files,
their tests and this document together.

The text follows ASD-STE100 (Simplified Technical English).

## Transport

| Transport | Use |
| --- | --- |
| Bluetooth LE | The phone and the display. |
| TCP, port 7777 | DoorMoji Studio and the simulator (`sim/`). |

The two transports carry the same byte stream.

### Bluetooth LE

The display advertises the name `DoorMoji` and this service:

| Item | UUID | Properties |
| --- | --- | --- |
| Service | `d00e0001-5a1e-4b1d-9d3c-1d0bd7a1a001` | |
| RX | `d00e0002-5a1e-4b1d-9d3c-1d0bd7a1a001` | Write, write without response. Encryption and MITM authentication are necessary. |
| TX | `d00e0003-5a1e-4b1d-9d3c-1d0bd7a1a001` | Notify |

- The app writes frames to RX. One frame can go in many writes. One write can hold parts of two frames.
- The display sends a RESULT frame on TX after each frame.
- Pairing: LE Secure Connections, passkey entry. The display shows the passkey. The phone types it.
- The display accepts a new pairing only when no phone is paired or in the first 120 s after power-on.
- The app asks for an MTU of 517. It writes pieces of MTU − 3 bytes, maximum 512 bytes.

## Frame

All numbers are little endian.

| Offset | Size | Content |
| --- | --- | --- |
| 0 | 2 | Magic: `D` `M` (0x44 0x4D) |
| 2 | 1 | Type |
| 3 | 4 | Payload length *n*. Maximum 1 048 590 (a SEQ_STEP with a full payload). A TEXT, IMAGE or EFFECT payload has a maximum of 1 048 576. |
| 7 | *n* | Payload |
| 7 + *n* | 4 | CRC-32 (zlib, polynomial 0xEDB88320) of the bytes from offset 2 to 6 + *n* |

The display looks for the magic. Thus it can find the next frame after an error.

The app sends one frame. Then it waits for the RESULT before it sends the next frame. It stops waiting after 20 s.

## Types

| Type | Name | Direction |
| --- | --- | --- |
| 0x01 | TEXT | App → display |
| 0x02 | IMAGE | App → display |
| 0x03 | BRIGHTNESS | App → display |
| 0x04 | PIN | App → display |
| 0x05 | SEQ_BEGIN | App → display |
| 0x06 | SEQ_STEP | App → display |
| 0x07 | SEQ_END | App → display |
| 0x08 | EFFECT | App → display |
| 0x09 | RENAME | App → display |
| 0x0A | PRESET | App → display |
| 0x0B | CALIB | App → display |
| 0x80 | RESULT | Display → app |

### TEXT (0x01)

| Offset | Size | Content |
| --- | --- | --- |
| 0 | 3 | Text colour, R G B |
| 3 | 3 | Background colour, R G B |
| 6 | 2 | Font size in pixels, 8 to 480 |
| 8 | 1 | Flags. Bit 0: scroll in one line. Else the text wraps and is centred. |
| 9 | rest | Text, UTF-8 |

### IMAGE (0x02)

Pixel art, emotes, images and animations use this type.

| Offset | Size | Content |
| --- | --- | --- |
| 0 | 2 | Width *w*, 1 to 800 |
| 2 | 2 | Height *h*, 1 to 480 |
| 4 | 2 | Frame count *f*, 1 or more |
| 6 | 2 | Colour count *c*, 1 to 256 |
| 8 | 3 | Background colour, R G B (around the image) |
| 11 | rest | zlib stream (RFC 1950) of the data below |

The data in the zlib stream:

| Size | Content |
| --- | --- |
| *c* × 3 | Palette, R G B |
| *f* × (2 + *w* × *h*) | Each frame: delay in ms (u16, minimum 20), then *w* × *h* palette indices, row by row |

Limits:

- The data in the zlib stream must not be larger than 3 145 728 bytes.
- Each index must be less than *c*.

The display enlarges the image by the largest whole number that fits in 800 × 480. It centres the image. An
animation plays without end.

### BRIGHTNESS (0x03)

| Offset | Size | Content |
| --- | --- | --- |
| 0 | 1 | Backlight, 0 (off) to 255 |

### PIN (0x04)

| Offset | Size | Content |
| --- | --- | --- |
| 0 | 4 to 8 | The new PIN of the Settings page of the touch menu and of the web page: ASCII digits `0` to `9` |

The display keeps the PIN in NVS. The old PIN is not necessary: only a paired phone with an encrypted,
authenticated link can send this frame. Another length or another character gives FORMAT.

### EFFECT (0x08)

A TEXT or IMAGE with 1 or 2 animated effects above it. The display draws the effects: the picture below keeps its
full size.

| Offset | Size | Content |
| --- | --- | --- |
| 0 | 1 | Effect count *n*, 1 or 2 |
| 1 | 2*n* | Each effect: id (1 byte), amount 1 to 10 (1 byte) |
| 1 + 2*n* | 1 | Content type: 0x01 TEXT or 0x02 IMAGE |
| 2 + 2*n* | rest | The TEXT or IMAGE payload |

| Id | Effect |
| --- | --- |
| 1 | Snow |
| 2 | Fireworks |
| 3 | Sparkle |
| 4 | Fairy lights (along the top edge) |

- The full EFFECT payload has a maximum of 1 048 576 bytes.
- More than 2 effects give FORMAT: the display cannot draw more at a good frame rate. The two effects can have
  the same id.
- The effects are a particle simulation with 30 steps a second. `main/effect.c` of the firmware and `src/effects.rs`
  of DoorMoji Studio have the same simulation: the preview of the app shows what the display shows.
- An old firmware answers FORMAT. The app then tells the user to update the firmware.

### RENAME (0x09)

| Offset | Size | Content |
| --- | --- | --- |
| 0 | 1 to 24 | The new name of the display: UTF-8 |

- The display uses the name in the Bluetooth advertisement, for mDNS and on the status page of the touch menu. It
  keeps the name in NVS.
- A control character, a space at the start or at the end, or a length that is not 1 to 24 bytes gives FORMAT.
- The app finds the display by the UUID of the service, not by the name. A new name does not stop the connection.
- An old firmware answers FORMAT.

### PRESET (0x0A)

Sets one of the 6 quick statuses of the touch menu and of the web page.

| Offset | Size | Content |
| --- | --- | --- |
| 0 | 1 | Index *i*, 0 to 5 |
| 1 | 1 | Label length *l*, 0 to 24 |
| 2 | *l* | The label of the button: UTF-8, no control characters |
| 2 + *l* | 1 | Content type: 0x01 TEXT, 0x02 IMAGE, 0x08 EFFECT, or 0 |
| 3 + *l* | rest | The TEXT, IMAGE or EFFECT payload |

- Type 0 with *l* = 0 and no content sets quick status *i* back to the built-in text (`DM_QUICK_STATUSES` in
  `main/config.h`).
- For the other types, *l* must be 1 or more. The display checks the content as for a TEXT, IMAGE or EFFECT message.
- Content larger than 167 936 bytes gives SIZE. Make large images smaller, or use fewer colours.
- The display does not show the content now. It shows it when a person touches the button.
- An old firmware answers FORMAT.

### CALIB (0x0B)

Sets the colour calibration of the panel. The values are percent. 100 changes nothing.

| Offset | Size | Content | Limits |
| --- | --- | --- | --- |
| 0 | 1 | Saturation | 0 to 200 |
| 1 | 1 | Contrast | 50 to 150 |
| 2 | 1 | Gamma | 50 to 200 |
| 3 | 1 | Gain of red | 50 to 150 |
| 4 | 1 | Gain of green | 50 to 150 |
| 5 | 1 | Gain of blue | 50 to 150 |

- The display shows the new colours immediately. It keeps them in NVS, as the **Colour** tab of the Settings page
  does.
- A length that is not 6, or a value out of its limits, gives FORMAT. The display then keeps the old values.
- The display writes to NVS for each CALIB message. Send it when the user releases a slider, not for each step.
- An old firmware answers FORMAT.

### Sequences: SEQ_BEGIN (0x05), SEQ_STEP (0x06), SEQ_END (0x07)

A sequence is a list of 1 to 64 screens. Each screen is a TEXT, IMAGE or EFFECT payload with a hold time and a
transition. The display shows the screens in order, or in a random order without the same screen two times one
after the other. An animated IMAGE plays during its hold time.

The sequence data (all numbers little endian):

| Offset | Size | Content |
| --- | --- | --- |
| 0 | 1 | Version: 1 |
| 1 | 1 | Flags. Bit 0: random order. |
| 2 | 2 | Step count *n*, 1 to 64 |
| 4 | 1 | Name length *m*, 0 to 64 |
| 5 | *m* | Name, UTF-8 |
| 5 + *m* | | *n* steps, one after the other |

One step:

| Offset | Size | Content |
| --- | --- | --- |
| 0 | 1 | Type: 0x01 TEXT, 0x02 IMAGE or 0x08 EFFECT |
| 1 | 1 | Transition to this step: 0 Cut, 1 Fade, 2 Slide, 3 Flip clock, 4 Flip disc, 5 Dissolve, 6 Blinds |
| 2 | 2 | Transition time in ms, 0 to 5000 |
| 4 | 4 | Hold time in ms, 500 to 86 400 000 |
| 8 | 4 | Payload length *L*, maximum 1 048 576 |
| 12 | *L* | The TEXT, IMAGE or EFFECT payload |

The transition of step 0 applies when step 0 comes after another step, and when the sequence starts. The
reference of the transitions is `sequence::transition` in DoorMoji Studio (`src/sequence.rs`).

The app sends the sequence in more than one frame. It sends the next frame only after the RESULT OK of the frame
before, and it stops at the first error.

| Frame | Payload | RESULT |
| --- | --- | --- |
| SEQ_BEGIN | Total length of the sequence data (4 bytes), then the first 5 + *m* bytes of the sequence data | OK; SIZE: too large for the partition (8 MB − 1008 KB − 4 KB); FORMAT: version, count or length not correct |
| SEQ_STEP | Step index (2 bytes, 0 to *n* − 1), then the step | OK; FORMAT: wrong index, wrong step or payload, no SEQ_BEGIN before; SIZE: longer than the total |
| SEQ_END | CRC-32 of the full sequence data (4 bytes) | OK: the display plays the sequence; CRC: the CRC is not correct; FORMAT: steps missing |

- The steps come in order. The display checks each step: the TEXT payload with the TEXT parser, the IMAGE payload
  with the IMAGE header (it does not inflate the frames), the EFFECT payload with its header and the TEXT or IMAGE
  in it.
- A SEQ_BEGIN stops the sequence that plays. The screen keeps its picture. The old sequence is not valid from now
  on. If the link breaks before SEQ_END, the screen keeps the picture that it shows.
- A TEXT, IMAGE or EFFECT message, or a quick status of the touch menu, stops the sequence and shows the new content. The
  sequence stays in the partition, but the display does not play it after power-on.
- An old firmware answers FORMAT to SEQ_BEGIN. The app then tells the user to update the firmware.

### RESULT (0x80)

| Offset | Size | Content |
| --- | --- | --- |
| 0 | 1 | Status |

| Status | Name | Meaning |
| --- | --- | --- |
| 0 | OK | The display shows the content. |
| 1 | CRC | The CRC is not correct. Send again. |
| 2 | FORMAT | The payload is not correct, or the type is unknown. |
| 3 | SIZE | The frame or the image is too large. |
| 4 | MEMORY | The display has not enough memory. |
| 5 | BUSY | The display did not finish the frame before. Send again. |

## Web API

When the display has a Wi-Fi connection, it serves a web page on port 80 (`main/web.c`, `main/web/index.html`).
The page sends the same payloads as the app. The browser version of DoorMoji Studio (`/studio/`) sends the same
frames as on Bluetooth.

| Request | Body | Answer |
| --- | --- | --- |
| `GET /` | | The page |
| `GET /b612.ttf` | | The font of the page |
| `GET /studio/`, `GET /studio/NAME` | | DoorMoji Studio for the browser, from the flash partition `studio` (gzip, ETag). 404 when the partition is empty. |
| `POST /api/login` | The PIN | 200 and the session cookie `dm`; 403: wrong PIN; 429: locked, try later |
| `POST /api/logout` | | 200 |
| `GET /api/status` | | JSON: `status` (text), `brightness`, `sleep`, `default_pin`, `statuses` (text, colour), `size`, `bg` |
| `POST /api/send?type=N` | A TEXT (1), IMAGE (2), BRIGHTNESS (3) or PIN (4) payload, without frame | JSON `status`: a status code of RESULT |
| `POST /api/frame` | One frame as on Bluetooth: header, payload, CRC | 200 and the RESULT frame (12 bytes). A body that is not exactly one frame gets FORMAT. |
| `POST /api/preset` | `0` to `5`: the quick status | JSON `status`: a status code of RESULT. The display shows the quick status. |
| `POST /api/sleep` | `0` to `4`: Screen off after (never, 1 min, 5 min, 15 min, 1 h) | 200 |
| `POST /api/allow` | | 200. A new phone can pair for `DM_PAIRING_WINDOW_S`. |
| `POST /api/forget` | | 200. The display forgets all paired phones. |

- Each `/api/` request must have the header `X-DoorMoji: 1`. Without it, the answer is 403.
- Each `/api/` request except `login` must have the session cookie. Without a valid cookie, the answer is 401.
- A session ends after `DM_WEB_SESSION_S` seconds without a request, at logout, or at the next login.
- Wrong PINs on the web page and on the keypad of the touch menu count together. After `DM_PIN_FREE_TRIES` wrong
  PINs, each wrong PIN locks the login (`DM_PIN_LOCK_S`, doubled each time, maximum `DM_PIN_LOCK_MAX_S`).
- The page uses HTTP, not HTTPS. Use it only in a network that you trust.

## Storage

The display keeps the last TEXT, IMAGE or EFFECT payload in the flash partition `content`. It keeps the last sequence in
the flash partition `sequence` (8 MB): a header (magic, length, CRC-32, active flag) in the first 4 KB, then the
sequence data. The last 1008 KB of `sequence` keep the quick statuses from PRESET: 6 slots of 168 KB, each with a
header (magic, length, CRC-32, type, label) in the first 4 KB, then the content. The display writes the header last.
If the header or the CRC is not correct, the display uses the built-in quick status. After power-on, it plays the sequence if the sequence is complete, has the correct CRC and is
active. Otherwise it shows the content of `content`. It
keeps the brightness, the screen-off time, the PIN, the name and the colour calibration in NVS. The Wi-Fi driver keeps the Wi-Fi network in NVS.

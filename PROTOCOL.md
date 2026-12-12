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
| 3 | 4 | Payload length *n*. Maximum 1 048 576. |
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
The page sends the same payloads as the app.

| Request | Body | Answer |
| --- | --- | --- |
| `GET /` | | The page |
| `GET /b612.ttf` | | The font of the page |
| `POST /api/login` | The PIN | 200 and the session cookie `dm`; 403: wrong PIN; 429: locked, try later |
| `POST /api/logout` | | 200 |
| `GET /api/status` | | JSON: `status` (text), `brightness`, `sleep`, `default_pin`, `statuses` (text, colour), `size`, `bg` |
| `POST /api/send?type=N` | A TEXT (1), IMAGE (2), BRIGHTNESS (3) or PIN (4) payload, without frame | JSON `status`: a status code of RESULT |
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

The display keeps the last TEXT or IMAGE payload in the flash partition `content`. It shows it after power-on. It
keeps the brightness, the screen-off time and the PIN in NVS. The Wi-Fi driver keeps the Wi-Fi network in NVS.

# Graphics pipeline and performance

This document tells how the firmware draws a frame, how fast it is, and which values you can tune.
For the main documentation, see [README.md](README.md).

## Frame rate

- The effects step 30 times per second.
- The panel shows a new frame every 24 ms (pixel clock 18 MHz).
- A frame that takes more than 24 ms to draw takes two panel frames (48 ms, about 21 frames per second).

Measured on the board, with a text of 120 px below the effect:

| Effect | Frames per second |
| :--- | ---: |
| Snow, amount 6 | 28.7 |
| Christmas (snow and fairy lights) | 26.3 |
| Fireworks, sparkle, New Year | 28.5 |
| Fairy lights, amount 6 | 28.7 |

## Draw path

The draw path is in `main/board.c`.

```mermaid
flowchart LR
    A[LVGL] -->|strips of DM_DRAW_LINES<br>internal RAM| B[Copy task<br>second CPU core]
    B -->|colour table<br>if not neutral| C[3 frame buffers<br>PSRAM, 768 KB each]
    C -->|bounce buffer<br>10 lines / 0.5 ms| D[RGB panel]
```

1. LVGL draws each changed area in strips. The two strip buffers are in internal RAM. Thus LVGL does not use PSRAM.
2. A copy task on the second CPU core copies each strip into a frame buffer in PSRAM.
3. If the colour calibration is not neutral, the copy task changes each pixel through a table of 65 536 colours.
4. Before the first strip of a frame, the copy task copies the changed areas of the two last frames into the new
   frame buffer. It does not copy the areas that the new frame draws again.
5. After the last strip, the panel shows the new frame buffer at the start of the next panel frame.

Three frame buffers let LVGL draw the next frame while the panel shows the current frame.

## PSRAM and flicker

The panel reads its lines from PSRAM all the time. An interrupt copies 10 lines into a bounce buffer every 0.5 ms.

A long write to PSRAM can make this copy late. The panel then shows wrong lines for one frame. To prevent this,
large writes go in bands of 16 lines, with a pause of `DM_PACE_US` after each band. Large writes are:

- a new image,
- the two pictures of a transition.

A transition draws its pixels from two frozen pictures directly into the strips (`dm_transition_area` in
`main/seq.c`). The old screen is one picture. The new screen without effects is the other picture. There is no
third full-screen picture in PSRAM.

## Limits

The limit is the work of LVGL for each area and each object:

- The code runs from PSRAM.
- The particles of many effects make many small areas.

These changes did **not** make it faster:

- a lower pixel clock,
- no bounce buffers (the picture loses its sync),
- a fixed CPU frequency,
- smaller strips,
- a larger data cache.

These changes are on:

- the SIMD fill and copy of esp_lvgl_port (5 to 13 % faster),
- an instruction cache of 32 KB.

## Power

- When the screen is off, the backlight is off and the animation stops.
- When the CPU has no work, its frequency goes down to `DM_PM_MIN_MHZ`.
- The Bluetooth radio sleeps between events.

## Hardware values

These values depend on the hardware. They are in `main/config.h`. Change them only after a test on the board.

| Value | Default | When to change |
| :--- | :--- | :--- |
| `DM_PCLK_HZ` | 18 MHz | The picture moves sideways or flickers: decrease it. |
| `DM_BOUNCE_LINES` | 10 | Increase it together with `DM_PCLK_HZ`. Do not set 0: the picture moves when PSRAM is busy. |
| `DM_DRAW_LINES` | 12 | The lines of each strip buffer. More lines give fewer steps, but less RAM for Wi-Fi. |
| `DM_PACE_US` | 300 | The screen flickers when a sequence step changes: increase it. |
| `DM_MENU_REFR_MS` | 10 | The keys of the menu are slow: decrease it. |
| `DM_BACKLIGHT_HZ` | 5 kHz | The backlight makes a noise, or it flickers on a camera. |
| `DM_PM_MIN_MHZ` | 160 | The lowest CPU frequency. Try 80 for less power. If the picture drifts, set 160 again. |

> [!TIP]
> To correct the colours of the panel, use the **Colour** tab of the Settings page. It needs no new build.

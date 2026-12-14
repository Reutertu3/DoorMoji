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

Transitions, in pictures per second. Measured on the board with a transition time of 1 s. The content changes
between a text and an emote of 16 × 16 pixels on the same background. Set `DM_BENCH` to 1 in `main/config.h` to
measure again.

| Transition | 0.2.1 | 0.2.2 | 0.2.3 | Limit |
| :--- | ---: | ---: | ---: | :--- |
| Fade | 8 to 10 | 27 | 27 | Only the changed box. With two different full-screen pictures: 17 since 0.2.4 (before: 14); PSRAM. |
| Slide | 20 | 22 | 22 | PSRAM: a full screen to read and to write for each picture. |
| Flip clock | 15 | 15 | 25 | Only the rows of the turning flaps. |
| Flip disc | 11 | 11 | 16 | Only the rows of cells where discs turn. |
| Dissolve | 18 | 18 | 18 | The area list of LVGL (32 areas): each picture redraws the full screen. |
| Blinds | 20 | 28 | 28 | The frame timer (33 ms). |

## Draw path

The draw path is in `main/board.c`.

```mermaid
flowchart LR
    A[LVGL] -->|strips of DM_DRAW_LINES<br>internal RAM| B[Copy task<br>second CPU core]
    B -->|colour table if not neutral<br>DMA for full-width strips| C[3 frame buffers<br>PSRAM, 768 KB each]
    C -->|bounce buffer<br>10 lines / 0.5 ms| D[RGB panel]
```

1. LVGL draws each changed area in strips. The two strip buffers are in internal RAM. Thus LVGL does not use PSRAM.
2. If the colour calibration is not neutral, the copy task on the second CPU core changes each pixel of the strip
   through a table of 65 536 colours. It changes the strip in internal RAM.
3. The copy task copies the strip into a frame buffer in PSRAM. A strip of full width is one block in the frame
   buffer: the GDMA copies it. The CPU copies other strips.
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

## Transitions

A transition draws its pictures with an overlay above the paused content (`main/player.c`):

1. At the start, the player makes two frozen pictures in PSRAM: the old screen and the new screen, without effects.
2. A timer starts a new picture every 33 ms (`FRAME_MS`). The player marks the areas that change.
3. LVGL draws the marked areas. The overlay writes the pixels of the transition directly into the strip
   (`dm_transition_area` in `main/seq.c`).

Fade, Dissolve and Blinds keep each pixel at its place. Outside the box where the two pictures are different, they
change nothing (`dm_diff_box`). After the first picture, the player marks only this box. The first picture is the
full screen, because the panel can show effects that the frozen pictures do not have.

Slide eases in and out (smoothstep, `3t² − 2t³`). At a constant speed each picture moves the screen by the same
large step, and the eye sees the steps. With the curve, the steps are small at the start and at the end, and large
only in the middle, where the eye does not follow the movement. More pictures per second (subframes, interlaced
rows) do not help: an interlaced row needs the old pixels of the other rows from PSRAM, and the panel shows at most
41 pictures per second. Flip clock and Flip disc already ease: their flaps and discs turn with `cos(πt)`.

## Performance findings

These measurements were made on the board in December 2026, with the firmware 0.2.1 and a test sequence that
plays all transitions.

### The limit is the PSRAM bus

All frame buffers and the frozen pictures are in PSRAM. The panel reads 768 KB from PSRAM in each panel frame (about
32 MB/s). A full-screen picture of a transition reads 768 KB (Slide) to 1.5 MB (Fade) and writes 768 KB. The CPU
work is small compared with the time that it waits for PSRAM.

| Measurement (full screen) | Time |
| :--- | ---: |
| CPU copy of a frame into PSRAM | 32 ms |
| GDMA copy of a frame into PSRAM | 21 ms |
| Copy through the colour table, then GDMA | 33 ms |
| Slide: read a frame from the two pictures | 22 ms |
| Fade: read the two pictures and blend (one multiplication for each channel) | 68 ms |
| Fade: the same with the packed blend | 51 ms |

### What helps

| Change | Result |
| :--- | :--- |
| GDMA for full-width strips | The copy of a frame needs 21 ms in place of 32 ms. A CPU write to PSRAM first reads the cache line from PSRAM; the DMA writes directly. The driver keeps the cache coherent. |
| Packed blend | Fade and the shading of Flip disc and Flip clock put the three channels of a pixel into one 32-bit word (`0x07E0F81F`): one multiplication in place of three. Fade: 68 ms to 51 ms for each full picture. |
| Only the changed box | Fade, Dissolve and Blinds draw only the box where the two pictures are different. A text that changes on the same background needs a small part of the screen. |
| Frame timer 33 ms | The timer of 50 ms and the 10 steps of Fade were limits of their own. Now the drawing time is the limit. |

### What does not help

| Change | Why |
| :--- | :--- |
| Three small colour tables (one for each channel) in internal RAM | The table of 65 536 colours is fast enough, because a screen has few colours and the cache keeps them. Three lookups and the bit operations need more time: 43 ms in place of 33 ms. |
| A higher CPU frequency | The CPU already runs at 240 MHz while it draws. It waits for PSRAM. |
| PSRAM at 120 MHz in the normal build | It helps (see [Fourth round](#fourth-round-psram-at-120-mhz)), but it can fail when the temperature changes. It is a separate, experimental build. |
| `-O3` | Not measured. The code waits for PSRAM, not for the CPU, so a gain is improbable. `CONFIG_COMPILER_OPTIMIZATION_PERF` (`-O2`) is on. |
| The colour table in internal RAM | It needs 128 KB. The largest free block of internal RAM is about 106 KB. |

### Second round (0.2.3)

| Change | Result |
| :--- | :--- |
| One area for each row of cells (Flip disc) | LVGL keeps 32 areas (`LV_INV_BUF_SIZE`, fixed in LVGL 9.2). With more areas it redraws the full screen. A disc for each cell gave hundreds of areas. Now: at most 30. 11 to 16 pictures per second. |
| Only the rows of the flaps (Flip clock) | Before the middle of its turn, a card changes only in the top half; after it, only in the bottom half. 15 to 25 pictures per second. |
| A test with detailed pictures | `transition_dirty_tests` in `sim/test.c` checks with detailed pictures that each changed pixel is in a marked area. |

These ideas do not help:

| Idea | Result |
| :--- | :--- |
| A DMA copy without a wait: the CPU converts the next strip through the colour table while the DMA copies | The same frame rate. Slide needs about 41 ms for each frame: 22 ms to draw plus 21 ms to copy. The two do not overlap, because both use the PSRAM bus. |
| A lower pixel clock (12 MHz in place of 18 MHz) | The panel then reads less from PSRAM. Slide: 22 to 24 pictures per second; full-screen Fade: 14 to 15. Flip disc does not change: its limit was the CPU. The gain is too small for a slower panel refresh. |
| DMA for the frame sync | Full-width areas already go through the DMA (`copy_area`). |
| DMA reads of the pictures into internal RAM | The bus is the limit (see the first row), so a DMA cannot read faster than the cache. |
| Pixels at scan-out, as [Jet](https://github.com/CubeCoders/Jet) does | The RGB driver calls `on_bounce_empty` only without frame buffers. The interrupt must then make each line in time: about 384 000 pixels in each panel frame of 24 ms. A Fade cannot blend that fast, and all other drawing would need a new path. |
| Dissolve with fewer areas | Each picture turns about 50 random cells. A smaller list of areas covers almost the full screen. A pattern with fewer areas would change the look of Dissolve. |

### Third round (0.2.4): SIMD

[Vector](https://github.com/dracir9/Vector), a vector library for the ESP32-S3, is fast because of hand-written
assembly with the SIMD instructions of the ESP32-S3 (PIE: 128-bit registers, 8 lanes of 16 bits). SIMD helps only
where the CPU is the limit. A test showed where:

| Test (full-screen Fade) | Time for each picture |
| :--- | ---: |
| Blend in C | 54 ms |
| Only the memory: `f ^ g` in place of the blend | 38 to 40 ms |
| Blend with SIMD (`main/fade_s3.S`) | 37 to 38 ms |

The SIMD blend makes 8 pixels in each step. It takes the three channels out of the 16-bit lanes with 32-bit shifts
and masks, and calculates `c = cf + (((cg - cf) * a) >> 5)` for each channel. A full-screen Fade now shows 17
pictures per second in place of 14. Its limit is now PSRAM.

- `seq.c` stays free of ESP-IDF: it calls the SIMD part through the pointer `dm_fade8`, which only the board sets.
  The simulator uses the C blend. The two can be different by 1 in a channel.
- At the start, `fade_simd_init` in `board.c` compares the SIMD blend with its formula in C. If one pixel is
  different, the firmware uses the C blend.
- The SIMD loads and stores need 16-byte alignment: `LV_DRAW_BUF_ALIGN` is 16 (`sdkconfig.defaults` and
  `sim/lv_conf.h`), and the strip buffers are 16-byte aligned. A row with another alignment uses the C blend.

SIMD does not help the other parts:

- The colour table and the discs of Flip disc read from addresses that each pixel calculates. SIMD has no such load.
- The copies and Slide wait for PSRAM.
- Flip clock could use the SIMD blend for the shade of the cards. It shows 25 pictures per second already, near the
  limit of the frame timer (30).

The panel driver fills each bounce buffer with a CPU copy from PSRAM in an interrupt, and preloads the next block
into the cache. This work is on the first CPU core, together with the copy task.

### Fourth round: PSRAM at 120 MHz

The experimental build (`sdkconfig.psram120`) sets the octal PSRAM to 120 MHz in place of 80 MHz. Same firmware,
same board, `DM_BENCH` on:

| Transition | 80 MHz | 120 MHz | Time to draw each picture |
| :--- | ---: | ---: | ---: |
| Fade (full screen) | 14 to 17 | 20 to 23 | 37 ms → 24 ms |
| Slide | 22 | 28 | 21.5 ms → 11 ms |
| Flip disc | 16 | 21 | 25 ms → 21 ms |
| Dissolve | 18 | 22 | 34.5 ms → 26 ms |
| Flip clock | 25 | 28 to 29 | 14 ms → 12 ms |
| Blinds | 28 | 29 | |
| Fade (small area) | 27 | 28 | |

The values are pictures per second. The copy of a full frame to the panel buffer goes from 33 ms to 28 ms.

Why the build is experimental:

- ESP-IDF marks octal PSRAM at 120 MHz as experimental. The timing is tuned once at the start. After a temperature
  change of approximately 20 °C, PSRAM access can fail at random. The code runs from PSRAM, so the firmware crashes.
- ESP-IDF can adjust the timing with the temperature sensor (`SPIRAM_TIMING_TUNING_POINT_VIA_TEMPERATURE_SENSOR`),
  but only with GigaDevice or XMC flash. The JC8048W550 has Puya flash (`0x852018`): with this option, the start
  stops with "The flash model has not been verified".
- Flash and PSRAM share the MSPI core clock (240 MHz). ESP-IDF has no timing table for flash at 80 MHz with this
  clock, so the flash also runs at 120 MHz. The Puya PY25Q128HA is rated 104 MHz for Quad I/O read (EBh) with 6
  dummy cycles; 120 MHz needs 10 (the DC bit). ESP-IDF has no high performance mode for this flash, so it keeps 6.
  The code runs from PSRAM, so the firmware reads the flash only at the start and for the stored content.

Test status: 10 minutes at room temperature, then 20 minutes from a cold start (board off until cool) to warm: no
reset, no error, no visible tearing, and the same speed at the end as at the start. Not tested: a change of more
than approximately 20 °C after the start.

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
| `DM_BACKLIGHT_HZ` | 1 kHz | The backlight makes a noise, or it flickers on a camera. |
| `DM_PM_MIN_MHZ` | 160 | The lowest CPU frequency. Try 80 for less power. If the picture drifts, set 160 again. |

> [!TIP]
> To correct the colours of the panel, use the **Colour** tab of the Settings page. It needs no new build.

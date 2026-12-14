// Colour calibration of the panel: each panel drifts in its own way (for example to green). The values are percent;
// 100 changes nothing. The display converts each pixel with a table of all 65 536 RGB565 colours when it copies the
// picture into the frame buffer. Platform-neutral.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t saturation;  // 0 (grey) .. 200
    uint8_t contrast;    // 50 .. 150
    uint8_t gamma;       // 50 .. 200: the exponent in percent; more is darker in the mid tones
    uint8_t red, green, blue;  // 50 .. 150: the gain of each channel
} dm_calib;

#define DM_CALIB_NEUTRAL {100, 100, 100, 100, 100, 100}

// The limits of each value, in the order of the struct.
extern const uint8_t dm_calib_min[6], dm_calib_max[6];

// Values from flash or a slider into their limits.
void dm_calib_clamp(dm_calib *c);
// A CALIB payload: the 6 values in the order of the struct, each in its limits. False for any other payload.
bool dm_calib_parse(const uint8_t *p, uint32_t len, dm_calib *out);
bool dm_calib_neutral(const dm_calib *c);
// The table: lut[c] is the colour that the panel gets for the RGB565 colour c.
void dm_calib_lut(const dm_calib *c, uint16_t *lut);

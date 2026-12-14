#include "calib.h"

#include <math.h>

const uint8_t dm_calib_min[6] = {0, 50, 50, 50, 50, 50}, dm_calib_max[6] = {200, 150, 200, 150, 150, 150};

void dm_calib_clamp(dm_calib *c) {
    uint8_t *v = &c->saturation;
    for (int i = 0; i < 6; i++) v[i] = v[i] < dm_calib_min[i] ? dm_calib_min[i] : v[i] > dm_calib_max[i] ? dm_calib_max[i] : v[i];
}

bool dm_calib_parse(const uint8_t *p, uint32_t len, dm_calib *out) {
    if (len != 6) return false;
    for (int i = 0; i < 6; i++)
        if (p[i] < dm_calib_min[i] || p[i] > dm_calib_max[i]) return false;
    uint8_t *v = &out->saturation;
    for (int i = 0; i < 6; i++) v[i] = p[i];
    return true;
}

bool dm_calib_neutral(const dm_calib *c) {
    const uint8_t *v = &c->saturation;
    for (int i = 0; i < 6; i++)
        if (v[i] != 100) return false;
    return true;
}

static float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }

void dm_calib_lut(const dm_calib *c, uint16_t *lut) {
    const float gain[3] = {c->red / 100.f, c->green / 100.f, c->blue / 100.f};
    const float sat = c->saturation / 100.f, con = c->contrast / 100.f, gam = c->gamma / 100.f;
    // The curve of one channel after the mix: contrast about the middle, then gamma. 256 steps are enough for 6 bits.
    static uint8_t curve[256];
    for (int i = 0; i < 256; i++) curve[i] = (uint8_t)lrintf(255.f * powf(clamp01((i / 255.f - .5f) * con + .5f), gam));
    for (uint32_t px = 0; px < 65536; px++) {
        float ch[3] = {(px >> 11) / 31.f * gain[0], ((px >> 5) & 63) / 63.f * gain[1], (px & 31) / 31.f * gain[2]};
        float y = .299f * ch[0] + .587f * ch[1] + .114f * ch[2];
        uint8_t o[3];
        for (int k = 0; k < 3; k++) o[k] = curve[(int)lrintf(255.f * clamp01(y + (ch[k] - y) * sat))];
        lut[px] = (uint16_t)((o[0] * 31 + 127) / 255 << 11 | (o[1] * 63 + 127) / 255 << 5 | (o[2] * 31 + 127) / 255);
    }
}

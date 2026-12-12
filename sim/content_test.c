// Test of content.c: an animation draws only the changed box of each frame. After each frame step, each image
// pixel on the display must have the colour of the frame. Run: build/content-test (or ctest).
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <zlib.h>

#include "content.h"
#include "lvgl.h"
#include "proto.h"

static uint32_t now;
static uint32_t ticks(void) { return now; }
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) { (void)a, (void)px, lv_display_flush_ready(d); }

enum { W = 4, H = 2, FRAMES = 3, DELAY = 50 };
static const uint8_t frames[FRAMES][W * H] = {
    {0, 0, 0, 0, 0, 0, 0, 0},
    {0, 0, 0, 0, 0, 0, 1, 0},  // one pixel changes
    {1, 0, 0, 0, 0, 0, 0, 1},  // the box spans the image, (2,1) goes back
};

int main(void) {
    lv_init();
    lv_tick_set_cb(ticks);
    static uint16_t buf[DM_WIDTH * DM_HEIGHT];
    lv_display_t *d = lv_display_create(DM_WIDTH, DM_HEIGHT);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(d, buf, NULL, sizeof buf, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(d, flush);
    content_init();

    uint8_t raw[6 + FRAMES * (2 + W * H)] = {0, 0, 0, 255, 255, 255}, *q = raw + 6;
    for (int f = 0; f < FRAMES; f++, q += 2 + W * H) q[0] = DELAY, memcpy(q + 2, frames[f], W * H);
    uint8_t msg[11 + 256] = {W, 0, H, 0, FRAMES, 0, 2, 0, 9, 9, 9};
    uLongf zn = sizeof msg - 11;
    assert(compress(msg + 11, &zn, raw, sizeof raw) == Z_OK);
    assert(content_apply(DM_IMAGE, msg, 11 + (uint32_t)zn) == DM_OK);

    const int s = DM_WIDTH / W < DM_HEIGHT / H ? DM_WIDTH / W : DM_HEIGHT / H;
    const int ox = (DM_WIDTH - W * s) / 2, oy = (DM_HEIGHT - H * s) / 2;
    for (int step = 0; step < 2 * FRAMES; step++) {
        lv_refr_now(NULL);
        const uint8_t *f = frames[step % FRAMES];
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                uint16_t want = f[y * W + x] ? 0xFFFF : 0x0000;
                // Two corners of the enlarged pixel.
                assert(buf[(oy + y * s) * DM_WIDTH + ox + x * s] == want);
                assert(buf[(oy + y * s + s - 1) * DM_WIDTH + ox + x * s + s - 1] == want);
            }
        now += DELAY;
        lv_timer_handler();
    }
    puts("content-test: all tests pass");
    return 0;
}

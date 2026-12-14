// Test of content.c: an animation draws only the changed box of each frame. After each frame step, each image
// pixel on the display must have the colour of the frame. Then player.c: a sequence of two screens with a fade.
// Then the effects: the areas that content.c draws again leave no old particles. Run: build/content-test (or ctest).
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <zlib.h>

#include "content.h"
#include "effect.h"
#include "lvgl.h"
#include "player.h"
#include "proto.h"
#include "seq.h"

static uint32_t now;
static uint32_t ticks(void) { return now; }
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) { (void)a, (void)px, lv_display_flush_ready(d); }

enum { W = 4, H = 2, FRAMES = 3, DELAY = 50 };
static const uint8_t frames[FRAMES][W * H] = {
    {0, 0, 0, 0, 0, 0, 0, 0},
    {0, 0, 0, 0, 0, 0, 1, 0},  // one pixel changes
    {1, 0, 0, 0, 0, 0, 0, 1},  // the box spans the image, (2,1) goes back
};

static uint8_t store[16384];
static bool st_read(uint32_t off, void *b, uint32_t n) { return memcpy(b, store + off, n); }
static bool st_write(uint32_t off, const void *b, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) store[off + i] &= ((const uint8_t *)b)[i];
    return true;
}
static bool st_erase(uint32_t off, uint32_t n) { return memset(store + off, 0xFF, n); }

// Step i: a text on a red (0) or blue (1) background. Step 1 fades in for 200 ms. Both hold for 500 ms.
static uint32_t put_step(uint8_t *q, int i) {
    const uint8_t text[] = {255, 255, 255, (uint8_t)(i ? 0 : 255), 0, (uint8_t)(i ? 255 : 0), 24, 0, 0, '.'};
    uint8_t head[12] = {DM_TEXT, (uint8_t)(i ? DM_FADE : DM_CUT), (uint8_t)(i ? 200 : 0), 0, 0xF4, 0x01, 0, 0,
                        sizeof text, 0, 0, 0};
    memcpy(q, head, 12), memcpy(q + 12, text, sizeof text);
    return 12 + sizeof text;
}

static void run(uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 10) now += 10, lv_timer_handler();
    lv_refr_now(NULL);
}

static void player_test(const uint16_t *buf) {
    static const dm_seq_store st = {st_read, st_write, st_erase, sizeof store};
    dm_seq_init(&st);
    uint8_t data[128] = {DM_SEQ_VERSION, 0, 2, 0, 0}, p[4 + 64];
    uint32_t len = 5, at[2];
    for (int i = 0; i < 2; i++) at[i] = len, len += put_step(data + len, i);
    for (int k = 0; k < 4; k++) p[k] = (uint8_t)(len >> (8 * k));
    memcpy(p + 4, data, 5);
    assert(dm_seq_begin(p, 9) == DM_OK);
    for (int i = 0; i < 2; i++) {
        uint32_t n = (i ? len : at[1]) - at[i];
        p[0] = (uint8_t)i, p[1] = 0, memcpy(p + 2, data + at[i], n);
        assert(dm_seq_add(p, 2 + n) == DM_OK);
    }
    uint32_t crc = dm_crc32(0, data, len);
    assert(dm_seq_end((uint8_t *)&crc, 4) == DM_OK);

    char status[80];
    const uint16_t red = 0xF800, blue = 0x001F;
    const uint16_t *corner = buf + DM_WIDTH + 1;
    assert(!player_status(status, sizeof status));
    assert(player_start(1) == DM_OK);
    run(10);
    assert(*corner == red && player_status(status, sizeof status) && !strcmp(status, "Sequence: no name, step 1 of 2"));
    run(600);  // the hold time ends: halfway in the fade
    assert(*corner != red && *corner != blue && (*corner >> 11) > 0 && (*corner & 31) > 0);
    run(200);
    assert(*corner == blue && player_status(status, sizeof status) && strstr(status, "step 2 of 2"));
    // The overlay went without a redraw: the screen is the same as a full redraw of the content.
    static uint16_t full[DM_WIDTH * DM_HEIGHT];
    memcpy(full, buf, sizeof full);
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
    assert(!memcmp(full, buf, sizeof full));

    // Screen off: the hold time stops.
    player_sleep(true);
    run(5400);  // without the pause, step 1 would show now
    player_sleep(false);
    run(100);
    assert(*corner == blue);
    run(500);  // back to step 1 with a cut
    assert(*corner == red && strstr((player_status(status, sizeof status), status), "step 1 of 2"));

    player_stop();
    assert(!player_status(status, sizeof status) && *corner == red);
}

// After each step of the effects, the screen is the same as a full redraw: no particle stays behind.
static void effect_test(uint16_t *buf) {
    static uint16_t full[DM_WIDTH * DM_HEIGHT];
    uint8_t msg[] = {2, DM_FX_SNOW, 10, DM_FX_SPARKLE, 10, DM_TEXT, 255, 255, 255, 0, 0, 0, 48, 0, 0, 'H', 'i'};
    for (int pass = 0; pass < 2; pass++) {
        if (pass) msg[1] = DM_FX_FIREWORKS, msg[3] = DM_FX_LIGHTS;
        assert(content_apply(DM_EFFECT, msg, sizeof msg) == DM_OK);
        for (int k = 0; k < 40; k++) {
            run(DM_FX_TICK_MS * 3);
            memcpy(full, buf, sizeof full);
            lv_obj_invalidate(lv_screen_active());
            lv_refr_now(NULL);
            assert(!memcmp(full, buf, sizeof full));
        }
    }
    int lit = 0;
    for (int i = 0; i < DM_WIDTH * DM_HEIGHT; i++) lit += buf[i] != 0;
    assert(lit > 2000);  // the text alone has fewer pixels

    // Paused (the first picture of a transition): no effect. After the pause the effect starts again, and the
    // screen is the same as a full redraw.
    content_pause(true);
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
    lit = 0;
    for (int i = 0; i < DM_WIDTH * DM_HEIGHT; i++) lit += buf[i] != 0;
    assert(lit < 2000);
    content_pause(false);
    run(DM_FX_TICK_MS * 3);
    memcpy(full, buf, sizeof full);
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
    assert(!memcmp(full, buf, sizeof full));
    lit = 0;
    for (int i = 0; i < DM_WIDTH * DM_HEIGHT; i++) lit += buf[i] != 0;
    assert(lit > 2000);

    // A new text without effect: the particles go.
    const uint8_t text[] = {255, 255, 255, 0, 0, 0, 48, 0, 0, ' '};
    assert(content_apply(DM_TEXT, text, sizeof text) == DM_OK);
    run(DM_FX_TICK_MS * 3);
    for (int i = 0; i < DM_WIDTH * DM_HEIGHT; i++) assert(buf[i] == 0);
    assert(content_apply(DM_EFFECT, msg, 4) == DM_ERR_FORMAT);
    msg[0] = 3;  // more than two effects
    assert(content_apply(DM_EFFECT, msg, sizeof msg) == DM_ERR_FORMAT);
}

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
    player_test(buf);
    effect_test(buf);
    puts("content-test: all tests pass");
    return 0;
}

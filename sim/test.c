// Tests of the frame parser and the image decoder. Run: build/proto-test (or ctest).
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "calib.h"
#include "config.h"
#include "demo.h"
#include "effect.h"
#include "pin.h"
#include "preset.h"
#include "proto.h"
#include "seq.h"
#include "web.h"

static int calls, last_status;
static uint8_t last_type;
static uint32_t last_len;

static void cb(void *ctx, int status, uint8_t type, uint8_t *p, uint32_t len) {
    (void)ctx;
    calls++, last_status = status, last_type = type, last_len = len;
    free(p);
}

// A fake platform for web.c: the real PIN guard, and a record of the last applied message.
static dm_pin_guard web_guard;
static uint32_t web_now;
static int applied_type = -1, slept = -1;
static int fake_apply(uint8_t type, const uint8_t *p, uint32_t len) {
    (void)p, (void)len;
    applied_type = type;
    return DM_OK;
}
static int fake_pin(const char *pin, uint32_t *wait) {
    int r = dm_pin_check(&web_guard, pin, "1234", web_now);
    *wait = dm_pin_wait_ms(&web_guard, web_now);
    return r;
}
static void fake_status(char *b, size_t n) { snprintf(b, n, "Line \"one\"\nLine two"); }
static void fake_settings(menu_settings *s) { *s = (menu_settings){.brightness = 7, .sleep = 2, .pin = "1234"}; }
static void fake_sleep(uint8_t i) { slept = i; }
static void fake_nothing(void) {}
static void fake_random(uint8_t *b, size_t n) { memset(b, 0xAB, n); }

static web_response wr;
static int req(const char *method, const char *uri, const char *cookie, const char *body) {
    web_handle(method, uri, cookie, true, (const uint8_t *)body, body ? strlen(body) : 0, web_now, &wr);
    return wr.code;
}

static size_t frame(uint8_t *out, uint8_t type, const uint8_t *p, uint32_t len) {
    out[0] = 'D', out[1] = 'M', out[2] = type;
    for (int i = 0; i < 4; i++) out[3 + i] = (uint8_t)(len >> (8 * i));
    memcpy(out + 7, p, len);
    uint32_t c = dm_crc32(0, out + 2, 5 + len);
    for (int i = 0; i < 4; i++) out[7 + len + i] = (uint8_t)(c >> (8 * i));
    return 11 + len;
}

// A store in RAM, as the "sequence" partition: writes can only clear bits.
#define STORE_SIZE (64 * 1024)
static uint8_t store[STORE_SIZE];
static bool st_read(uint32_t off, void *b, uint32_t n) { return off + n <= STORE_SIZE && memcpy(b, store + off, n); }
static bool st_write(uint32_t off, const void *b, uint32_t n) {
    if (off + n > STORE_SIZE) return false;
    for (uint32_t i = 0; i < n; i++) store[off + i] &= ((const uint8_t *)b)[i];
    return true;
}
static bool st_erase(uint32_t off, uint32_t n) {
    assert(off % 4096 == 0 && n % 4096 == 0);
    return off + n <= STORE_SIZE && memset(store + off, 0xFF, n);
}

static uint8_t seq_data[4096];
static uint32_t seq_len, step_at[3], step_len[3];

// A sequence as the app encodes it (src/sequence.rs): a text, an image header and a text.
static void make_sequence(void) {
    static const uint8_t text[] = {255, 255, 255, 0, 0, 0, 96, 0, 0, 'H', 'i'};
    static const uint8_t image[] = {16, 0, 16, 0, 1, 0, 2, 0, 0, 0, 0, 0x78, 0x9C};  // header; not inflated
    const uint8_t *payload[3] = {text, image, text};
    const uint32_t plen[3] = {sizeof text, sizeof image, sizeof text};
    uint8_t *q = seq_data;
    *q++ = DM_SEQ_VERSION, *q++ = 1, *q++ = 3, *q++ = 0, *q++ = 5;
    memcpy(q, "Lunch", 5), q += 5;
    for (int i = 0; i < 3; i++) {
        step_at[i] = (uint32_t)(q - seq_data), step_len[i] = 12 + plen[i];
        *q++ = i == 1 ? DM_IMAGE : DM_TEXT, *q++ = (uint8_t)(i + 1), *q++ = 0x58, *q++ = 0x02;  // 600 ms
        uint32_t hold = 5000;
        for (int k = 0; k < 4; k++) *q++ = (uint8_t)(hold >> (8 * k));
        for (int k = 0; k < 4; k++) *q++ = (uint8_t)(plen[i] >> (8 * k));
        memcpy(q, payload[i], plen[i]), q += plen[i];
    }
    seq_len = (uint32_t)(q - seq_data);
}

static int send_begin(uint32_t total) {
    uint8_t p[4 + 10];
    for (int k = 0; k < 4; k++) p[k] = (uint8_t)(total >> (8 * k));
    memcpy(p + 4, seq_data, 10);
    return dm_seq_begin(p, sizeof p);
}

static int send_step(uint16_t index, int i, uint32_t cut) {
    uint8_t p[2 + 64];
    p[0] = (uint8_t)index, p[1] = (uint8_t)(index >> 8);
    memcpy(p + 2, seq_data + step_at[i], step_len[i]);
    return dm_seq_add(p, 2 + step_len[i] - cut);
}

static int send_end(uint32_t crc) {
    uint8_t p[4];
    for (int k = 0; k < 4; k++) p[k] = (uint8_t)(crc >> (8 * k));
    return dm_seq_end(p, 4);
}

static int send_all(void) {
    int r = send_begin(seq_len);
    for (int i = 0; i < 3 && r == DM_OK; i++) r = send_step((uint16_t)i, i, 0);
    return r == DM_OK ? send_end(dm_crc32(0, seq_data, seq_len)) : r;
}

static void seq_tests(void) {
    static const dm_seq_store st = {st_read, st_write, st_erase, STORE_SIZE};
    static dm_seq q;
    dm_seq_init(&st);
    make_sequence();
    memset(store, 0xFF, sizeof store);
    assert(dm_seq_load(&q) != DM_OK);

    // Good data: stored, loaded, the payloads read back.
    assert(send_all() == DM_OK);
    assert(dm_seq_load(&q) == DM_OK && q.count == 3 && q.random && !strcmp(q.name, "Lunch"));
    assert(q.steps[1].type == DM_IMAGE && q.steps[1].transition == DM_SLIDE && q.steps[1].transition_ms == 600);
    assert(q.steps[2].hold_ms == 5000 && q.steps[2].len == step_len[2] - 12);
    uint8_t back[64];
    assert(dm_seq_read(&q.steps[2], back) && !memcmp(back, seq_data + step_at[2] + 12, q.steps[2].len));

    // After a TEXT or IMAGE, the sequence does not play again.
    dm_seq_deactivate();
    assert(dm_seq_load(&q) != DM_OK);
    assert(send_all() == DM_OK && dm_seq_load(&q) == DM_OK);

    // A damaged store.
    store[DM_SEQ_DATA + step_at[2] + 13] ^= 1;
    assert(dm_seq_load(&q) == DM_ERR_CRC);

    // No SEQ_BEGIN, a wrong index, cut data, a wrong CRC, missing steps.
    assert(send_all() == DM_OK);
    assert(send_end(0) == DM_ERR_FORMAT && send_step(0, 0, 0) == DM_ERR_FORMAT);
    assert(send_begin(seq_len) == DM_OK);
    assert(dm_seq_load(&q) != DM_OK);  // SEQ_BEGIN ends the old sequence
    assert(send_step(1, 1, 0) == DM_ERR_FORMAT);
    assert(send_step(0, 0, 1) == DM_ERR_FORMAT);
    assert(send_step(0, 0, 0) == DM_OK && send_step(0, 0, 0) == DM_ERR_FORMAT);
    assert(send_end(dm_crc32(0, seq_data, seq_len)) == DM_ERR_FORMAT);
    assert(send_begin(seq_len) == DM_OK);
    for (int i = 0; i < 3; i++) assert(send_step((uint16_t)i, i, 0) == DM_OK);
    assert(send_end(dm_crc32(0, seq_data, seq_len) ^ 1) == DM_ERR_CRC);
    assert(dm_seq_load(&q) != DM_OK);

    // Bad headers: version, count, length; too large for the store; a step longer than the total.
    seq_data[0] = 2;
    assert(send_begin(seq_len) == DM_ERR_FORMAT);
    seq_data[0] = DM_SEQ_VERSION, seq_data[2] = 65;
    assert(send_begin(seq_len) == DM_ERR_FORMAT);
    seq_data[2] = 3;
    assert(send_begin(10) == DM_ERR_FORMAT && send_begin(STORE_SIZE) == DM_ERR_SIZE);
    assert(send_begin(10 + 36) == DM_OK && send_step(0, 0, 0) == DM_OK && send_step(1, 1, 0) == DM_ERR_SIZE);

    // A bad step: transition, hold time, payload.
    assert(send_begin(seq_len) == DM_OK);
    seq_data[step_at[0] + 1] = DM_TRANSITIONS;
    assert(send_step(0, 0, 0) == DM_ERR_FORMAT);
    seq_data[step_at[0] + 1] = DM_FADE, seq_data[step_at[0] + 5] = 0;  // hold 136 ms
    assert(send_step(0, 0, 0) == DM_ERR_FORMAT);
    seq_data[step_at[0] + 5] = 0x13, seq_data[step_at[0] + 12 + 6] = 0;  // text size 0
    assert(send_step(0, 0, 0) == DM_ERR_FORMAT);
    make_sequence();

    // The parser takes a SEQ_STEP with a full payload.
    {
        dm_parser pp;
        dm_parser_init(&pp, cb, NULL);
        uint32_t n = DM_MAX_FRAME;
        uint8_t *f = calloc(1, 11 + (size_t)n);
        size_t fl = frame(f, DM_SEQ_STEP, f + 7, n);
        calls = 0;
        dm_parser_feed(&pp, f, fl);
        assert(calls == 1 && last_status == DM_OK && last_len == n);
        free(f);
    }

    // Random order: never the same step two times, each step comes.
    uint32_t seed = 1;
    int seen[3] = {0}, i = 0;
    for (int k = 0; k < 300; k++) {
        int n = dm_seq_next(3, true, (uint16_t)i, &seed);
        assert(n != i && n < 3);
        seen[n]++, i = n;
    }
    assert(seen[0] > 50 && seen[1] > 50 && seen[2] > 50);
    assert(dm_seq_next(3, false, 2, &seed) == 0 && dm_seq_next(1, true, 0, &seed) == 0);
}

// The built-in sequence: it goes through the same checks as a sequence from the app, and each payload decodes.
static void demo_tests(void) {
    static const dm_seq_store st = {st_read, st_write, st_erase, STORE_SIZE};
    static dm_seq q;
    static uint8_t payload[4096];
    dm_seq_init(&st);
    memset(store, 0xFF, sizeof store);
    assert(dm_demo_install() == DM_OK);
    assert(dm_seq_load(&q) == DM_OK && q.count == 4 && !q.random && !strcmp(q.name, "Welcome"));
    for (int i = 0; i < q.count; i++) {
        const dm_seq_step *s = &q.steps[i];
        assert(s->len <= sizeof payload && dm_seq_read(s, payload));
        if (s->type == DM_TEXT) {
            dm_text t;
            assert(dm_text_parse(payload, s->len, &t) == DM_OK && t.size >= 100);
            continue;
        }
        dm_image im;
        assert(s->type == DM_IMAGE && dm_image_decode(payload, s->len, &im) == DM_OK);
        assert(im.w == 16 && im.h == 16 && im.colors == 16 && im.data[3 * 6] == 0xFF);  // palette 6: yellow
        uint16_t delay;
        const uint8_t *px = dm_image_frame(&im, 0, &delay);
        assert(px[0] == 0 && px[i == 0 ? 5 : 18] == 3);  // background, then the dark outline (smile, heart)
        if (i == 0) assert(im.frames == 2 && delay == 2500 && dm_image_frame(&im, 1, &delay) && delay == 400);
        free(im.data);
    }
    // A text from the app ends it, as a sequence from the app.
    dm_seq_deactivate();
    assert(dm_seq_load(&q) != DM_OK);
}

// A checksum of the rectangles of all four effects for 300 steps. src/effects.rs of DoorMoji Studio has the same
// test with the same value: the preview of the app shows what the display shows.
static uint32_t effect_checksum(void) {
    static dm_fx fx;
    static dm_fx_item items[DM_FX_ITEMS];
    const dm_effect runs[] = {{2, {DM_FX_SNOW, DM_FX_FIREWORKS}, {5, 10}}, {2, {DM_FX_SPARKLE, DM_FX_LIGHTS}, {5, 5}}};
    uint32_t sum = 0;
    for (int t = 0; t < 600; t++) {
        if (t % 300 == 0) dm_fx_init(&fx, &runs[t / 300]);
        dm_fx_step(&fx);
        size_t n = dm_fx_items(&fx, items, DM_FX_ITEMS);
        for (size_t i = 0; i < n; i++) {
            const dm_fx_item *it = &items[i];
            sum = sum * 31u + (uint32_t)(it->x * 7 + it->y * 13 + it->w + it->h * 3 + it->radius * 5 + it->opa * 11) +
                  it->color;
        }
    }
    return sum;
}

static void effect_tests(void) {
    dm_effect e;
    const uint8_t good[] = {2, DM_FX_SNOW, 1, DM_FX_LIGHTS, 10, DM_TEXT, 1, 2, 3};
    assert(dm_effect_parse(good, sizeof good, &e) == DM_OK && e.count == 2 && e.id[1] == DM_FX_LIGHTS);
    assert(e.amount[1] == 10 && e.type == DM_TEXT && e.payload == good + 6 && e.len == 3);
    assert(dm_effect_parse(good, 6, &e) == DM_OK && e.len == 0);
    assert(dm_effect_parse(good, 5, &e) == DM_ERR_FORMAT && dm_effect_parse(good, 0, &e) == DM_ERR_FORMAT);
    // Count, id, amount, content type.
    const uint8_t bad[][6] = {{0, DM_TEXT}, {3, 1, 1, 1, 1, 1}, {1, 0, 1, DM_TEXT}, {1, DM_FX_COUNT, 1, DM_TEXT},
                              {1, 1, 0, DM_TEXT}, {1, 1, 11, DM_TEXT}, {1, 1, 1, DM_EFFECT}, {1, 1, 1, DM_PIN}};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) assert(dm_effect_parse(bad[i], 6, &e) == DM_ERR_FORMAT);

    // An EFFECT step in a sequence: the display checks the effects and the TEXT in it.
    static const dm_seq_store st = {st_read, st_write, st_erase, STORE_SIZE};
    static dm_seq q;
    dm_seq_init(&st);
    const uint8_t text[] = {255, 255, 255, 0, 0, 0, 96, 0, 0, 'H', 'i'};
    uint8_t data[64] = {DM_SEQ_VERSION, 0, 1, 0, 0}, step[2 + 64] = {0, 0};
    uint32_t plen = 3 + sizeof text, len = 5 + 12 + plen;
    uint8_t head[12] = {DM_EFFECT, DM_FADE, 0, 0, 0xE8, 0x03, 0, 0, (uint8_t)plen, 0, 0, 0};
    memcpy(data + 5, head, 12);
    data[17] = 1, data[18] = DM_FX_SNOW, data[19] = 3, data[20] = DM_TEXT;
    memcpy(data + 21, text, sizeof text);
    uint8_t begin[9] = {(uint8_t)len, 0, 0, 0, DM_SEQ_VERSION, 0, 1, 0, 0};
    memcpy(step + 2, data + 5, len - 5);
    assert(dm_seq_begin(begin, 9) == DM_OK && dm_seq_add(step, 2 + len - 5) == DM_OK);
    uint32_t crc = dm_crc32(0, data, len);
    assert(send_end(crc) == DM_OK && dm_seq_load(&q) == DM_OK && q.steps[0].type == DM_EFFECT);
    // Step bytes: index (2), step header (12), effect count, id, amount, content type, the TEXT payload.
    step[2 + 12 + 4 + 6] = 0;  // font size 0
    assert(dm_seq_begin(begin, 9) == DM_OK && dm_seq_add(step, 2 + len - 5) == DM_ERR_FORMAT);
    step[2 + 12 + 4 + 6] = 96, step[2 + 12 + 1] = 0;  // effect id 0
    assert(dm_seq_begin(begin, 9) == DM_OK && dm_seq_add(step, 2 + len - 5) == DM_ERR_FORMAT);
    step[2 + 12 + 1] = DM_FX_SNOW;
    assert(dm_seq_begin(begin, 9) == DM_OK && dm_seq_add(step, 2 + len - 5) == DM_OK);

    // The simulation: counts, the screen, the item limit.
    static dm_fx fx;
    static dm_fx_item items[DM_FX_ITEMS];
    e = (dm_effect){1, {DM_FX_SNOW}, {5}};
    dm_fx_init(&fx, &e);
    for (int t = 0; t < 1000; t++) dm_fx_step(&fx);
    assert(dm_fx_items(&fx, items, DM_FX_ITEMS) == 60);
    for (int i = 0; i < 60; i++) assert(items[i].x >= -6 && items[i].x <= DM_WIDTH && items[i].y >= -6 && items[i].y <= DM_HEIGHT);

    e = (dm_effect){1, {DM_FX_FIREWORKS}, {10}};
    dm_fx_init(&fx, &e);
    size_t most = 0;
    for (int t = 0; t < 900; t++) {
        dm_fx_step(&fx);
        size_t n = dm_fx_items(&fx, items, DM_FX_ITEMS);
        if (n > most) most = n;
        for (size_t i = 0; i < n; i++) assert(items[i].opa > 0);
    }
    assert(most > 32 && most <= DM_FX_PARTICLES);  // a rocket exploded

    e = (dm_effect){1, {DM_FX_LIGHTS}, {1}};
    dm_fx_init(&fx, &e);
    assert(dm_fx_items(&fx, items, DM_FX_ITEMS) == DM_WIDTH / 4 + 3 * 10);
    e = (dm_effect){2, {DM_FX_LIGHTS, DM_FX_LIGHTS}, {10, 10}};
    dm_fx_init(&fx, &e);
    assert(dm_fx_items(&fx, items, DM_FX_ITEMS) <= DM_FX_ITEMS && dm_fx_items(&fx, items, 100) == 100);

    assert(effect_checksum() == 0xCE7BEAA8u);
}

// The transitions: from red to blue. out must change only inside the areas that dm_transition reports.
#define PX (DM_WIDTH * DM_HEIGHT)
static uint16_t from_px[PX], to_px[PX], out_px[PX], prev_px[PX], direct_px[PX];
static uint8_t dirty_mask[PX];
static void mark(void *ctx, int x0, int y0, int x1, int y1) {
    (void)ctx;
    assert(x0 >= 0 && y0 >= 0 && x1 < DM_WIDTH && y1 < DM_HEIGHT && x0 <= x1 && y0 <= y1);
    for (int y = y0; y <= y1; y++) memset(dirty_mask + y * DM_WIDTH + x0, 1, (size_t)(x1 - x0 + 1));
}
static void ignore(void *ctx, int x0, int y0, int x1, int y1) { (void)ctx, (void)x0, (void)y0, (void)x1, (void)y1; }

// Each changed pixel is in a marked area, also for pictures with detail: a flap or a disc shows other rows.
static void transition_dirty_tests(void) {
    for (int i = 0; i < PX; i++) from_px[i] = (uint16_t)(i * 2654435761u >> 16), to_px[i] = (uint16_t)(i * 40503u);
    for (uint8_t kind = 0; kind < DM_TRANSITIONS; kind++) {
        memcpy(out_px, from_px, sizeof out_px);
        for (int k = 1; k <= 20; k++) {
            memcpy(prev_px, out_px, sizeof out_px);
            memset(dirty_mask, 0, sizeof dirty_mask);
            dm_transition(kind, from_px, to_px, out_px, (k - 1) / 20.0f, k / 20.0f, mark, NULL);
            for (int i = 0; i < PX; i++) assert(out_px[i] == prev_px[i] || dirty_mask[i]);
        }
        assert(!memcmp(out_px, to_px, sizeof out_px));
    }
}

static void transition_tests(void) {
    int box[4];
    for (int i = 0; i < PX; i++) from_px[i] = to_px[i] = 0x1234;
    assert(!dm_diff_box(from_px, to_px, box));
    to_px[10 * DM_WIDTH + 700] = 0, to_px[300 * DM_WIDTH + 5] = 0, to_px[200 * DM_WIDTH + 400] = 0;
    assert(dm_diff_box(from_px, to_px, box) && box[0] == 5 && box[1] == 10 && box[2] == 700 && box[3] == 300);
    to_px[PX - 1] = 0;  // the last pixel
    assert(dm_diff_box(from_px, to_px, box) && box[2] == DM_WIDTH - 1 && box[3] == DM_HEIGHT - 1);
    for (int i = 0; i < PX; i++) from_px[i] = 0xF800, to_px[i] = 0x001F;
    for (uint8_t kind = 0; kind < DM_TRANSITIONS; kind++) {
        memcpy(out_px, from_px, sizeof out_px);
        float t0 = 0;
        for (int k = 1; k <= 20; k++) {
            float t1 = k / 20.0f;
            memcpy(prev_px, out_px, sizeof out_px);
            memset(dirty_mask, 0, sizeof dirty_mask);
            dm_transition(kind, from_px, to_px, out_px, t0, t1, mark, NULL);
            for (int i = 0; i < PX; i++) assert(out_px[i] == prev_px[i] || dirty_mask[i]);
            // The same picture as one step from the start.
            memcpy(direct_px, from_px, sizeof direct_px);
            dm_transition(kind, from_px, to_px, direct_px, 0, t1, ignore, NULL);
            assert(!memcmp(direct_px, out_px, sizeof out_px));
            if (k == 10 && kind != DM_CUT && kind != DM_FADE) {
                int old = 0, new = 0;
                for (int i = 0; i < PX; i++) old += out_px[i] == 0xF800, new += out_px[i] == 0x001F;
                assert(old > 0 && new > 0);
            }
            if (k == 10 && kind == DM_FADE) assert(out_px[0] == (15 << 11 | 15));
            // As in the app: black lines between the 8 cards, during all of the transition.
            if (kind == DM_FLIP_CLOCK && k < 20)
                for (int c = 1; c < 8; c++)
                    for (int y = 0; y < DM_HEIGHT; y++) assert(out_px[y * DM_WIDTH + c * DM_WIDTH / 8] == 0);
            t0 = t1;
        }
        assert(!memcmp(out_px, to_px, sizeof out_px));
    }
    // dm_transition_area: strips of 12 lines and odd rectangles give the same pixels as the full screen (the player
    // draws into the strips of LVGL).
    for (int i = 0; i < PX; i++) from_px[i] = (uint16_t)(i * 2654435761u >> 7), to_px[i] = (uint16_t)(i * 7 + i / 800);
    static uint16_t strip[37 * 64];
    for (uint8_t kind = 0; kind < DM_TRANSITIONS; kind++)
        for (int k = 0; k <= 4; k++) {
            float t = k / 4.0f - 0.13f;
            dm_transition_area(kind, from_px, to_px, t, direct_px, DM_WIDTH, 0, 0, DM_WIDTH - 1, DM_HEIGHT - 1);
            for (int y = 0; y < DM_HEIGHT; y += 12)
                dm_transition_area(kind, from_px, to_px, t, out_px + y * DM_WIDTH, DM_WIDTH, 0, y, DM_WIDTH - 1, y + 11);
            assert(!memcmp(direct_px, out_px, sizeof out_px));
            for (int y = 0; y < DM_HEIGHT - 37; y += 53)
                for (int x = 0; x < DM_WIDTH - 37; x += 61) {
                    dm_transition_area(kind, from_px, to_px, t, strip, 37, x, y, x + 36, y + 36);
                    for (int r = 0; r < 37; r++) assert(!memcmp(strip + r * 37, direct_px + (y + r) * DM_WIDTH + x, 37 * 2));
                }
        }
}

// The quick statuses in a store as large as their area (preset.c), with a byte count of the writes.
static uint8_t *pstore;
static bool ps_read(uint32_t off, void *b, uint32_t n) { return off + n <= DM_PRESET_AREA && memcpy(b, pstore + off, n); }
static bool ps_write(uint32_t off, const void *b, uint32_t n) {
    if (off + n > DM_PRESET_AREA) return false;
    for (uint32_t i = 0; i < n; i++) pstore[off + i] &= ((const uint8_t *)b)[i];
    return true;
}
static bool ps_erase(uint32_t off, uint32_t n) {
    assert(off % 4096 == 0 && n % 4096 == 0);
    return off + n <= DM_PRESET_AREA && memset(pstore + off, 0xFF, n);
}

static uint32_t preset_msg(uint8_t *out, uint8_t i, const char *label, uint8_t type, const uint8_t *c, uint32_t n) {
    uint32_t l = (uint32_t)strlen(label);
    out[0] = i, out[1] = (uint8_t)l;
    memcpy(out + 2, label, l);
    out[2 + l] = type;
    if (n) memcpy(out + 3 + l, c, n);
    return 3 + l + n;
}

static void test_calib(void) {
    static uint16_t lut[65536];
    dm_calib c = DM_CALIB_NEUTRAL;
    assert(dm_calib_neutral(&c));
    static const uint8_t ok[6] = {0, 150, 200, 50, 80, 150}, high[6] = {100, 151, 100, 100, 100, 100};
    assert(dm_calib_parse(ok, 6, &c) && c.saturation == 0 && c.gamma == 200 && c.green == 80 && c.blue == 150);
    dm_calib keep = c;
    assert(!dm_calib_parse(high, 6, &c) && !dm_calib_parse(ok, 5, &c) && !dm_calib_parse(ok, 7, &c));
    assert(memcmp(&c, &keep, sizeof c) == 0);  // a refused payload changes nothing
    c = (dm_calib)DM_CALIB_NEUTRAL;
    dm_calib_lut(&c, lut);
    for (uint32_t i = 0; i < 65536; i++) assert(lut[i] == i);  // neutral changes no colour
    c.green = 80;  // less green: white loses green, red stays
    assert(!dm_calib_neutral(&c));
    dm_calib_lut(&c, lut);
    assert(lut[0xFFFF] >> 11 == 31 && (lut[0xFFFF] >> 5 & 63) < 55 && (lut[0xFFFF] & 31) == 31 && lut[0] == 0);
    c = (dm_calib)DM_CALIB_NEUTRAL, c.saturation = 0;  // grey: the three channels equal
    dm_calib_lut(&c, lut);
    uint16_t red = lut[0xF800];
    assert((red >> 11) * 2 == ((red >> 5) & 63) || (red >> 11) * 2 + 1 == ((red >> 5) & 63));
    c = (dm_calib)DM_CALIB_NEUTRAL, c.gamma = 200;  // darker mid tones, same ends
    dm_calib_lut(&c, lut);
    assert(lut[0xFFFF] == 0xFFFF && lut[0] == 0 && (lut[0x8410] >> 11) < 16);
    // Values from flash into their limits.
    c = (dm_calib){255, 0, 0, 255, 10, 151};
    dm_calib_clamp(&c);
    assert(c.saturation == 200 && c.contrast == 50 && c.gamma == 50 && c.red == 150 && c.green == 50 && c.blue == 150);
}

static void test_names_and_presets(void) {
    // Names and labels: UTF-8 without control characters.
    assert(dm_utf8_ok((const uint8_t *)"T\xC3\xBCr \xF0\x9F\x9A\xAA", 9));
    assert(!dm_utf8_ok((const uint8_t *)"a\nb", 3) && !dm_utf8_ok((const uint8_t *)"\x7F", 1));
    assert(!dm_utf8_ok((const uint8_t *)"\xC3", 1) && !dm_utf8_ok((const uint8_t *)"\xC0\xAF", 2));  // cut, overlong
    assert(!dm_utf8_ok((const uint8_t *)"\xED\xA0\x80", 3) && !dm_utf8_ok((const uint8_t *)"\xC2\x85", 2));  // surrogate, C1
    assert(dm_name_check((const uint8_t *)"Front door", 10) == DM_OK);
    assert(dm_name_check((const uint8_t *)"", 0) == DM_ERR_FORMAT);
    assert(dm_name_check((const uint8_t *)" door", 5) == DM_ERR_FORMAT && dm_name_check((const uint8_t *)"door ", 5) == DM_ERR_FORMAT);
    assert(dm_name_check((const uint8_t *)"0123456789012345678901234", 25) == DM_ERR_FORMAT);
    assert(dm_name_check((const uint8_t *)"012345678901234567890123", 24) == DM_OK);

    // No store: the built-in quick statuses.
    uint8_t type, m[256];
    uint32_t n;
    dm_preset_init(NULL, 0);
    assert(!strcmp(dm_preset_label(0), "Come in") && !strcmp(dm_preset_label(9), ""));
    uint8_t *q = dm_preset_load(0, &type, &n);
    dm_text t;
    assert(q && type == DM_TEXT && dm_text_parse(q, n, &t) == DM_OK && t.text_len == 7 && !memcmp(t.text, "Come in", 7));
    free(q);
    assert(!dm_preset_load(DM_PRESETS, &type, &n));
    assert(dm_preset_set(m, preset_msg(m, 0, "", 0, NULL, 0)) == DM_ERR_FORMAT);  // no store

    pstore = malloc(DM_PRESET_AREA);
    assert(pstore);
    memset(pstore, 0xFF, DM_PRESET_AREA);
    static const dm_seq_store ps = {ps_read, ps_write, ps_erase, DM_PRESET_AREA};
    dm_preset_init(&ps, 0);
    assert(!strcmp(dm_preset_label(0), "Come in") && !strcmp(dm_preset_label(5), "In a meeting"));  // erased flash

    static const uint8_t text[] = {255, 255, 255, 0, 0, 0, 64, 0, 1, 'B', 'a', 'c', 'k'};
    assert(dm_preset_set(m, preset_msg(m, 5, "Back soon", DM_TEXT, text, sizeof text)) == DM_OK);
    dm_preset_refresh();
    assert(!strcmp(dm_preset_label(5), "Back soon"));
    q = dm_preset_load(5, &type, &n);
    assert(q && type == DM_TEXT && n == sizeof text && !memcmp(q, text, n));
    free(q);
    // Bad messages change nothing.
    assert(dm_preset_set(m, preset_msg(m, 6, "x", DM_TEXT, text, sizeof text)) == DM_ERR_FORMAT);  // index
    assert(dm_preset_set(m, preset_msg(m, 1, "", DM_TEXT, text, sizeof text)) == DM_ERR_FORMAT);   // no label
    assert(dm_preset_set(m, preset_msg(m, 1, "a\tb", DM_TEXT, text, sizeof text)) == DM_ERR_FORMAT);
    assert(dm_preset_set(m, preset_msg(m, 1, "x", DM_PIN, text, sizeof text)) == DM_ERR_FORMAT);   // type
    assert(dm_preset_set(m, preset_msg(m, 1, "x", DM_TEXT, text, 5)) != DM_OK);                     // short text
    assert(dm_preset_set(m, preset_msg(m, 1, "x", 0, text, 1)) == DM_ERR_FORMAT);                  // reset with data
    m[1] = 200;
    assert(dm_preset_set(m, 10) == DM_ERR_FORMAT && dm_preset_set(m, 2) == DM_ERR_FORMAT);         // label length
    uint8_t *big = malloc(DM_PRESET_MAX + 40);
    assert(big);
    big[0] = 2, big[1] = 1, big[2] = 'x', big[3] = DM_IMAGE;
    assert(dm_preset_set(big, 4 + DM_PRESET_MAX + 1) == DM_ERR_SIZE);
    free(big);
    dm_preset_refresh();
    assert(!strcmp(dm_preset_label(1), "Busy") && !strcmp(dm_preset_label(2), "Do not disturb"));
    // A changed byte in flash: the built-in quick status.
    pstore[5 * DM_PRESET_SLOT + DM_PRESET_DATA + 9] = 'X';
    q = dm_preset_load(5, &type, &n);
    assert(q && type == DM_TEXT && n != sizeof text);
    free(q);
    // A label in flash with a control character is not used.
    pstore[5 * DM_PRESET_SLOT + 14] &= 0x01;
    dm_preset_refresh();
    assert(!strcmp(dm_preset_label(5), "In a meeting"));
    // Reset.
    assert(dm_preset_set(m, preset_msg(m, 4, "Gone", DM_TEXT, text, sizeof text)) == DM_OK);
    assert(dm_preset_set(m, preset_msg(m, 4, "", 0, NULL, 0)) == DM_OK);
    dm_preset_refresh();
    assert(!strcmp(dm_preset_label(4), "Away"));
    dm_preset_init(NULL, 0);
    free(pstore);
}

int main(void) {
    // The check value of CRC-32 (zlib): the app computes the same.
    assert(dm_crc32(0, (const uint8_t *)"123456789", 9) == 0xCBF43926);

    dm_parser p;
    dm_parser_init(&p, cb, NULL);
    uint8_t buf[256];
    uint8_t text[] = {255, 255, 255, 0, 0, 0, 64, 0, 1, 'H', 'i'};
    size_t n = frame(buf, DM_TEXT, text, sizeof text);

    // Byte by byte, after noise: one message.
    uint8_t noise[] = {'D', 'x', 'M', 0};
    dm_parser_feed(&p, noise, sizeof noise);
    for (size_t i = 0; i < n; i++) dm_parser_feed(&p, buf + i, 1);
    assert(calls == 1 && last_status == DM_OK && last_type == DM_TEXT && last_len == sizeof text);

    // A bad CRC: an error, and the next message is good again.
    buf[n - 1] ^= 1;
    dm_parser_feed(&p, buf, n);
    assert(calls == 2 && last_status == DM_ERR_CRC);
    buf[n - 1] ^= 1;
    dm_parser_feed(&p, buf, n);
    assert(calls == 3 && last_status == DM_OK);

    // Too large: refused at the header, the payload bytes are skipped.
    uint8_t big[11] = {'D', 'M', DM_IMAGE, 0, 0, 0x20, 0};
    dm_parser_feed(&p, big, 7);
    assert(calls == 4 && last_status == DM_ERR_SIZE);

    // The result frame passes its own parser.
    dm_parser_reset(&p);
    uint8_t r[12];
    dm_parser_feed(&p, r, dm_result_frame(r, DM_ERR_BUSY));
    assert(calls == 5 && last_type == DM_RESULT && last_len == 1);

    dm_text t;
    assert(dm_text_parse(text, sizeof text, &t) == DM_OK && t.size == 64 && t.scroll && t.text_len == 2);
    assert(dm_text_parse(text, 5, &t) == DM_ERR_FORMAT);
    // Build is the reverse of parse: the bytes are equal; a too small buffer gives 0.
    uint8_t built[sizeof text];
    assert(dm_text_build(&t, built, sizeof built) == sizeof text && !memcmp(built, text, sizeof text));
    assert(dm_text_build(&t, built, sizeof text - 1) == 0 && dm_text_build(&t, built, 8) == 0);

    // Image: 2 x 1, 2 frames, 2 colours.
    uint8_t raw[] = {255, 0, 0, 0, 0, 255, /* frame 0 */ 100, 0, 0, 1, /* frame 1 */ 200, 0, 1, 0};
    uint8_t img[64] = {2, 0, 1, 0, 2, 0, 2, 0, 9, 9, 9};
    uLongf zn = sizeof img - 11;
    assert(compress(img + 11, &zn, raw, sizeof raw) == Z_OK);
    dm_image im;
    assert(dm_image_decode(img, 11 + (uint32_t)zn, &im) == DM_OK);
    uint16_t delay;
    const uint8_t *f1 = dm_image_frame(&im, 1, &delay);
    assert(delay == 200 && f1[0] == 1 && f1[1] == 0 && im.bg.r == 9);
    free(im.data);

    // An index outside the palette is refused.
    raw[sizeof raw - 1] = 2;
    zn = sizeof img - 11;
    compress(img + 11, &zn, raw, sizeof raw);
    assert(dm_image_decode(img, 11 + (uint32_t)zn, &im) == DM_ERR_FORMAT);

    // Too many pixels for the memory.
    uint8_t huge[11] = {0x20, 3, 0xE0, 1, 100, 0, 1, 0};
    assert(dm_image_decode(huge, 11, &im) == DM_ERR_SIZE);

    // PIN: format, compare, and the lock after the free tries.
    assert(dm_pin_valid("1234") && dm_pin_valid("12345678"));
    assert(!dm_pin_valid("123") && !dm_pin_valid("123456789") && !dm_pin_valid("12a4") && !dm_pin_valid(""));
    // The grace time of the touch menu: also over the wrap of the ms tick.
    assert(dm_pin_in_grace(true, 1000, 60000, 60999) && !dm_pin_in_grace(true, 1000, 60000, 61000));
    assert(!dm_pin_in_grace(false, 1000, 60000, 2000) && !dm_pin_in_grace(true, 1000, 0, 1000));
    assert(dm_pin_in_grace(true, UINT32_MAX - 10, 60000, 100) && !dm_pin_in_grace(true, UINT32_MAX - 10, 60000, 60000));
    dm_pin_guard g = {0};
    uint32_t now = UINT32_MAX - 5000;  // the tick wraps during the test
    assert(dm_pin_check(&g, "1234", "1234", now) == DM_PIN_OK);
    assert(dm_pin_check(&g, "123", "1234", now) == DM_PIN_WRONG);    // a prefix is wrong
    assert(dm_pin_check(&g, "12345", "1234", now) == DM_PIN_WRONG);  // a longer PIN is wrong
    for (int i = 2; i < DM_PIN_FREE_TRIES; i++) assert(dm_pin_check(&g, "0000", "1234", now) == DM_PIN_WRONG);
    assert(!dm_pin_wait_ms(&g, now));
    assert(dm_pin_check(&g, "0000", "1234", now) == DM_PIN_WRONG);  // the first try over the limit locks
    assert(dm_pin_wait_ms(&g, now) == DM_PIN_LOCK_S * 1000u);
    assert(dm_pin_check(&g, "1234", "1234", now + 1000) == DM_PIN_LOCKED);  // even the correct PIN
    now += DM_PIN_LOCK_S * 1000u;
    assert(!dm_pin_wait_ms(&g, now));
    assert(dm_pin_check(&g, "0000", "1234", now) == DM_PIN_WRONG);
    assert(dm_pin_wait_ms(&g, now) == 2u * DM_PIN_LOCK_S * 1000u);  // double
    for (int i = 0; i < 20; i++) g.locked = false, dm_pin_check(&g, "0000", "1234", now);
    assert(dm_pin_wait_ms(&g, now) == DM_PIN_LOCK_MAX_S * 1000u);  // capped
    g.locked = false;
    assert(dm_pin_check(&g, "1234", "1234", now) == DM_PIN_OK && g.wrong == 0);

    // Web: the page is public; the API needs the header, a login and a valid session cookie.
    static const web_platform wp = {fake_apply, fake_pin, fake_status, fake_settings, fake_sleep, fake_nothing,
                                    fake_nothing, fake_random};
    test_names_and_presets();
    test_calib();
    web_init(&wp);
    web_now = 1000;
    assert(req("GET", "/", NULL, NULL) == 200 && wr.len > 1000 && strstr(wr.body, "<title>DoorMoji</title>"));
    assert(req("GET", "/b612.ttf", NULL, NULL) == 200 && wr.len > 50000 && !strcmp(wr.type, "font/ttf"));
    web_handle("GET", "/api/status", NULL, false, NULL, 0, web_now, &wr);
    assert(wr.code == 403);                                   // no X-DoorMoji header
    assert(req("GET", "/api/status", NULL, NULL) == 401);     // no login
    assert(req("POST", "/api/login", NULL, "0000") == 403);   // wrong PIN
    assert(req("POST", "/api/login", NULL, "123456789") == 403 && !wr.cookie[0]);
    assert(req("POST", "/api/login", NULL, "1234") == 200);
    char cookie[80];
    snprintf(cookie, sizeof cookie, "other=1; %.35s", wr.cookie);  // "dm=" + 32 hex
    assert(!strncmp(wr.cookie, "dm=abababab", 11) && strstr(wr.cookie, "HttpOnly") && strstr(wr.cookie, "SameSite=Strict"));
    assert(req("GET", "/api/status", cookie, NULL) == 200);
    assert(strstr(wr.body, "\"status\":\"Line \\\"one\\\"\\nLine two\"") && strstr(wr.body, "\"sleep\":2"));
    assert(strstr(wr.body, "\"default_pin\":true") && strstr(wr.body, "\"text\":\"Come in\""));
    assert(req("GET", "/api/status", "dm=abababababababababababababababab", NULL) == 200);
    assert(req("GET", "/api/status", "xdm=abababababababababababababababab", NULL) == 401);  // other cookie name
    assert(req("GET", "/api/status", "dm=abababababababababababababababac", NULL) == 401);  // other token
    assert(req("GET", "/api/status", "dm=ababababababababababababababababX", NULL) == 401); // longer token
    assert(req("POST", "/api/send?type=1", cookie, "x") == 200 && applied_type == DM_TEXT && strstr(wr.body, "\"status\":0"));
    assert(req("POST", "/api/send?type=4", cookie, "2580") == 200 && applied_type == DM_PIN);
    assert(req("POST", "/api/send?type=128", cookie, "x") == 400 && req("POST", "/api/send?type=1x", cookie, "x") == 400);
    applied_type = -1;
    assert(req("POST", "/api/preset", cookie, "0") == 200 && applied_type == DM_TEXT && strstr(wr.body, "\"status\":0"));
    applied_type = -1;
    assert(req("POST", "/api/preset", cookie, "6") == 400 && req("POST", "/api/preset", cookie, "01") == 400 && applied_type == -1);
    assert(req("POST", "/api/preset", NULL, "0") == 401);
    assert(req("POST", "/api/sleep", cookie, "3") == 200 && slept == 3 && req("POST", "/api/sleep", cookie, "5") == 400);
    // /api/frame: one frame as on Bluetooth; the answer is the RESULT frame.
    {
        uint8_t f[32], res[12];
        size_t n = frame(f, DM_EFFECT, (const uint8_t *)"abc", 3);
        web_handle("POST", "/api/frame", cookie, true, f, n, web_now, &wr);
        assert(wr.code == 200 && wr.len == 12 && applied_type == DM_EFFECT);
        assert(!memcmp(wr.body, res, dm_result_frame(res, DM_OK)));
        applied_type = -1;
        f[8] ^= 1;  // payload changed: the CRC is wrong
        web_handle("POST", "/api/frame", cookie, true, f, n, web_now, &wr);
        assert(!memcmp(wr.body, res, dm_result_frame(res, DM_ERR_CRC)) && applied_type == -1);
        f[8] ^= 1;
        web_handle("POST", "/api/frame", cookie, true, f, n - 1, web_now, &wr);  // one byte missing
        assert(!memcmp(wr.body, res, dm_result_frame(res, DM_ERR_FORMAT)) && applied_type == -1);
        uint8_t two[64];
        memcpy(two, f, n), memcpy(two + n, f, n);  // two frames in one request
        web_handle("POST", "/api/frame", cookie, true, two, 2 * n, web_now, &wr);
        assert(!memcmp(wr.body, res, dm_result_frame(res, DM_ERR_FORMAT)) && applied_type == -1);
        f[3] = 0xFF, f[4] = 0xFF, f[5] = 0xFF, f[6] = 0x7F;  // length over the limit
        web_handle("POST", "/api/frame", cookie, true, f, n, web_now, &wr);
        assert(!memcmp(wr.body, res, dm_result_frame(res, DM_ERR_SIZE)) && applied_type == -1);
        n = frame(f, DM_RESULT, (const uint8_t *)"", 0);
        web_handle("POST", "/api/frame", cookie, true, f, n, web_now, &wr);
        assert(!memcmp(wr.body, res, dm_result_frame(res, DM_ERR_FORMAT)) && applied_type == -1);
        web_handle("POST", "/api/frame", NULL, true, f, n, web_now, &wr);
        assert(wr.code == 401);
        web_handle("POST", "/api/frame", cookie, false, f, n, web_now, &wr);
        assert(wr.code == 403);
    }
    // The files of DoorMoji Studio in the partition "studio" (tools/studio_image.py): flash data is not trusted.
    {
        static uint8_t img[WEB_ASSET_HEAD + 16];
        web_asset a;
        memcpy(img, "DMW1\2\0\0\0\x78\x56\x34\x12", 12);
        strcpy((char *)img + 12, "index.html");
        img[12 + 32] = WEB_ASSET_HEAD & 0xFF, img[12 + 33] = WEB_ASSET_HEAD >> 8, img[12 + 36] = 10;
        strcpy((char *)img + 52, "app.wasm");
        img[52 + 32] = (WEB_ASSET_HEAD + 10) & 0xFF, img[52 + 33] = (WEB_ASSET_HEAD + 10) >> 8, img[52 + 36] = 6;
        uint32_t size = sizeof img;
        assert(web_asset_find(img, size, size, "", &a) && a.off == WEB_ASSET_HEAD && a.len == 10);
        assert(a.etag == 0x12345678 && !strncmp(a.type, "text/html", 9));
        assert(web_asset_find(img, size, size, "app.wasm?v=2", &a) && a.len == 6 && !strcmp(a.type, "application/wasm"));
        assert(!web_asset_find(img, size, size, "app.was", &a) && !web_asset_find(img, size, size, "x", &a));
        assert(!web_asset_find(img, size, size - 1, "app.wasm", &a));  // past the end of the partition
        assert(!web_asset_find(img, 50, size, "app.wasm", &a));        // the table is longer than the head
        memset(img + 52, 'a', 32);                                       // a name without NUL
        assert(!web_asset_find(img, size, size, "app.wasm", &a) && web_asset_find(img, size, size, "index.html", &a));
        img[4] = WEB_ASSET_MAX + 1;
        assert(!web_asset_find(img, size, size, "index.html", &a));
        img[4] = 1, img[0] = 'X';
        assert(!web_asset_find(img, size, size, "index.html", &a));
    }
    web_now += DM_WEB_SESSION_S * 1000u + 1;  // the session ends without requests
    assert(req("GET", "/api/status", cookie, NULL) == 401);
    assert(req("POST", "/api/login", NULL, "1234") == 200 && req("POST", "/api/logout", cookie, "") == 200);
    assert(req("GET", "/api/status", cookie, NULL) == 401);
    // The web login has the lock of the keypad.
    for (int i = 0; i < DM_PIN_FREE_TRIES; i++) assert(req("POST", "/api/login", NULL, "0000") == 403);
    assert(req("POST", "/api/login", NULL, "0000") == 429 && req("POST", "/api/login", NULL, "1234") == 429);

    seq_tests();
    demo_tests();
    effect_tests();
    transition_tests();
    transition_dirty_tests();
    puts("proto-test: all tests pass");
    return 0;
}

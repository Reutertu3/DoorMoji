#include "demo.h"

#include <stdbool.h>
#include <string.h>

#include "proto.h"
#include "seq.h"
#include "config.h"

// The emotes and colours of DoorMoji Studio (src/emotes.rs): 16 x 16 pixels, one character for each pixel.
#define SIZE 16
static const char keys[] = ".WSKROYGTBIVPNCU";  // the palette index of each character
static const uint8_t palette[16][3] = {
    {0x00, 0x00, 0x00}, {0xFF, 0xFF, 0xFF}, {0x7F, 0x7F, 0x7F}, {0x2A, 0x2A, 0x23}, {0xFF, 0x3B, 0x30},
    {0xFF, 0x95, 0x00}, {0xFF, 0xD6, 0x0A}, {0x34, 0xC7, 0x59}, {0x30, 0xB0, 0xC7}, {0x0A, 0x84, 0xFF},
    {0x5E, 0x5C, 0xE6}, {0xBF, 0x5A, 0xF2}, {0xFF, 0x6F, 0xAE}, {0xA2, 0x84, 0x5E}, {0xF7, 0xED, 0xDC},
    {0xB3, 0x4C, 0x2A},
};

static const char *const smile[SIZE] = {
    ".....KKKKKK.....", "...KKYYYYYYKK...", "..KYYYYYYYYYYK..", ".KYYYYYYYYYYYYK.",
    ".KYYYKYYYYKYYYK.", "KYYYYKYYYYKYYYYK", "KYYYYKYYYYKYYYYK", "KYYYYYYYYYYYYYYK",
    "KYPPYYYYYYYYPPYK", "KYYKYYYYYYYYKYYK", "KYYYKYYYYYYKYYYK", ".KYYYKKKKKKYYYK.",
    ".KYYYYYYYYYYYYK.", "..KYYYYYYYYYYK..", "...KKYYYYYYKK...", ".....KKKKKK.....",
};
static const char *const wink[SIZE] = {
    ".....KKKKKK.....", "...KKYYYYYYKK...", "..KYYYYYYYYYYK..", ".KYYYYYYYYYYYYK.",
    ".KYYYKYYYYYYYYK.", "KYYYYKYYYYKKKYYK", "KYYYYKYYYYYYYYYK", "KYYYYYYYYYYYYYYK",
    "KYPPYYYYYYYYPPYK", "KYYYYYYYYYYYKYYK", "KYYYKYYYYYYKYYYK", ".KYYYKKKKKKYYYK.",
    ".KYYYYYYRRYYYYK.", "..KYYYYYRRYYYK..", "...KKYYYYYYKK...", ".....KKKKKK.....",
};
static const char *const heart[SIZE] = {
    "................", "..KKKK....KKKK..", ".KRRRRK..KRRRRK.", "KRRWWRRKKRRRRRRK",
    "KRWWRRRRRRRRRRRK", "KRWRRRRRRRRRRRRK", "KRRRRRRRRRRRRRRK", "KRRRRRRRRRRRRRRK",
    ".KRRRRRRRRRRRRK.", "..KRRRRRRRRRRK..", "...KRRRRRRRRK...", "....KRRRRRRK....",
    ".....KRRRRK.....", "......KRRK......", ".......KK.......", "................",
};

static uint8_t data[2048];  // the sequence data
static uint32_t n, adler_a, adler_b;
static bool fits;

static void put(const void *p, uint32_t len) {
    if (len > sizeof data - n) {
        fits = false;
        return;
    }
    memcpy(data + n, p, len);
    n += len;
}

static void put8(uint8_t v) { put(&v, 1); }
static void put16(uint32_t v) { put8((uint8_t)v), put8((uint8_t)(v >> 8)); }
static void put32(uint32_t v) { put16(v), put16(v >> 16); }

static void put_raw(const uint8_t *p, uint32_t len) {
    for (uint32_t i = 0; i < len; i++) {
        adler_a = (adler_a + p[i]) % 65521;
        adler_b = (adler_b + adler_a) % 65521;
    }
    put(p, len);
}

// A step header. Returns the position of the payload length: end_step writes it.
static uint32_t step(uint8_t type, uint8_t transition, uint16_t transition_ms, uint32_t hold_ms) {
    put8(type), put8(transition), put16(transition_ms), put32(hold_ms);
    uint32_t at = n;
    put32(0);
    return at;
}

static void end_step(uint32_t at) {
    if (!fits) return;
    uint32_t len = n - at - 4;
    for (int k = 0; k < 4; k++) data[at + k] = (uint8_t)(len >> (8 * k));
}

// An IMAGE payload of emotes. The zlib stream has one stored (not compressed) block: the ROM has no deflater.
static void image(const char *const *const *frames, const uint16_t *delays, uint16_t count) {
    put16(SIZE), put16(SIZE), put16(count), put16(16), put(palette[0], 3);
    uint32_t raw = sizeof palette + count * (2u + SIZE * SIZE);
    put8(0x78), put8(0x01);                                  // zlib header: deflate, 32 KB window
    put8(0x01), put16(raw), put16(~raw & 0xFFFF);            // the last block, stored
    adler_a = 1, adler_b = 0;
    put_raw(&palette[0][0], sizeof palette);
    for (uint16_t f = 0; f < count; f++) {
        uint8_t px[2 + SIZE * SIZE] = {(uint8_t)delays[f], (uint8_t)(delays[f] >> 8)};
        for (int y = 0; y < SIZE; y++)
            for (int x = 0; x < SIZE; x++) px[2 + y * SIZE + x] = (uint8_t)(strchr(keys, frames[f][y][x]) - keys);
        put_raw(px, sizeof px);
    }
    uint32_t adler = adler_b << 16 | adler_a;
    put8((uint8_t)(adler >> 24)), put8((uint8_t)(adler >> 16)), put8((uint8_t)(adler >> 8)), put8((uint8_t)adler);
}

static void text_on(const char *s, uint32_t fg, uint16_t size, uint32_t bg) {
    dm_text t = {.fg = {(uint8_t)(fg >> 16), (uint8_t)(fg >> 8), (uint8_t)fg},
                 .bg = {(uint8_t)(bg >> 16), (uint8_t)(bg >> 8), (uint8_t)bg},
                 .size = size, .text = s, .text_len = (uint32_t)strlen(s)};
    uint32_t len = fits ? dm_text_build(&t, data + n, sizeof data - n) : 0;
    if (!len) fits = false;
    n += len;
}

static void text(const char *s, uint32_t fg, uint16_t size) { text_on(s, fg, size, 0x10100C); }

#define STEPS (DM_BENCH ? 8 : 4)
static const char name[] = "Welcome";

static void build(uint32_t at[STEPS]) {
    n = 0, fits = true;
    put8(DM_SEQ_VERSION), put8(0), put16(STEPS), put8(sizeof name - 1), put(name, sizeof name - 1);

    static const char *const *const blink[] = {smile, wink};
    static const uint16_t blink_ms[] = {2500, 400};
    static const char *const *const love[] = {heart};
    static const uint16_t still[] = {0};
    uint32_t s;
    if (DM_BENCH) {
        // All transitions, 1 s each; the last fade changes the full screen (another background).
        at[0] = n, s = step(DM_IMAGE, DM_FADE, 1000, 1500), image(love, still, 1), end_step(s);
        at[1] = n, s = step(DM_TEXT, DM_SLIDE, 1000, 1500), text("Hello!", 0xF7EDDC, 160), end_step(s);
        at[2] = n, s = step(DM_IMAGE, DM_FLIP_DISC, 1000, 1500), image(love, still, 1), end_step(s);
        at[3] = n, s = step(DM_TEXT, DM_DISSOLVE, 1000, 1500), text("Welcome", 0xABBD86, 140), end_step(s);
        at[4] = n, s = step(DM_IMAGE, DM_FLIP_CLOCK, 1000, 1500), image(love, still, 1), end_step(s);
        at[5] = n, s = step(DM_TEXT, DM_BLINDS, 1000, 1500), text("Blinds", 0xABBD86, 140), end_step(s);
        at[6] = n, s = step(DM_TEXT, DM_FADE, 1000, 1500), text_on("Full fade", 0xF7EDDC, 140, 0x5A2A20), end_step(s);
        at[7] = n, s = step(DM_TEXT, DM_FADE, 1000, 1500), text("Fade", 0xF7EDDC, 160), end_step(s);
        return;
    }
    at[0] = n, s = step(DM_IMAGE, DM_FADE, 600, 6000), image(blink, blink_ms, 2), end_step(s);
    at[1] = n, s = step(DM_TEXT, DM_SLIDE, 600, 4000), text("Hello!", 0xF7EDDC, 160), end_step(s);
    at[2] = n, s = step(DM_IMAGE, DM_FLIP_DISC, 800, 4000), image(love, still, 1), end_step(s);
    at[3] = n, s = step(DM_TEXT, DM_DISSOLVE, 800, 4000), text("Welcome", 0xABBD86, 140), end_step(s);
}

int dm_demo_install(void) {
    uint32_t at[STEPS + 1];
    build(at);
    if (!fits) return DM_ERR_SIZE;
    at[STEPS] = n;

    static uint8_t frame[2 + sizeof data];
    uint32_t head = at[0];
    for (int k = 0; k < 4; k++) frame[k] = (uint8_t)(n >> (8 * k));
    memcpy(frame + 4, data, head);
    int r = dm_seq_begin(frame, 4 + head);
    for (uint16_t i = 0; r == DM_OK && i < STEPS; i++) {
        frame[0] = (uint8_t)i, frame[1] = (uint8_t)(i >> 8);
        memcpy(frame + 2, data + at[i], at[i + 1] - at[i]);
        r = dm_seq_add(frame, 2 + at[i + 1] - at[i]);
    }
    if (r != DM_OK) return r;
    uint32_t crc = dm_crc32(0, data, n);
    for (int k = 0; k < 4; k++) frame[k] = (uint8_t)(crc >> (8 * k));
    return dm_seq_end(frame, 4);
}

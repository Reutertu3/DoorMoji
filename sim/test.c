// Tests of the frame parser and the image decoder. Run: build/proto-test (or ctest).
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "proto.h"

static int calls, last_status;
static uint8_t last_type;
static uint32_t last_len;

static void cb(void *ctx, int status, uint8_t type, uint8_t *p, uint32_t len) {
    (void)ctx;
    calls++, last_status = status, last_type = type, last_len = len;
    free(p);
}

static size_t frame(uint8_t *out, uint8_t type, const uint8_t *p, uint32_t len) {
    out[0] = 'D', out[1] = 'M', out[2] = type;
    for (int i = 0; i < 4; i++) out[3 + i] = (uint8_t)(len >> (8 * i));
    memcpy(out + 7, p, len);
    uint32_t c = dm_crc32(0, out + 2, 5 + len);
    for (int i = 0; i < 4; i++) out[7 + len + i] = (uint8_t)(c >> (8 * i));
    return 11 + len;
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

    puts("proto-test: all tests pass");
    return 0;
}

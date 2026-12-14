// DoorMoji wire protocol. PROTOCOL.md is the specification; DoorMoji Studio (src/proto.rs) is the other side.
// Platform-neutral: the firmware and the simulator use the same file.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DM_WIDTH 800
#define DM_HEIGHT 480

enum {
    DM_TEXT = 0x01, DM_IMAGE = 0x02, DM_BRIGHTNESS = 0x03, DM_PIN = 0x04,
    DM_SEQ_BEGIN = 0x05, DM_SEQ_STEP = 0x06, DM_SEQ_END = 0x07, DM_EFFECT = 0x08, DM_RENAME = 0x09, DM_PRESET = 0x0A,
    DM_CALIB = 0x0B,
    DM_RESULT = 0x80
};
enum { DM_OK = 0, DM_ERR_CRC = 1, DM_ERR_FORMAT = 2, DM_ERR_SIZE = 3, DM_ERR_MEMORY = 4, DM_ERR_BUSY = 5 };

#define DM_HEADER 7                         // 'D' 'M' type len[4]
#define DM_MAX_PAYLOAD (1024 * 1024)        // TEXT, IMAGE or EFFECT payload, also the size kept in flash
#define DM_MAX_FRAME (DM_MAX_PAYLOAD + 14)  // a SEQ_STEP: index, step header and a full payload
#define DM_MAX_DECODED (3 * 1024 * 1024)    // palette + frames after inflate (PSRAM)

// status DM_OK: the callee owns payload (free()). Else payload is NULL and type is the type of the bad message.
typedef void (*dm_on_message)(void *ctx, int status, uint8_t type, uint8_t *payload, uint32_t len);

typedef struct {
    dm_on_message cb;
    void *ctx;
    uint8_t hdr[DM_HEADER];
    uint32_t got;   // bytes of the current part (header, payload or crc)
    uint32_t len;
    uint32_t skip;  // bytes to drop after a refused message
    uint8_t *buf;
    uint8_t crc[4];
    int state;
} dm_parser;

void dm_parser_init(dm_parser *p, dm_on_message cb, void *ctx);
void dm_parser_reset(dm_parser *p);  // drops a partial message (call on connect and disconnect)
void dm_parser_feed(dm_parser *p, const uint8_t *data, size_t n);

uint32_t dm_crc32(uint32_t crc, const uint8_t *data, size_t n);

#define DM_NAME_MAX 24  // bytes of the Bluetooth name (RENAME): it must fit into the scan response
// Text for a name or a label: valid UTF-8 (shortest form, no surrogates), no control characters.
bool dm_utf8_ok(const uint8_t *s, uint32_t n);
// A RENAME payload: DM_OK or DM_ERR_FORMAT.
int dm_name_check(const uint8_t *p, uint32_t len);
// The RESULT frame for a status code: 12 bytes.
size_t dm_result_frame(uint8_t out[12], uint8_t code);

typedef struct {
    uint8_t r, g, b;
} dm_rgb;

typedef struct {
    dm_rgb fg, bg;
    uint16_t size;  // pixel height of the font
    uint8_t scroll;
    const char *text;  // UTF-8, points into the payload
    uint32_t text_len;
} dm_text;

typedef struct {
    uint16_t w, h, frames, colors;
    dm_rgb bg;
    uint8_t *data;  // malloc'd: palette (colors * 3), then per frame: delay_ms u16 LE + w * h indices
} dm_image;

int dm_text_parse(const uint8_t *p, uint32_t len, dm_text *out);
// The TEXT payload of t (the reverse of dm_text_parse) into out, at most cap bytes. Returns the length, or 0.
uint32_t dm_text_build(const dm_text *t, uint8_t *out, uint32_t cap);
int dm_image_decode(const uint8_t *p, uint32_t len, dm_image *out);  // out->data must be freed on DM_OK
// The header of an IMAGE payload only (no inflate): DM_OK, DM_ERR_FORMAT or DM_ERR_SIZE.
int dm_image_check(const uint8_t *p, uint32_t len);
static inline const uint8_t *dm_image_frame(const dm_image *im, uint16_t i, uint16_t *delay_ms) {
    const uint8_t *f = im->data + im->colors * 3 + (size_t)i * (2 + (size_t)im->w * im->h);
    *delay_ms = (uint16_t)(f[0] | f[1] << 8);
    return f + 2;
}

// Supplied by the platform: zlib stream (RFC 1950) into dst. Returns the byte count, or -1.
long dm_inflate(const uint8_t *src, size_t n, uint8_t *dst, size_t cap);

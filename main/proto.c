#include "proto.h"

#include <stdlib.h>
#include <string.h>

enum { S_HEADER, S_PAYLOAD, S_CRC, S_SKIP };

uint32_t dm_crc32(uint32_t crc, const uint8_t *d, size_t n) {
    crc = ~crc;
    while (n--) {
        crc ^= *d++;
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1));
    }
    return ~crc;
}

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

size_t dm_result_frame(uint8_t out[12], uint8_t code) {
    out[0] = 'D', out[1] = 'M', out[2] = DM_RESULT;
    out[3] = 1, out[4] = out[5] = out[6] = 0;
    out[7] = code;
    uint32_t c = dm_crc32(0, out + 2, 6);
    for (int i = 0; i < 4; i++) out[8 + i] = (uint8_t)(c >> (8 * i));
    return 12;
}

void dm_parser_init(dm_parser *p, dm_on_message cb, void *ctx) {
    memset(p, 0, sizeof *p);
    p->cb = cb, p->ctx = ctx;
}

void dm_parser_reset(dm_parser *p) {
    free(p->buf);
    dm_parser_init(p, p->cb, p->ctx);
}

static void refuse(dm_parser *p, int status, uint32_t skip) {
    uint8_t type = p->hdr[2];
    free(p->buf);
    p->buf = NULL;
    p->state = skip ? S_SKIP : S_HEADER;
    p->skip = skip, p->got = 0;
    p->cb(p->ctx, status, type, NULL, 0);
}

void dm_parser_feed(dm_parser *p, const uint8_t *d, size_t n) {
    while (n) {
        switch (p->state) {
        case S_HEADER: {
            uint8_t b = *d++;
            n--;
            // Resync on the magic: a lost byte costs one message, not the connection.
            if ((p->got == 0 && b != 'D') || (p->got == 1 && b != 'M')) {
                p->got = b == 'D';
                break;
            }
            p->hdr[p->got++] = b;
            if (p->got < DM_HEADER) break;
            p->len = le32(p->hdr + 3);
            p->got = 0;
            if (p->len > DM_MAX_FRAME) {
                refuse(p, DM_ERR_SIZE, p->len > UINT32_MAX - 4 ? UINT32_MAX : p->len + 4);
                break;
            }
            p->buf = malloc(p->len ? p->len : 1);
            if (!p->buf) {
                refuse(p, DM_ERR_MEMORY, p->len + 4);
                break;
            }
            p->state = p->len ? S_PAYLOAD : S_CRC;
            break;
        }
        case S_PAYLOAD: {
            size_t k = p->len - p->got < n ? p->len - p->got : n;
            memcpy(p->buf + p->got, d, k);
            p->got += k, d += k, n -= k;
            if (p->got == p->len) p->state = S_CRC, p->got = 0;
            break;
        }
        case S_CRC:
            p->crc[p->got++] = *d++;
            n--;
            if (p->got < 4) break;
            if (le32(p->crc) != dm_crc32(dm_crc32(0, p->hdr + 2, 5), p->buf, p->len)) {
                refuse(p, DM_ERR_CRC, 0);
                break;
            }
            uint8_t *buf = p->buf;
            p->buf = NULL, p->state = S_HEADER, p->got = 0;
            p->cb(p->ctx, DM_OK, p->hdr[2], buf, p->len);
            break;
        case S_SKIP: {
            size_t k = p->skip < n ? p->skip : n;
            p->skip -= k, d += k, n -= k;
            if (!p->skip) p->state = S_HEADER;
            break;
        }
        }
    }
}

static dm_rgb rgb(const uint8_t *p) { return (dm_rgb){p[0], p[1], p[2]}; }

int dm_text_parse(const uint8_t *p, uint32_t len, dm_text *t) {
    if (len < 9) return DM_ERR_FORMAT;
    t->fg = rgb(p), t->bg = rgb(p + 3);
    t->size = le16(p + 6);
    t->scroll = p[8] & 1;
    t->text = (const char *)p + 9, t->text_len = len - 9;
    return t->size >= 8 && t->size <= 480 ? DM_OK : DM_ERR_FORMAT;
}

uint32_t dm_text_build(const dm_text *t, uint8_t *out, uint32_t cap) {
    if (t->text_len > cap || cap - t->text_len < 9) return 0;
    const dm_rgb c[2] = {t->fg, t->bg};
    for (int i = 0; i < 2; i++) out[i * 3] = c[i].r, out[i * 3 + 1] = c[i].g, out[i * 3 + 2] = c[i].b;
    out[6] = (uint8_t)t->size, out[7] = (uint8_t)(t->size >> 8), out[8] = t->scroll & 1;
    memcpy(out + 9, t->text, t->text_len);
    return 9 + t->text_len;
}

static size_t image_size(const dm_image *im) {
    return (size_t)im->colors * 3 + (size_t)im->frames * (2 + (size_t)im->w * im->h);
}

static int image_header(const uint8_t *p, uint32_t len, dm_image *im) {
    if (len < 11) return DM_ERR_FORMAT;
    im->w = le16(p), im->h = le16(p + 2), im->frames = le16(p + 4), im->colors = le16(p + 6);
    im->bg = rgb(p + 8);
    im->data = NULL;
    if (!im->w || im->w > DM_WIDTH || !im->h || im->h > DM_HEIGHT || !im->frames || !im->colors || im->colors > 256)
        return DM_ERR_FORMAT;
    return image_size(im) > DM_MAX_DECODED ? DM_ERR_SIZE : DM_OK;
}

int dm_image_check(const uint8_t *p, uint32_t len) {
    dm_image im;
    return image_header(p, len, &im);
}

int dm_image_decode(const uint8_t *p, uint32_t len, dm_image *im) {
    int r = image_header(p, len, im);
    if (r != DM_OK) return r;
    size_t want = image_size(im);
    im->data = malloc(want);
    if (!im->data) return DM_ERR_MEMORY;
    long got = dm_inflate(p + 11, len - 11, im->data, want);
    int ok = got == (long)want;
    // Every index must name a palette entry: the renderer then needs no check per pixel.
    for (uint16_t f = 0; ok && f < im->frames; f++) {
        uint16_t delay;
        const uint8_t *px = dm_image_frame(im, f, &delay);
        for (size_t i = 0; i < (size_t)im->w * im->h; i++)
            if (px[i] >= im->colors) {
                ok = 0;
                break;
            }
    }
    if (!ok) {
        free(im->data);
        im->data = NULL;
        return DM_ERR_FORMAT;
    }
    return DM_OK;
}

bool dm_utf8_ok(const uint8_t *s, uint32_t n) {
    for (uint32_t i = 0; i < n;) {
        uint8_t c = s[i];
        if (c < 0x20 || c == 0x7F) return false;
        if (c < 0x80) {
            i++;
            continue;
        }
        uint32_t more = c >= 0xF0 && c <= 0xF4 ? 3 : c >= 0xE0 ? 2 : c >= 0xC2 && c < 0xE0 ? 1 : 0;
        if (!more || more >= n - i) return false;
        uint32_t cp = c & (0x3F >> more);
        for (uint32_t k = 1; k <= more; k++) {
            if ((s[i + k] & 0xC0) != 0x80) return false;
            cp = cp << 6 | (s[i + k] & 0x3F);
        }
        // Overlong forms, surrogates, past U+10FFFF, and the C1 controls.
        if ((more == 2 && cp < 0x800) || (more == 3 && (cp < 0x10000 || cp > 0x10FFFF)) ||
            (cp >= 0xD800 && cp <= 0xDFFF) || (cp >= 0x80 && cp < 0xA0))
            return false;
        i += more + 1;
    }
    return true;
}

int dm_name_check(const uint8_t *p, uint32_t len) {
    return len >= 1 && len <= DM_NAME_MAX && dm_utf8_ok(p, len) && p[0] != ' ' && p[len - 1] != ' ' ? DM_OK
                                                                                                   : DM_ERR_FORMAT;
}

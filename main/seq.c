#include "seq.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#include "effect.h"
#include "proto.h"

#define MAGIC 0x31514D44  // "DMQ1"
#define PI_F 3.14159265f
#define SECTOR 4096u

typedef struct {
    uint32_t magic, len, crc;
    uint32_t active;  // 0xFFFFFFFF (erased): active. dm_seq_deactivate writes 0 without an erase.
} header;

static const dm_seq_store *st;
static struct {
    bool on;            // between SEQ_BEGIN and SEQ_END
    uint32_t total;     // the length that SEQ_BEGIN gave
    uint32_t written;   // sequence data in the store
    uint32_t erased;    // the store is erased up to here (offset in the store)
    uint32_t crc;
    uint16_t count, next;
} rx;

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

void dm_seq_init(const dm_seq_store *store) {
    st = store;
    memset(&rx, 0, sizeof rx);
}

// The 5 + m bytes at the start of the sequence data. Returns their length, or 0.
static uint32_t parse_head(const uint8_t *p, uint32_t len, bool *random, uint16_t *count, char *name) {
    if (len < 5 || p[0] != DM_SEQ_VERSION) return 0;
    uint16_t n = le16(p + 2);
    uint8_t m = p[4];
    if (!n || n > DM_SEQ_MAX_STEPS || m > DM_SEQ_MAX_NAME || len < 5u + m) return 0;
    if (random) *random = p[1] & 1;
    if (count) *count = n;
    if (name) memcpy(name, p + 5, m), name[m] = 0;
    return 5u + m;
}

static int parse_step(const uint8_t *p, dm_seq_step *s) {
    s->type = p[0], s->transition = p[1];
    s->transition_ms = le16(p + 2), s->hold_ms = le32(p + 4), s->len = le32(p + 8);
    if ((s->type != DM_TEXT && s->type != DM_IMAGE && s->type != DM_EFFECT) || s->transition >= DM_TRANSITIONS ||
        s->transition_ms > DM_SEQ_TRANSITION_MAX || s->hold_ms < DM_SEQ_HOLD_MIN || s->hold_ms > DM_SEQ_HOLD_MAX)
        return DM_ERR_FORMAT;
    return s->len > DM_MAX_PAYLOAD ? DM_ERR_SIZE : DM_OK;
}

static bool store_write(const uint8_t *p, uint32_t n) {
    uint32_t at = DM_SEQ_DATA + rx.written, end = at + n;
    if (end > rx.erased) {
        uint32_t to = (end + SECTOR - 1) / SECTOR * SECTOR;
        if (!st->erase(rx.erased, to - rx.erased)) return false;
        rx.erased = to;
    }
    if (!st->write(at, p, n)) return false;
    rx.crc = dm_crc32(rx.crc, p, n);
    rx.written += n;
    return true;
}

int dm_seq_begin(const uint8_t *p, uint32_t len) {
    rx.on = false;
    if (len < 4) return DM_ERR_FORMAT;
    uint32_t total = le32(p), head = parse_head(p + 4, len - 4, NULL, &rx.count, NULL);
    if (!head || head != len - 4 || total < head + 12u * rx.count) return DM_ERR_FORMAT;
    if (!st || total > st->size - DM_SEQ_DATA) return DM_ERR_SIZE;
    // The header sector goes first: from now on, the old sequence is not valid.
    rx.written = 0, rx.crc = 0, rx.next = 0, rx.total = total, rx.erased = DM_SEQ_DATA;
    if (!st->erase(0, SECTOR) || !store_write(p + 4, head)) return DM_ERR_MEMORY;
    rx.on = true;
    return DM_OK;
}

int dm_seq_add(const uint8_t *p, uint32_t len) {
    if (!rx.on || len < 14 || le16(p) != rx.next) return DM_ERR_FORMAT;
    dm_seq_step s;
    int r = parse_step(p + 2, &s);
    if (r != DM_OK) return r;
    if (s.len != len - 14) return DM_ERR_FORMAT;
    if (len - 2 > rx.total - rx.written) return DM_ERR_SIZE;
    const uint8_t *payload = p + 14;
    uint8_t type = s.type;
    uint32_t n = s.len;
    if (type == DM_EFFECT) {
        dm_effect e;
        r = dm_effect_parse(payload, n, &e);
        if (r != DM_OK) return r;
        type = e.type, payload = e.payload, n = e.len;
    }
    if (type == DM_TEXT) {
        dm_text t;
        r = dm_text_parse(payload, n, &t);
    } else {
        r = dm_image_check(payload, n);
    }
    if (r != DM_OK) return r;
    if (!store_write(p + 2, len - 2)) return DM_ERR_MEMORY;
    rx.next++;
    return DM_OK;
}

static bool store_crc(uint32_t len, uint32_t *crc) {
    static uint8_t buf[SECTOR];
    *crc = 0;
    for (uint32_t at = 0; at < len; at += SECTOR) {
        uint32_t n = len - at < SECTOR ? len - at : SECTOR;
        if (!st->read(DM_SEQ_DATA + at, buf, n)) return false;
        *crc = dm_crc32(*crc, buf, n);
    }
    return true;
}

int dm_seq_end(const uint8_t *p, uint32_t len) {
    if (!rx.on || len != 4 || rx.next != rx.count || rx.written != rx.total) return DM_ERR_FORMAT;
    rx.on = false;
    uint32_t crc;
    if (le32(p) != rx.crc) return DM_ERR_CRC;
    if (!store_crc(rx.total, &crc) || crc != rx.crc) return DM_ERR_MEMORY;  // the flash did not keep the data
    header h = {MAGIC, rx.total, rx.crc, 0xFFFFFFFF};
    return st->write(0, &h, sizeof h) ? DM_OK : DM_ERR_MEMORY;
}

int dm_seq_load(dm_seq *out) {
    header h;
    uint32_t crc;
    if (!st || !st->read(0, &h, sizeof h) || h.magic != MAGIC || h.active != 0xFFFFFFFF || h.len < 5 ||
        h.len > st->size - DM_SEQ_DATA)
        return DM_ERR_FORMAT;
    if (!store_crc(h.len, &crc) || crc != h.crc) return DM_ERR_CRC;
    uint8_t head[5 + DM_SEQ_MAX_NAME];
    uint32_t n = h.len < sizeof head ? h.len : sizeof head;
    if (!st->read(DM_SEQ_DATA, head, n)) return DM_ERR_MEMORY;
    uint32_t at = parse_head(head, n, &out->random, &out->count, out->name);
    if (!at) return DM_ERR_FORMAT;
    for (uint16_t i = 0; i < out->count; i++) {
        uint8_t sh[12];
        dm_seq_step *s = &out->steps[i];
        if (h.len - at < 12 || !st->read(DM_SEQ_DATA + at, sh, 12) || parse_step(sh, s) != DM_OK ||
            h.len - at - 12 < s->len)
            return DM_ERR_FORMAT;
        s->at = DM_SEQ_DATA + at + 12;
        at += 12 + s->len;
    }
    return at == h.len ? DM_OK : DM_ERR_FORMAT;
}

bool dm_seq_read(const dm_seq_step *s, uint8_t *payload) { return st && st->read(s->at, payload, s->len); }

void dm_seq_deactivate(void) {
    header h;
    static const uint32_t zero = 0;
    if (st && st->read(0, &h, sizeof h) && h.magic == MAGIC && h.active)
        st->write(offsetof(header, active), &zero, sizeof zero);
}

uint16_t dm_seq_next(uint16_t n, bool random, uint16_t i, uint32_t *seed) {
    if (n < 2) return 0;
    if (!random) return (uint16_t)((i + 1) % n);
    *seed ^= *seed << 13;
    *seed ^= *seed >> 17;
    *seed ^= *seed << 5;
    return (uint16_t)((i + 1 + *seed % (n - 1)) % n);  // one of the n - 1 other steps
}

// --- Transitions: the same values as sequence::transition in DoorMoji Studio (src/sequence.rs) ---------------

#define W DM_WIDTH
#define H DM_HEIGHT
#define CELL 16  // Flip disc and Dissolve
#define COLS (W / CELL)
#define ROWS (H / CELL)
#define CARDS 8  // Flip clock
#define CARD (W / CARDS)
#define SLAT (H / 12)  // Blinds

static uint32_t hash(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    return x ^ (x >> 16);
}

// k: 0 to 256.
static uint16_t shade(uint16_t c, unsigned k) {
    return (uint16_t)(((c >> 11) * k >> 8) << 11 | (((c >> 5) & 63) * k >> 8) << 5 | ((c & 31) * k >> 8));
}

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

static void copy_rect(uint16_t *out, const uint16_t *src, int x0, int y0, int w, int h) {
    for (int y = y0; y < y0 + h; y++) memcpy(out + (size_t)y * W + x0, src + (size_t)y * W + x0, (size_t)w * 2);
}

static float disc_lt(int cx, int cy, float t) {
    float delay = (float)cx / COLS * 0.6f + (float)(hash((uint32_t)(cy * COLS + cx)) % 100) / 1000.0f;
    return clamp01((t - delay) / 0.3f);
}

// A disc that turns about its vertical axis: narrower with cos, the old face first, black behind it.
static void draw_disc(const uint16_t *from, const uint16_t *to, uint16_t *out, int cx, int cy, float lt) {
    float k = fabsf(cosf(PI_F * lt)), half = CELL / 2.0f;
    const uint16_t *src = lt < 0.5f ? from : to;
    unsigned sk = (unsigned)((0.6f + 0.4f * k) * 256);
    int sx[CELL];
    for (int i = 0; i < CELL; i++) {
        float d = i - half + 0.5f, x = cx * CELL + half + d / (k > 1e-3f ? k : 1e-3f);
        sx[i] = fabsf(d) > k * half ? -1 : x < 0 ? 0 : x > W - 1 ? W - 1 : (int)x;
    }
    for (int y = cy * CELL; y < (cy + 1) * CELL; y++) {
        uint16_t *o = out + (size_t)y * W + cx * CELL;
        const uint16_t *s = src + (size_t)y * W;
        for (int i = 0; i < CELL; i++) o[i] = sx[i] < 0 ? 0 : shade(s[sx[i]], sk);
    }
}

static float card_lt(int c, float t) { return clamp01((t - (float)c / CARDS * 0.3f) / 0.7f); }

// The top half of the old card falls down over the bottom half; behind it the new card shows.
static void draw_card(const uint16_t *from, const uint16_t *to, uint16_t *out, int c, float lt) {
    const int mid = H / 2, x0 = c * CARD;
    const float midf = (float)mid, bottom = (float)(H - mid);
    for (int y = 0; y < H; y++) {
        uint16_t *o = out + (size_t)y * W + x0;
        const uint16_t *src;
        unsigned sk = 256;
        if (y == mid && lt > 0 && lt < 1) {
            memset(o, 0, CARD * 2);
            continue;
        }
        if (y < mid) {
            float k = cosf(PI_F * lt);
            if (lt < 0.5f && k > 1e-3f && y >= midf - midf * k) {
                float sy = midf - (midf - y) / k;
                src = from + (size_t)(sy < 0 ? 0 : sy > midf - 1 ? mid - 1 : (int)sy) * W;
                sk = (unsigned)((0.55f + 0.45f * k) * 256);
            } else {
                src = to + (size_t)y * W;
            }
        } else {
            float k = -cosf(PI_F * lt);
            if (lt >= 0.5f && k > 1e-3f && y < midf + bottom * k) {
                float sy = midf + (y - midf) / k;
                src = to + (size_t)(sy < midf ? mid : sy > H - 1 ? H - 1 : (int)sy) * W;
                sk = (unsigned)((0.55f + 0.45f * k) * 256);
            } else {
                src = from + (size_t)y * W;
            }
        }
        if (sk >= 256) memcpy(o, src + x0, CARD * 2);
        else
            for (int x = 0; x < CARD; x++) o[x] = shade(src[x0 + x], sk);
    }
    if (c > 0)
        for (int y = 0; y < H; y++) out[(size_t)y * W + x0] = 0;  // the line between two cards
}

// Rows 0 to n - 1 of each slat show the new screen.
static int slat_rows(float t) {
    int n = (int)ceilf(t * SLAT);
    return t <= 0 ? 0 : n > SLAT ? SLAT : n;
}

void dm_transition(uint8_t kind, const uint16_t *from, const uint16_t *to, uint16_t *out, float t0, float t1,
                   dm_dirty_fn dirty, void *ctx) {
    if (t1 <= t0 || t1 <= 0) return;
    if (t1 >= 1 || kind == DM_CUT || kind >= DM_TRANSITIONS) {
        memcpy(out, to, (size_t)W * H * 2);
        dirty(ctx, 0, 0, W - 1, H - 1);
        return;
    }
    switch (kind) {
    case DM_FADE: {
        unsigned a = (unsigned)(t1 * 256), b = 256 - a;
        for (size_t i = 0; i < (size_t)W * H; i++) {
            unsigned f = from[i], g = to[i];
            out[i] = (uint16_t)((((f >> 11) * b + (g >> 11) * a) >> 8) << 11 |
                                ((((f >> 5) & 63) * b + ((g >> 5) & 63) * a) >> 8) << 5 |
                                (((f & 31) * b + (g & 31) * a) >> 8));
        }
        dirty(ctx, 0, 0, W - 1, H - 1);
        break;
    }
    case DM_SLIDE: {
        int off = (int)(t1 * W);
        for (int y = 0; y < H; y++) {
            memcpy(out + (size_t)y * W, from + (size_t)y * W + off, (size_t)(W - off) * 2);
            memcpy(out + (size_t)y * W + W - off, to + (size_t)y * W, (size_t)off * 2);
        }
        dirty(ctx, 0, 0, W - 1, H - 1);
        break;
    }
    case DM_BLINDS: {
        int a = slat_rows(t0), b = slat_rows(t1);
        if (a == b) break;
        for (int s = 0; s < H / SLAT; s++) {
            copy_rect(out, to, 0, s * SLAT + a, W, b - a);
            dirty(ctx, 0, s * SLAT + a, W - 1, s * SLAT + b - 1);
        }
        break;
    }
    case DM_DISSOLVE: {
        double lo = (double)t0 * 4294967295.0, hi = (double)t1 * 4294967295.0;
        for (int c = 0; c < COLS * ROWS; c++) {
            double v = hash((uint32_t)c);
            if (v < lo || v >= hi) continue;
            int x = c % COLS * CELL, y = c / COLS * CELL;
            copy_rect(out, to, x, y, CELL, CELL);
            dirty(ctx, x, y, x + CELL - 1, y + CELL - 1);
        }
        break;
    }
    case DM_FLIP_DISC:
        for (int cy = 0; cy < ROWS; cy++)
            for (int cx = 0; cx < COLS; cx++) {
                float a = disc_lt(cx, cy, t0), b = disc_lt(cx, cy, t1);
                if (a == b) continue;
                draw_disc(from, to, out, cx, cy, b);
                dirty(ctx, cx * CELL, cy * CELL, cx * CELL + CELL - 1, cy * CELL + CELL - 1);
            }
        break;
    case DM_FLIP_CLOCK:
        for (int c = 0; c < CARDS; c++) {
            // The first picture also draws the lines between the cards.
            if (t0 > 0 && card_lt(c, t0) == card_lt(c, t1)) continue;
            draw_card(from, to, out, c, card_lt(c, t1));
            dirty(ctx, c * CARD, 0, c * CARD + CARD - 1, H - 1);
        }
        break;
    }
}

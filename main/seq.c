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

// k: 0 to 256. The channels in one word, as in the fade.
static uint16_t shade(uint16_t c, unsigned k) {
    uint32_t m = (((c | (uint32_t)c << 16) & 0x07E0F81F) * (k >> 3) >> 5) & 0x07E0F81F;
    return (uint16_t)(m | m >> 16);
}

// The three channels of a pixel in one word (green in the high half) and one multiplication for each picture; 32
// steps of alpha (a + b = 32) keep the channels apart.
static inline uint16_t fade_px(uint16_t f, uint16_t g, uint32_t a, uint32_t b) {
    uint32_t p = (f | (uint32_t)f << 16) & 0x07E0F81F, q = (g | (uint32_t)g << 16) & 0x07E0F81F;
    uint32_t m = ((p * b + q * a) >> 5) & 0x07E0F81F;
    return (uint16_t)(m | m >> 16);
}

void (*dm_fade8)(uint16_t *o, const uint16_t *f, const uint16_t *g, int n8, unsigned a);

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

static float disc_lt(int cx, int cy, float t) {
    float delay = (float)cx / COLS * 0.6f + (float)(hash((uint32_t)(cy * COLS + cx)) % 100) / 1000.0f;
    return clamp01((t - delay) / 0.3f);
}

static float card_lt(int c, float t) { return clamp01((t - (float)c / CARDS * 0.3f) / 0.7f); }

// Rows 0 to n - 1 of each slat show the new screen.
static int slat_rows(float t) {
    int n = (int)ceilf(t * SLAT);
    return t <= 0 ? 0 : n > SLAT ? SLAT : n;
}

static uint16_t *row_of(uint16_t *dst, int stride, int x0, int y0, int x, int y) {
    return dst + (ptrdiff_t)(y - y0) * stride + (x - x0);
}

// Pixels x0..x1 of row y of src into dst.
static void copy_run(uint16_t *dst, const uint16_t *src, int y, int x0, int x1) {
    memcpy(dst, src + (size_t)y * W + x0, (size_t)(x1 - x0 + 1) * 2);
}

// A disc that turns about its vertical axis: narrower with cos, the old face first, black behind it.
static void disc_area(const uint16_t *from, const uint16_t *to, uint16_t *dst, int stride, int cx, int cy, float lt,
                      const int r[4]) {
    int ax = cx * CELL > r[0] ? cx * CELL : r[0], bx = cx * CELL + CELL - 1 < r[2] ? cx * CELL + CELL - 1 : r[2];
    int ay = cy * CELL > r[1] ? cy * CELL : r[1], by = cy * CELL + CELL - 1 < r[3] ? cy * CELL + CELL - 1 : r[3];
    if (lt <= 0) {
        for (int y = ay; y <= by; y++) copy_run(row_of(dst, stride, r[0], r[1], ax, y), from, y, ax, bx);
        return;
    }
    float k = fabsf(cosf(PI_F * lt)), half = CELL / 2.0f;
    const uint16_t *src = lt < 0.5f ? from : to;
    unsigned sk = (unsigned)((0.6f + 0.4f * k) * 256);
    int sx[CELL];
    for (int i = 0; i < CELL; i++) {
        float d = i - half + 0.5f, x = cx * CELL + half + d / (k > 1e-3f ? k : 1e-3f);
        sx[i] = fabsf(d) > k * half ? -1 : x < 0 ? 0 : x > W - 1 ? W - 1 : (int)x;
    }
    for (int y = ay; y <= by; y++) {
        uint16_t *o = row_of(dst, stride, r[0], r[1], ax, y);
        const uint16_t *s = src + (size_t)y * W;
        for (int x = ax; x <= bx; x++) {
            int i = x - cx * CELL;
            *o++ = sx[i] < 0 ? 0 : shade(s[sx[i]], sk);
        }
    }
}

// The top half of the old card falls down over the bottom half; behind it the new card shows. Black lines between
// the cards during all of the transition.
static void card_area(const uint16_t *from, const uint16_t *to, uint16_t *dst, int stride, int c, float lt,
                      const int r[4]) {
    const int mid = H / 2, cx0 = c * CARD;
    const float midf = (float)mid, bottom = (float)(H - mid);
    int ax = cx0 > r[0] ? cx0 : r[0], bx = cx0 + CARD - 1 < r[2] ? cx0 + CARD - 1 : r[2];
    for (int y = r[1]; y <= r[3]; y++) {
        uint16_t *o = row_of(dst, stride, r[0], r[1], ax, y);
        const uint16_t *src;
        unsigned sk = 256;
        if (y == mid && lt > 0 && lt < 1) {
            memset(o, 0, (size_t)(bx - ax + 1) * 2);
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
        if (sk >= 256) memcpy(o, src + ax, (size_t)(bx - ax + 1) * 2);
        else
            for (int x = ax; x <= bx; x++) *o++ = shade(src[x], sk);
        if (c > 0 && ax == cx0) row_of(dst, stride, r[0], r[1], ax, y)[0] = 0;
    }
}

void dm_transition_area(uint8_t kind, const uint16_t *from, const uint16_t *to, float t, uint16_t *dst, int stride,
                        int x0, int y0, int x1, int y1) {
    x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0, x1 = x1 > W - 1 ? W - 1 : x1, y1 = y1 > H - 1 ? H - 1 : y1;
    if (x1 < x0 || y1 < y0) return;
    const int r[4] = {x0, y0, x1, y1};
    if (t <= 0 || t >= 1 || kind == DM_CUT || kind >= DM_TRANSITIONS) {
        const uint16_t *src = t <= 0 && kind != DM_CUT && kind < DM_TRANSITIONS ? from : to;
        for (int y = y0; y <= y1; y++) copy_run(row_of(dst, stride, x0, y0, x0, y), src, y, x0, x1);
        return;
    }
    switch (kind) {
    case DM_FADE: {
        uint32_t a = (uint32_t)(t * 32 + .5f), b = 32 - a;
        for (int y = y0; y <= y1; y++) {
            uint16_t *o = row_of(dst, stride, x0, y0, x0, y);
            const uint16_t *f = from + (size_t)y * W, *g = to + (size_t)y * W;
            int x = x0;
            // The SIMD part needs the same place in a 16-byte block for o, f and g.
            uintptr_t at = (uintptr_t)(f + x) & 15;
            if (dm_fade8 && x1 - x0 >= 15 && ((uintptr_t)(g + x) & 15) == at && ((uintptr_t)o & 15) == at) {
                for (; (uintptr_t)(f + x) & 15; x++) *o++ = fade_px(f[x], g[x], a, b);
                int n8 = (x1 - x + 1) / 8;
                dm_fade8(o, f + x, g + x, n8, a);
                o += n8 * 8, x += n8 * 8;
            }
            for (; x <= x1; x++) *o++ = fade_px(f[x], g[x], a, b);
        }
        break;
    }
    case DM_SLIDE: {
        // Ease in and out (smoothstep): the steps are small where the eye follows the screen.
        int off = (int)(t * t * (3 - 2 * t) * W), split = W - off;  // x < split: the old screen moved left
        for (int y = y0; y <= y1; y++) {
            uint16_t *o = row_of(dst, stride, x0, y0, x0, y);
            if (x0 < split) {
                int e = x1 < split - 1 ? x1 : split - 1;
                memcpy(o, from + (size_t)y * W + x0 + off, (size_t)(e - x0 + 1) * 2);
                o += e - x0 + 1;
            }
            if (x1 >= split) {
                int s = x0 > split ? x0 : split;
                memcpy(o, to + (size_t)y * W + (s - split), (size_t)(x1 - s + 1) * 2);
            }
        }
        break;
    }
    case DM_BLINDS: {
        int n = slat_rows(t);
        for (int y = y0; y <= y1; y++) copy_run(row_of(dst, stride, x0, y0, x0, y), y % SLAT < n ? to : from, y, x0, x1);
        break;
    }
    case DM_DISSOLVE: {
        double hi = (double)t * 4294967295.0;
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1;) {
                int e = (x / CELL + 1) * CELL - 1;
                e = e < x1 ? e : x1;
                bool new = hash((uint32_t)(y / CELL * COLS + x / CELL)) < hi;
                copy_run(row_of(dst, stride, x0, y0, x, y), new ? to : from, y, x, e);
                x = e + 1;
            }
        break;
    }
    case DM_FLIP_DISC:
        for (int cy = y0 / CELL; cy <= y1 / CELL; cy++)
            for (int cx = x0 / CELL; cx <= x1 / CELL; cx++) disc_area(from, to, dst, stride, cx, cy, disc_lt(cx, cy, t), r);
        break;
    case DM_FLIP_CLOCK:
        for (int c = x0 / CARD; c <= x1 / CARD; c++) card_area(from, to, dst, stride, c, card_lt(c, t), r);
        break;
    }
}

bool dm_diff_box(const uint16_t *a, const uint16_t *b, int box[4]) {
    box[0] = W, box[1] = H, box[2] = -1, box[3] = -1;
    for (int y = 0; y < H; y++) {
        const uint16_t *p = a + (size_t)y * W, *q = b + (size_t)y * W;
        if (!memcmp(p, q, W * 2)) continue;
        int x0 = 0, x1 = W - 1;
        while (p[x0] == q[x0]) x0++;
        while (p[x1] == q[x1]) x1--;
        if (box[1] == H) box[1] = y;
        box[3] = y;
        box[0] = x0 < box[0] ? x0 : box[0], box[2] = x1 > box[2] ? x1 : box[2];
    }
    return box[3] >= 0;
}

void dm_transition_dirty(uint8_t kind, float t0, float t1, dm_dirty_fn dirty, void *ctx) {
    if (t1 <= t0 || t1 <= 0) return;
    if (t1 >= 1 || kind == DM_CUT || kind >= DM_TRANSITIONS || kind == DM_FADE || kind == DM_SLIDE) {
        dirty(ctx, 0, 0, W - 1, H - 1);
        return;
    }
    switch (kind) {
    case DM_BLINDS: {
        int a = slat_rows(t0), b = slat_rows(t1);
        if (a == b) break;
        for (int s = 0; s < H / SLAT; s++) dirty(ctx, 0, s * SLAT + a, W - 1, s * SLAT + b - 1);
        break;
    }
    case DM_DISSOLVE: {
        double lo = (double)t0 * 4294967295.0, hi = (double)t1 * 4294967295.0;
        for (int c = 0; c < COLS * ROWS; c++) {
            double v = hash((uint32_t)c);
            if (v < lo || v >= hi) continue;
            int x = c % COLS * CELL, y = c / COLS * CELL;
            dirty(ctx, x, y, x + CELL - 1, y + CELL - 1);
        }
        break;
    }
    case DM_FLIP_DISC:
        // One area for each row of cells: LVGL keeps 32 areas, and redraws the full screen when there are more.
        for (int cy = 0; cy < ROWS; cy++) {
            int a = COLS, b = -1;
            for (int cx = 0; cx < COLS; cx++)
                if (disc_lt(cx, cy, t0) != disc_lt(cx, cy, t1)) a = cx < a ? cx : a, b = cx;
            if (b >= 0) dirty(ctx, a * CELL, cy * CELL, b * CELL + CELL - 1, cy * CELL + CELL - 1);
        }
        break;
    case DM_FLIP_CLOCK:
        for (int c = 0; c < CARDS; c++) {
            float a = card_lt(c, t0), b = card_lt(c, t1);
            // The first picture also draws the lines between the cards.
            if (t0 <= 0) dirty(ctx, c * CARD, 0, c * CARD + CARD - 1, H - 1);
            else if (a != b) {
                // Only the rows of the flap at t0 and at t1 change: the top half before the middle of the turn, the
                // bottom half after it.
                int y0 = H / 2, y1 = H / 2;
                float lt[2] = {a, b};
                for (int i = 0; i < 2; i++) {
                    float k = cosf(PI_F * lt[i]);
                    int top = (int)(H / 2 - H / 2 * k) - 1, bottom = (int)(H / 2 - (H - H / 2) * k) + 1;
                    if (lt[i] < 0.5f) y0 = top < y0 ? top : y0;
                    else y1 = bottom > y1 ? bottom : y1;
                }
                dirty(ctx, c * CARD, y0 < 0 ? 0 : y0, c * CARD + CARD - 1, y1 > H - 1 ? H - 1 : y1);
            }
        }
        break;
    }
}

typedef struct {
    uint8_t kind;
    const uint16_t *from, *to;
    uint16_t *out;
    float t;
    dm_dirty_fn dirty;
    void *ctx;
} full_step;

static void render_dirty(void *ctx, int x0, int y0, int x1, int y1) {
    full_step *s = ctx;
    dm_transition_area(s->kind, s->from, s->to, s->t, s->out + (size_t)y0 * W + x0, W, x0, y0, x1, y1);
    s->dirty(s->ctx, x0, y0, x1, y1);
}

void dm_transition(uint8_t kind, const uint16_t *from, const uint16_t *to, uint16_t *out, float t0, float t1,
                   dm_dirty_fn dirty, void *ctx) {
    full_step s = {kind, from, to, out, t1, dirty, ctx};
    dm_transition_dirty(kind, t0, t1, render_dirty, &s);
}

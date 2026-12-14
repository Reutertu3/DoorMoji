// Sequences: up to 64 TEXT, IMAGE or EFFECT screens with a hold time and a transition each (PROTOCOL.md, SEQ_BEGIN).
// The sequence data stays in a store (the flash partition "sequence", a file in the simulator): a header in the
// first 4 KB, then the sequence data as the app encodes it. Platform-neutral. Call from one task at a time.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define DM_SEQ_VERSION 1
#define DM_SEQ_MAX_STEPS 64
#define DM_SEQ_MAX_NAME 64
#define DM_SEQ_DATA 4096  // the sequence data starts after the header sector
#define DM_SEQ_HOLD_MIN 500u
#define DM_SEQ_HOLD_MAX 86400000u
#define DM_SEQ_TRANSITION_MAX 5000u

enum { DM_CUT, DM_FADE, DM_SLIDE, DM_FLIP_CLOCK, DM_FLIP_DISC, DM_DISSOLVE, DM_BLINDS, DM_TRANSITIONS };

typedef struct {
    bool (*read)(uint32_t off, void *buf, uint32_t n);
    bool (*write)(uint32_t off, const void *buf, uint32_t n);  // only into erased bytes, or bits from 1 to 0
    bool (*erase)(uint32_t off, uint32_t n);                   // to 0xFF; off and n are multiples of 4096
    uint32_t size;
} dm_seq_store;

typedef struct {
    uint8_t type, transition;
    uint16_t transition_ms;
    uint32_t hold_ms, len;
    uint32_t at;  // the payload, as an offset in the store
} dm_seq_step;

typedef struct {
    bool random;
    uint16_t count;
    char name[DM_SEQ_MAX_NAME + 1];
    dm_seq_step steps[DM_SEQ_MAX_STEPS];
} dm_seq;

void dm_seq_init(const dm_seq_store *store);
// The three frames from the app. Each returns a DM_ status for the RESULT.
int dm_seq_begin(const uint8_t *p, uint32_t len);
int dm_seq_add(const uint8_t *p, uint32_t len);
int dm_seq_end(const uint8_t *p, uint32_t len);
// The stored sequence, when it is complete, not damaged and active. Returns a DM_ status.
int dm_seq_load(dm_seq *out);
bool dm_seq_read(const dm_seq_step *s, uint8_t *payload);  // s->len bytes
// After a TEXT or IMAGE: the display does not play the stored sequence after power-on.
void dm_seq_deactivate(void);

// The step after i of n. Random: another step than i, from the xorshift32 state *seed (not 0).
uint16_t dm_seq_next(uint16_t n, bool random, uint16_t i, uint32_t *seed);

// The transition from `from` to `to` (DM_WIDTH x DM_HEIGHT RGB565) in `out`. `out` holds the picture at t0; the
// function changes it to the picture at t1 (0 to 1, t1 > t0) and calls `dirty` for each area that it wrote.
typedef void (*dm_dirty_fn)(void *ctx, int x0, int y0, int x1, int y1);
void dm_transition(uint8_t kind, const uint16_t *from, const uint16_t *to, uint16_t *out, float t0, float t1,
                   dm_dirty_fn dirty, void *ctx);
// The smallest box {x0, y0, x1, y1} that holds all pixels where a and b (DM_WIDTH x DM_HEIGHT) are different. Returns
// false if a and b are the same. Fade, Dissolve and Blinds keep each pixel at its place: outside the box they change
// nothing.
// Set by the platform: a Fade of n8 groups of 8 pixels with 16-byte aligned o, f and g, a 0 to 32 (SIMD on the
// ESP32-S3). NULL: plain C.
extern void (*dm_fade8)(uint16_t *o, const uint16_t *f, const uint16_t *g, int n8, unsigned a);
bool dm_diff_box(const uint16_t *a, const uint16_t *b, int box[4]);
// The areas that change from t0 to t1 (the areas that dm_transition writes).
void dm_transition_dirty(uint8_t kind, float t0, float t1, dm_dirty_fn dirty, void *ctx);
// The picture at t in the rectangle x0..x1, y0..y1 (inclusive): dst is its pixel (x0, y0), stride in pixels. Each
// pixel depends only on t, so a renderer can draw any part of the screen without a full picture.
void dm_transition_area(uint8_t kind, const uint16_t *from, const uint16_t *to, float t, uint16_t *dst, int stride,
                        int x0, int y0, int x1, int y1);

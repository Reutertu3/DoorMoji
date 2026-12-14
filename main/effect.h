// Effects over the content: snow, fireworks, sparkle, fairy lights (PROTOCOL.md, EFFECT). A particle simulation
// that gives small rectangles to draw. Platform-neutral. The reference is src/effects.rs of DoorMoji Studio: change
// the two together.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { DM_FX_SNOW = 1, DM_FX_FIREWORKS, DM_FX_SPARKLE, DM_FX_LIGHTS, DM_FX_COUNT };
#define DM_FX_MAX 2          // effects in one EFFECT payload: more than two draw too slowly
#define DM_FX_AMOUNT_MAX 10
#define DM_FX_TICK_MS 33     // one step of the simulation
#define DM_FX_PARTICLES 160  // for each effect
#define DM_FX_ITEMS 768      // rectangles of all effects

typedef struct {
    uint8_t count;
    uint8_t id[DM_FX_MAX], amount[DM_FX_MAX];
    uint8_t type;             // DM_TEXT or DM_IMAGE
    const uint8_t *payload;   // points into the EFFECT payload
    uint32_t len;
} dm_effect;

// The header of an EFFECT payload: DM_OK or DM_ERR_FORMAT. It does not check the TEXT or IMAGE payload.
int dm_effect_parse(const uint8_t *p, uint32_t len, dm_effect *out);

typedef struct {
    float x, y, vx, vy, phase;
    int16_t age, life;
    uint8_t size, kind;
    uint32_t color, extra;
} dm_fx_particle;

typedef struct {
    uint8_t id, amount;
    uint16_t n;  // particles in use (snow, sparkle, lights); fireworks: all slots, life 0 is free
    uint32_t seed;
    dm_fx_particle p[DM_FX_PARTICLES];
} dm_fx_layer;

typedef struct {
    uint8_t count;
    dm_fx_layer layer[DM_FX_MAX];
} dm_fx;

// A rectangle with round corners (radius), RGB colour and opacity (0 to 255).
typedef struct {
    int16_t x, y;
    uint8_t w, h, radius, opa;
    uint32_t color;
} dm_fx_item;

void dm_fx_init(dm_fx *fx, const dm_effect *e);
void dm_fx_step(dm_fx *fx);
// The rectangles to draw now, back to front. Returns their count (at most cap).
size_t dm_fx_items(const dm_fx *fx, dm_fx_item *out, size_t cap);

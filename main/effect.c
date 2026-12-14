#include "effect.h"

#include <math.h>
#include <string.h>

#include "proto.h"

#define W ((float)DM_WIDTH)
#define H ((float)DM_HEIGHT)
#define PI_F 3.14159265f

static const uint32_t spark_colors[8] = {0xFF3B30, 0xFF9500, 0xFFD60A, 0x34C759,
                                         0x30B0C7, 0x0A84FF, 0xBF5AF2, 0xFF6FAE};
static const uint32_t bulb_colors[5] = {0xFF3B30, 0xFFD60A, 0x34C759, 0x0A84FF, 0xFF9500};

int dm_effect_parse(const uint8_t *p, uint32_t len, dm_effect *out) {
    if (len < 1) return DM_ERR_FORMAT;
    uint8_t n = p[0];
    if (!n || n > DM_FX_MAX || len < 2u + 2u * n) return DM_ERR_FORMAT;
    out->count = n;
    for (int i = 0; i < n; i++) {
        uint8_t id = p[1 + 2 * i], amount = p[2 + 2 * i];
        if (!id || id >= DM_FX_COUNT || !amount || amount > DM_FX_AMOUNT_MAX) return DM_ERR_FORMAT;
        out->id[i] = id, out->amount[i] = amount;
    }
    out->type = p[1 + 2 * n];
    if (out->type != DM_TEXT && out->type != DM_IMAGE) return DM_ERR_FORMAT;
    out->payload = p + 2 + 2 * n, out->len = len - 2u - 2u * n;
    return DM_OK;
}

static uint32_t rnd(uint32_t *s) {
    *s ^= *s << 13;
    *s ^= *s >> 17;
    *s ^= *s << 5;
    return *s;
}

static float frand(uint32_t *s) { return (float)(rnd(s) >> 8) / 16777216.0f; }

// The wire of the fairy lights: four loops that hang from the top edge.
static float wire_y(float x) { return 14.0f + 26.0f * fabsf(sinf(PI_F * x / 200.0f)); }

static void sparkle_spawn(dm_fx_particle *p, uint32_t *s) {
    p->x = 20.0f + frand(s) * 760.0f;
    p->y = 20.0f + frand(s) * 440.0f;
    p->life = (int16_t)(30 + rnd(s) % 40);
    p->size = (uint8_t)(6 + rnd(s) % 11);
    p->color = rnd(s) & 1 ? 0xFFFFFF : 0xFFE9A8;
}

static dm_fx_particle *free_slot(dm_fx_layer *l) {
    for (int i = 0; i < DM_FX_PARTICLES; i++)
        if (!l->p[i].life) return &l->p[i];
    return NULL;
}

void dm_fx_init(dm_fx *fx, const dm_effect *e) {
    memset(fx, 0, sizeof *fx);
    fx->count = e->count;
    for (int k = 0; k < e->count; k++) {
        dm_fx_layer *l = &fx->layer[k];
        uint32_t *s = &l->seed;
        l->id = e->id[k], l->amount = e->amount[k];
        l->seed = 0x9E3779B9u ^ ((uint32_t)(l->id * 16 + k) * 0x85EBCA6Bu);
        if (!l->seed) l->seed = 1;
        if (l->id == DM_FX_SNOW) {
            l->n = (uint16_t)(12 * l->amount);
            for (int i = 0; i < l->n; i++) {
                dm_fx_particle *p = &l->p[i];
                p->x = frand(s) * W;
                p->y = frand(s) * H;
                float a = frand(s), b = frand(s);
                p->size = (uint8_t)(2 + (int)(5.0f * a * b));
                p->phase = frand(s) * 2.0f * PI_F;
                p->vy = 0.4f + 0.15f * p->size;
            }
        } else if (l->id == DM_FX_SPARKLE) {
            l->n = (uint16_t)(3 * l->amount);
            for (int i = 0; i < l->n; i++) {
                sparkle_spawn(&l->p[i], s);
                l->p[i].age = (int16_t)-(int)(rnd(s) % 60);
            }
        } else if (l->id == DM_FX_LIGHTS) {
            l->n = (uint16_t)(8 + 2 * l->amount);
            for (int i = 0; i < l->n; i++) {
                dm_fx_particle *p = &l->p[i];
                p->x = (i + 0.5f) * W / l->n;
                p->y = wire_y(p->x) + 7.0f;
                p->color = bulb_colors[i % 5];
                p->phase = frand(s) * 2.0f * PI_F;
                p->vx = 0.03f + frand(s) * 0.06f;  // the speed of the twinkle
            }
        } else {
            l->n = DM_FX_PARTICLES;
        }
    }
}

static void explode(dm_fx_layer *l, const dm_fx_particle *rocket) {
    uint32_t *s = &l->seed;
    uint32_t c = spark_colors[rnd(s) % 8];
    for (int k = 0; k < 32; k++) {
        dm_fx_particle *p = free_slot(l);
        if (!p) return;
        float angle = 2.0f * PI_F * (float)k / 32.0f + frand(s) * 0.2f;
        float speed = 2.5f + frand(s) * 2.5f;
        memset(p, 0, sizeof *p);
        p->kind = 1, p->x = rocket->x, p->y = rocket->y;
        p->vx = cosf(angle) * speed, p->vy = sinf(angle) * speed;
        p->life = (int16_t)(40 + rnd(s) % 20);
        p->size = 3, p->color = c;
    }
}

static void fireworks_step(dm_fx_layer *l) {
    uint32_t *s = &l->seed;
    if (frand(s) < 0.006f * l->amount) {
        dm_fx_particle *p = free_slot(l);
        if (p) {
            memset(p, 0, sizeof *p);
            p->x = 100.0f + frand(s) * 600.0f;
            p->y = H;
            p->vx = (frand(s) - 0.5f) * 1.0f;
            p->vy = -(11.0f + frand(s) * 4.0f);
            p->life = 1, p->size = 3, p->color = 0xFFE8B0;
        }
    }
    for (int i = 0; i < DM_FX_PARTICLES; i++) {
        dm_fx_particle *p = &l->p[i];
        if (!p->life) continue;
        p->x += p->vx, p->y += p->vy;
        if (p->kind == 0) {
            p->vy += 0.25f;
            if (p->vy >= -1.5f) {
                dm_fx_particle rocket = *p;
                p->life = 0;
                explode(l, &rocket);
            }
        } else {
            p->vx *= 0.96f;
            p->vy = p->vy * 0.96f + 0.06f;
            if (++p->age >= p->life) p->life = 0;
        }
    }
}

void dm_fx_step(dm_fx *fx) {
    for (int k = 0; k < fx->count; k++) {
        dm_fx_layer *l = &fx->layer[k];
        uint32_t *s = &l->seed;
        if (l->id == DM_FX_FIREWORKS) {
            fireworks_step(l);
            continue;
        }
        for (int i = 0; i < l->n; i++) {
            dm_fx_particle *p = &l->p[i];
            if (l->id == DM_FX_SNOW) {
                p->phase += 0.05f;
                p->x += sinf(p->phase) * 0.4f;
                p->y += p->vy;
                if (p->y > H) p->y = -(float)p->size, p->x = frand(s) * W;
                if (p->x < -(float)p->size) p->x += W + p->size;
                else if (p->x > W) p->x -= W + p->size;
            } else if (l->id == DM_FX_SPARKLE) {
                if (++p->age >= p->life) {
                    sparkle_spawn(p, s);
                    p->age = (int16_t)-(int)(rnd(s) % 40);
                }
            } else {
                p->phase += p->vx;
            }
        }
    }
}

static size_t put(dm_fx_item *out, size_t n, size_t cap, int x, int y, int w, int h, int r, uint32_t c, int opa) {
    if (n < cap) out[n] = (dm_fx_item){(int16_t)x, (int16_t)y, (uint8_t)w, (uint8_t)h, (uint8_t)r, (uint8_t)opa, c};
    return n + 1;
}

size_t dm_fx_items(const dm_fx *fx, dm_fx_item *out, size_t cap) {
    size_t n = 0;
    for (int k = 0; k < fx->count; k++) {
        const dm_fx_layer *l = &fx->layer[k];
        if (l->id == DM_FX_LIGHTS)
            for (int x = 0; x < DM_WIDTH; x += 4) n = put(out, n, cap, x, (int)wire_y((float)x), 4, 2, 0, 0x2E4A2A, 255);
        int count = l->id == DM_FX_FIREWORKS ? DM_FX_PARTICLES : l->n;
        for (int i = 0; i < count; i++) {
            const dm_fx_particle *p = &l->p[i];
            int x = (int)p->x, y = (int)p->y;
            if (l->id == DM_FX_SNOW) {
                n = put(out, n, cap, x, y, p->size, p->size, p->size >= 5, 0xFFFFFF, 120 + 22 * p->size);
            } else if (l->id == DM_FX_FIREWORKS) {
                if (!p->life) continue;
                if (p->kind == 0) {
                    n = put(out, n, cap, x - 1, y - 1, 3, 3, 1, p->color, 255);
                } else {
                    int size = p->age < p->life / 2 ? 3 : 2;
                    n = put(out, n, cap, x - 1, y - 1, size, size, 1, p->color, 255 * (p->life - p->age) / p->life);
                }
            } else if (l->id == DM_FX_SPARKLE) {
                if (p->age <= 0) continue;
                float b = sinf(PI_F * p->age / p->life);
                int len = (int)(p->size * b + 0.5f), opa = (int)(255.0f * b);
                if (len < 1) len = 1;
                n = put(out, n, cap, x - len, y - 1, 2 * len, 2, 0, p->color, opa);
                n = put(out, n, cap, x - 1, y - len, 2, 2 * len, 0, p->color, opa);
                n = put(out, n, cap, x - 2, y - 2, 4, 4, 1, p->color, opa);
            } else {
                float b = 0.55f + 0.45f * sinf(p->phase);
                n = put(out, n, cap, x - 12, y - 12, 24, 24, 12, p->color, (int)(70.0f * b));
                n = put(out, n, cap, x - 3, y - 9, 6, 4, 1, 0x555555, 255);
                n = put(out, n, cap, x - 5, y - 7, 10, 14, 5, p->color, (int)(140.0f + 115.0f * b));
            }
        }
    }
    return n < cap ? n : cap;
}

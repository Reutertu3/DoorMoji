#include "pin.h"

#include "config.h"

bool dm_pin_valid(const char *pin) {
    int n = 0;
    for (; pin[n]; n++)
        if (pin[n] < '0' || pin[n] > '9' || n >= DM_PIN_MAX) return false;
    return n >= DM_PIN_MIN;
}

uint32_t dm_pin_wait_ms(const dm_pin_guard *g, uint32_t now_ms) {
    int32_t left = (int32_t)(g->locked_until - now_ms);
    return g->locked && left > 0 ? (uint32_t)left : 0;
}

int dm_pin_check(dm_pin_guard *g, const char *entered, const char *stored, uint32_t now_ms) {
    if (dm_pin_wait_ms(g, now_ms)) return DM_PIN_LOCKED;
    // The time does not depend on the position of the first wrong digit.
    unsigned diff = 0;
    for (int i = 0; i <= DM_PIN_MAX; i++) {
        char a = entered[i], b = stored[i];
        diff |= (unsigned)(a ^ b);
        if (!a || !b) break;
    }
    if (!diff) {
        g->wrong = 0, g->locked = false;
        return DM_PIN_OK;
    }
    if (g->wrong < UINT16_MAX) g->wrong++;
    if (g->wrong > DM_PIN_FREE_TRIES) {
        unsigned n = g->wrong - DM_PIN_FREE_TRIES - 1;
        uint32_t s = n >= 16 ? DM_PIN_LOCK_MAX_S : (uint32_t)DM_PIN_LOCK_S << n;
        if (s > DM_PIN_LOCK_MAX_S) s = DM_PIN_LOCK_MAX_S;
        g->locked = true, g->locked_until = now_ms + s * 1000;
    }
    return DM_PIN_WRONG;
}

bool dm_pin_in_grace(bool unlocked, uint32_t last_ms, uint32_t grace_ms, uint32_t now_ms) {
    return unlocked && grace_ms && now_ms - last_ms < grace_ms;
}

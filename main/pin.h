// The PIN of the protected menu page: check with a lock after too many wrong PINs (config.h). Platform-neutral.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint16_t wrong;         // wrong PINs since the last correct one
    uint32_t locked_until;  // ms tick
    bool locked;
} dm_pin_guard;

enum { DM_PIN_OK, DM_PIN_WRONG, DM_PIN_LOCKED };

bool dm_pin_valid(const char *pin);  // DM_PIN_MIN to DM_PIN_MAX digits
// now_ms: a ms tick that may wrap. While locked, the PIN is not compared and the try does not count.
int dm_pin_check(dm_pin_guard *g, const char *entered, const char *stored, uint32_t now_ms);
uint32_t dm_pin_wait_ms(const dm_pin_guard *g, uint32_t now_ms);  // 0: not locked
// After a correct PIN at last_ms: true while the grace time runs (grace_ms 0: never). The ms tick may wrap.
bool dm_pin_in_grace(bool unlocked, uint32_t last_ms, uint32_t grace_ms, uint32_t now_ms);

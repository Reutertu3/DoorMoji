// Plays the stored sequence (seq.h) on the screen, with the transitions. Platform-neutral (LVGL only). Call all
// functions with the LVGL lock held.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

int player_start(uint32_t seed);  // the stored sequence from step 0; a DM_ status. seed: random, not 0.
void player_stop(void);           // the screen keeps the step that it shows
void player_sleep(bool off);      // screen off: the hold time stops
bool player_status(char *buf, size_t cap);  // "Sequence: name, step i of n"; false when no sequence plays

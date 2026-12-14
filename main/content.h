// What the screen shows. Call all functions with the LVGL lock held.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

void content_init(void);                                   // empty screen with the waiting text
int content_apply(uint8_t type, const uint8_t *p, uint32_t len);  // DM_TEXT, DM_IMAGE or DM_EFFECT; a DM_ status
void content_notice(const char *text);                     // overlay above the content (pairing code); NULL hides it
void content_sleep(bool off);                              // hides the content and stops the animation
void content_pause(bool on);                               // stops the animation only
lv_obj_t *content_root(void);                              // the parent of the content, full screen

// From the platform: a short pause without PSRAM access, after each band of DM_PACE_LINES lines of a full-screen
// picture. The panel reads its lines from PSRAM too; a long write without a pause leaves it no time, and it shows
// wrong lines (measured on the board).
void dm_pace(void);
// From the platform: a clock in microseconds (DM_BENCH).
uint64_t dm_now_us(void);
#define DM_PACE_LINES 16

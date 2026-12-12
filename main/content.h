// What the screen shows. Call all functions with the LVGL lock held.
#pragma once
#include <stdbool.h>
#include <stdint.h>

void content_init(void);                                   // empty screen with the waiting text
int content_apply(uint8_t type, const uint8_t *p, uint32_t len);  // DM_TEXT or DM_IMAGE; returns a DM_ status
void content_notice(const char *text);                     // overlay above the content (pairing code); NULL hides it
void content_sleep(bool off);                              // hides the content and stops the animation

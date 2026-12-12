// The touch menu: hold a finger on the screen for 1 s. It also turns the screen off after the set time without a
// touch. Platform-neutral (the simulator uses it). Call all functions with the LVGL lock held.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t brightness;  // 0 off .. 255
    uint8_t sleep;       // index into the "Screen off after" choices; 0: never
} menu_settings;

typedef struct {
    void (*backlight)(uint8_t level);
    void (*save)(const menu_settings *s);
    // A TEXT payload (a quick status): show it and keep it, as a message from the phone. The callee copies it.
    void (*show)(const uint8_t *payload, uint32_t len);
    void (*status)(char *buf, size_t cap);  // lines for the status section
} menu_platform;

void menu_init(const menu_platform *p, menu_settings s);
void menu_brightness(uint8_t level);  // the brightness from the phone
void menu_open(void);

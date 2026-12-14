// The touch menu: hold a finger on the screen (DM_LONG_PRESS_MS). It also turns the screen off after the set time
// without a touch. The Settings page (Bluetooth, Wi-Fi, PIN) needs the PIN. Platform-neutral (the
// simulator uses it). Call all functions with the LVGL lock held.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"

typedef struct {
    uint8_t brightness;  // 0 off .. 255
    uint8_t sleep;       // index into the "Screen off after" choices; 0: never
    char pin[DM_PIN_MAX + 1];
} menu_settings;

typedef struct {
    void (*backlight)(uint8_t level);
    void (*save)(const menu_settings *s);
    // A TEXT payload (a quick status): show it and keep it, as a message from the phone. The callee copies it.
    void (*show)(const uint8_t *payload, uint32_t len);
    void (*status)(char *buf, size_t cap);  // lines for the status sections
    void (*forget_phones)(void);            // remove all bonds; disconnect the phone
    void (*allow_pairing)(void);            // open the pairing window again (DM_PAIRING_WINDOW_S)
    // Wi-Fi. wifi_networks: the names of the last scan, one per line; false while the scan runs.
    void (*wifi_scan)(void);
    bool (*wifi_networks)(char *buf, size_t cap);
    void (*wifi_connect)(const char *ssid, const char *password);
    void (*wifi_forget)(void);
    void (*wifi_status)(char *buf, size_t cap);  // the state, and the address of the web page when connected
} menu_platform;

void menu_init(const menu_platform *p, menu_settings s);
void menu_brightness(uint8_t level);  // the brightness from the phone
void menu_open(void);
// True while a quick status or the built-in sequence shows: then a tap shows the next quick status.
void menu_allow_tap(bool on);
// A new PIN from the paired phone (its link is encrypted and authenticated). Returns a DM_ status.
int menu_set_pin(const uint8_t *pin, uint32_t len);
// For the web page: the PIN check with the lock of the keypad (DM_PIN_ codes), the settings, the screen-off time.
int menu_pin_check(const char *pin, uint32_t *wait_ms);
void menu_get_settings(menu_settings *out);
void menu_set_sleep(uint8_t index);

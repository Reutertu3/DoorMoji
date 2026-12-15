// The touch menu: hold a finger on the screen (DM_LONG_PRESS_MS). It also turns the screen off after the set time
// without a touch. The Settings page (tabs: Display, Colour, Wi-Fi, Bluetooth, Security, Info) needs the PIN. Platform-neutral (the
// simulator uses it). Call all functions with the LVGL lock held.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "calib.h"
#include "config.h"

typedef struct {
    uint8_t brightness;  // 0 off .. 255
    uint8_t sleep;       // index into the "Screen off after" choices; 0: never
    char pin[DM_PIN_MAX + 1];
    uint8_t grace;       // index into the "Ask for the PIN again after" choices; 0: each time
    uint8_t tap;         // 1: a tap on the screen shows the next quick status
    uint8_t menu_close;  // index into the "Menu closes after" choices
    dm_calib calib;      // the colours of the panel (Settings, Colour)
} menu_settings;

enum { MENU_WIFI_OFF, MENU_WIFI_BUSY, MENU_WIFI_FAILED, MENU_WIFI_UP };

typedef struct {
    void (*backlight)(uint8_t level);
    void (*save)(const menu_settings *s);
    // A quick status (TEXT, IMAGE or EFFECT payload): show it and keep it, as a message from the phone. The callee
    // copies it.
    void (*show)(uint8_t type, const uint8_t *payload, uint32_t len);
    void (*status)(char *buf, size_t cap);  // lines for the status sections
    void (*forget_phones)(void);            // remove all bonds; disconnect the phone
    void (*allow_pairing)(void);            // open the pairing window again (DM_PAIRING_WINDOW_S)
    // Wi-Fi. wifi_networks: the names of the last scan, one per line; false while the scan runs. wifi_saved: the
    // display has the password of the network (from a connection before). wifi_connect with password NULL uses
    // the saved password. wifi_forget forgets the network in use.
    void (*wifi_scan)(void);
    bool (*wifi_networks)(char *buf, size_t cap);
    bool (*wifi_saved)(const char *ssid);
    void (*wifi_connect)(const char *ssid, const char *password);
    void (*wifi_forget)(void);
    // The state as text (the stage, the reason of a failure, the address of the web page). Returns a MENU_WIFI_.
    int (*wifi_status)(char *buf, size_t cap);
    void (*calibrate)(const dm_calib *c);        // the colours of the panel; the menu then draws all again
} menu_platform;

void menu_init(const menu_platform *p, menu_settings s);
void menu_brightness(uint8_t level);  // the brightness from the phone
void menu_calibrate(const dm_calib *c);  // the colours from the phone
void menu_open(void);
// True while a quick status or the built-in sequence shows: then a tap shows the next quick status.
void menu_allow_tap(bool on);
// A new PIN from the paired phone (its link is encrypted and authenticated). Returns a DM_ status.
int menu_set_pin(const uint8_t *pin, uint32_t len);
// For the web page: the PIN check with the lock of the keypad (DM_PIN_ codes), the settings, the screen-off time.
int menu_pin_check(const char *pin, uint32_t *wait_ms);
void menu_get_settings(menu_settings *out);
void menu_set_sleep(uint8_t index);
// The app changed a quick status (dm_preset_set): new labels on the buttons.
void menu_presets_changed(void);

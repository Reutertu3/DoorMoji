// DoorMoji configuration: the values that you can change for your installation. Rebuild after a change.
// Plain values only: the simulator (sim/) uses this file too. The pins of the board are in board.c.
#pragma once

// --- Bluetooth -------------------------------------------------------------------------------------------------

// The name that the phone shows. DoorMoji Studio finds the display by its service UUID, not by this name.
#define DM_NAME "DoorMoji"
// After power-on, and after "Allow a new phone" in the menu, a new phone can pair during this time (seconds).
// When no phone is paired, pairing is always possible.
#define DM_PAIRING_WINDOW_S 120
// Advertising interval (ms) while a new phone can pair, and after. Longer is less power, slower to find.
#define DM_ADV_FAST_MS 100
#define DM_ADV_SLOW_MS 1000
// When the phone sends nothing for this time (s), the display asks for a slow connection interval.
#define DM_BLE_IDLE_S 5

// --- Wi-Fi and web page ------------------------------------------------------------------------------------------

// Set up Wi-Fi on the Settings page of the touch menu (PIN). The display then shows its address; the web page there
// needs the same PIN. The display also answers to http://DM_HOSTNAME.local (mDNS).
#define DM_HOSTNAME "doormoji"
#define DM_WIFI_RETRY_S 10     // wait before a new connection attempt after the network is lost
#define DM_WEB_SESSION_S 900   // a web login ends after this time without a request

// --- Settings PIN ----------------------------------------------------------------------------------------------

// The PIN of the Settings page of the touch menu (Bluetooth, Wi-Fi) and of the web page. Change it after the first
// start (menu, web page or DoorMoji Studio); the menu shows a warning while this default is in use. 4 to 8 digits.
#define DM_DEFAULT_PIN "1234"
#define DM_PIN_MIN 4
#define DM_PIN_MAX 8
// Wrong PINs: the first DM_PIN_FREE_TRIES are free. Each further wrong PIN locks the keypad, first for
// DM_PIN_LOCK_S seconds, then for double the time before, up to DM_PIN_LOCK_MAX_S.
#define DM_PIN_FREE_TRIES 3
#define DM_PIN_LOCK_S 30
#define DM_PIN_LOCK_MAX_S 3600

// --- Touch menu and screen -------------------------------------------------------------------------------------

#define DM_LONG_PRESS_MS 1000   // hold time that opens the menu
#define DM_MENU_REFR_MS 10      // refresh and touch period while the menu is open (the content period is 33 ms)
// The defaults of the settings of the touch menu (Settings, Display and Security). 1: a short tap on the screen shows
// the next quick status, without the phone. 0: a tap does nothing. A person at the door can also tap.
#define DM_TAP_NEXT_STATUS 1
#define DM_DEFAULT_MENU_CLOSE 0  // "Menu closes after": 0: 30 s, 1: 1 min, 2: 2 min, 3: 5 min
// "Ask for the PIN again after": 0 each time, 1: 1 min, 2: 5 min, 3: 15 min, 4: 1 h. In this time after the PIN,
// Settings opens without the PIN. A person at the door can open it in this time.
#define DM_DEFAULT_PIN_GRACE 0
#define DM_DEFAULT_BRIGHTNESS 200
#define DM_DEFAULT_SLEEP 0      // "Screen off after": 0 never, 1: 1 min, 2: 5 min, 3: 15 min, 4: 1 h

// The built-in quick statuses of the menu: text and colour (RGB). Six fit on the screen. DoorMoji Studio can
// replace each one with a text, image or effect (PROTOCOL.md, PRESET); the colour stays.
#define DM_QUICK_STATUSES                                                                                         \
    X("Come in", 0xABBD86)                                                                                        \
    X("Busy", 0xF0B24A)                                                                                           \
    X("Do not disturb", 0xFF7370)                                                                                 \
    X("Back soon", 0xF7EDDC)                                                                                      \
    X("Away", 0xB8AE9C)                                                                                           \
    X("In a meeting", 0xF29C72)
#define DM_QUICK_STATUS_SIZE 112  // font size in pixels
#define DM_QUICK_STATUS_BG 0x10100C

// --- Calibration of the board (board.c) ------------------------------------------------------------------------

// The datasheet allows 25 MHz, but above ~18 MHz the PSRAM cannot feed the panel and the picture shifts. Lower
// it if the picture drifts sideways; raise it only together with a larger bounce buffer.
#define DM_PCLK_HZ (18 * 1000 * 1000)
#define DM_BOUNCE_LINES 10
// Lines of each of the two LVGL draw buffers in internal RAM (board.c): 1600 bytes for each line and buffer. More
// lines draw a large change in fewer steps, but leave less internal RAM for Wi-Fi and the web server.
#define DM_DRAW_LINES 12
// The pause after each band of 16 lines of a full-screen picture (content.c, player.c), in us: the panel needs time
// to read its lines from PSRAM. Increase it if the screen flickers when a sequence step changes.
#define DM_PACE_US 300
// PWM frequency of the backlight. The PWM switches the EN pin of the boost LED driver, which starts slowly: at
// 5 kHz the screen is much too dark (test on the board). Change it if the backlight whines or flickers on camera.
#define DM_BACKLIGHT_HZ 1000
// The lowest CPU clock (MHz) when the CPU has nothing to do. The CPU fills the bounce buffers in an interrupt;
// at 80 MHz it can be too slow and the picture drifts. Try 80 on the board for more power saving.
#define DM_PM_MIN_MHZ 160
// 1: a test build for the frame rate. The built-in sequence then has all transitions and plays at each start, and
// the serial log shows the frames per second and the time for each transition picture (GRAPHICS.md).
#define DM_BENCH 0
#define DM_TOUCH_I2C_HZ 400000

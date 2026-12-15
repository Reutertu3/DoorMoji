#include "menu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "content.h"
#include "player.h"
#include "lvgl.h"
#include "pin.h"
#include "preset.h"
#include "proto.h"

extern const unsigned char b612_bold_ttf[];
extern const size_t b612_bold_ttf_len;

// The Dark theme of DoorMoji Studio (OxideFPV).
#define C_BG 0x10100C
#define C_RAISED 0x36352D
#define C_PRESSED 0x4E4C41
#define C_TEXT 0xF7EDDC
#define C_MUTED 0xB8AE9C
#define C_COMMAND 0xF29C72
#define C_COMMAND_FILL 0xB34C2A
#define C_ENGAGED 0xABBD86
#define C_CAUTION 0xF0B24A
#define C_WARNING 0xFF7370

#define TOP 72  // below the title bar
#define N(a) (sizeof(a) / sizeof *(a))

static const uint16_t sleep_s[] = {0, 60, 300, 900, 3600};
static const char *const sleep_map[] = {"Never", "1 min", "5 min", "15 min", "1 h", ""};
static const uint16_t grace_s[] = {0, 60, 300, 900, 3600};
static const char *const grace_map[] = {"Each time", "1 min", "5 min", "15 min", "1 h", ""};
static const uint16_t close_s[] = {30, 60, 120, 300};
static const char *const close_map[] = {"30 s", "1 min", "2 min", "5 min", ""};
static const char *const tap_map[] = {"Does nothing", "Next status", ""};
enum { TAB_DISPLAY, TAB_COLOUR, TAB_WIFI, TAB_BT, TAB_SECURITY, TAB_INFO, TAB_KEEP };
static const char *const keypad_map[] = {"1", "2", "3", "\n", "4", "5", "6", "\n", "7", "8", "9", "\n",
                                         "Clear", "0", "OK", ""};

typedef enum { PIN_UNLOCK, PIN_NEW, PIN_REPEAT } pin_mode;

static const menu_platform *plat;
static menu_settings set;
#define MAX_NETWORKS 10

static lv_obj_t *panel, *title, *top_button, *page_main, *page_pin, *page_settings, *page_pass;
static lv_obj_t *preset_buttons[DM_PRESETS];
static lv_obj_t *status, *slider, *sleep_matrix, *pin_dots, *pin_message, *forget;
static lv_obj_t *bt_status, *bt_message, *pin_note, *info, *wifi_status, *wifi_list, *wifi_forget, *pass_area;
static lv_font_t *font, *small;
static bool asleep, forget_armed, tap_allowed, unlocked;
static uint32_t slept_at, woke_at, unlocked_at;
static unsigned preset_shown = DM_PRESETS - 1;  // the first tap shows the first quick status
static dm_pin_guard guard;
static pin_mode mode;
static char entered[DM_PIN_MAX + 1], new_pin[DM_PIN_MAX + 1];
static char networks[MAX_NETWORKS][33], ssid[33];
static bool scanning, naming;  // naming: the keyboard takes the name of a hidden network

static lv_obj_t *text(lv_obj_t *parent, const char *s, lv_font_t *f, uint32_t color, int width);

// --- Pages -----------------------------------------------------------------------------------------------------

static bool visible(lv_obj_t *o) { return !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN); }

// The button at the top: "Settings" on the main page, "Back" in Settings. Hidden on the other pages.
static void show_page(lv_obj_t *page, const char *heading) {
    lv_obj_t *pages[] = {page_main, page_pin, page_settings, page_pass};
    for (size_t i = 0; i < N(pages); i++)
        pages[i] == page ? lv_obj_remove_flag(pages[i], LV_OBJ_FLAG_HIDDEN) : lv_obj_add_flag(pages[i], LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(title, heading);
    lv_label_set_text(lv_obj_get_child(top_button, 0), page == page_main ? "Settings" : "Back");
    if (page != page_pin) lv_obj_remove_flag(top_button, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(top_button, LV_OBJ_FLAG_HIDDEN);
}

// After the PIN, Settings opens without the PIN for the grace time, counted from the last use of Settings.
static bool in_grace(void) {
    return dm_pin_in_grace(unlocked, unlocked_at, grace_s[set.grace] * 1000u, lv_tick_get());
}

// While the menu is open, the content below it stops: no effect, animation or sequence step is drawn under the menu.
// Closing locks Settings again (after the grace time): the next opening starts on the main page.
static void fast(bool on);

static void close_menu(void) {
    if (visible(page_settings) || visible(page_pass)) unlocked_at = lv_tick_get();
    if (!lv_obj_has_flag(panel, LV_OBJ_FLAG_HIDDEN)) content_sleep(false), player_sleep(false), fast(false);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
    show_page(page_main, "DoorMoji");
    memset(entered, 0, sizeof entered);
    memset(new_pin, 0, sizeof new_pin);
    if (pass_area) lv_textarea_set_text(pass_area, "");
}

static void sleep_now(void) {
    close_menu();
    content_sleep(true);
    player_sleep(true);
    plat->backlight(0);
    asleep = true, slept_at = lv_tick_get();
}

static void wake(void) {
    asleep = false, woke_at = lv_tick_get();
    content_sleep(false);
    player_sleep(false);
    plat->backlight(set.brightness);
}

static void refresh_status(void) {
    char buf[360];
    plat->status(buf, sizeof buf);
    // Each new text lays out the label again with the TrueType font: set only a changed text.
    lv_obj_t *labels[] = {status, bt_status, info};
    for (size_t i = 0; i < N(labels); i++)
        if (strcmp(lv_label_get_text(labels[i]), buf)) lv_label_set_text(labels[i], buf);
}

// The content stops under the menu, so the menu can refresh and read the touch more often: the keys answer sooner.
static void fast(bool on) {
    lv_timer_t *refr = lv_display_get_refr_timer(NULL);
    if (refr) lv_timer_set_period(refr, on ? DM_MENU_REFR_MS : LV_DEF_REFR_PERIOD);
    for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i))
        if (lv_indev_get_read_timer(i)) lv_timer_set_period(lv_indev_get_read_timer(i), on ? DM_MENU_REFR_MS : LV_DEF_REFR_PERIOD);
}

static void show_dots(void) {
    char d[DM_PIN_MAX * 4 + 1] = "";
    for (size_t i = 0; entered[i]; i++) strcat(d, "• ");
    lv_label_set_text(pin_dots, d);
}

static void show_wait(uint32_t ms) {
    char m[64];
    snprintf(m, sizeof m, "Too many wrong PINs.\nTry again in %lu s.", (unsigned long)((ms + 999) / 1000));
    lv_label_set_text(pin_message, m);
}

static void open_pin(pin_mode m, const char *message) {
    mode = m;
    memset(entered, 0, sizeof entered);
    show_dots();
    lv_label_set_text(pin_message, message);
    static const char *const headings[] = {"Enter the PIN", "New PIN", "New PIN again"};
    show_page(page_pin, headings[m]);
    if (m == PIN_UNLOCK && dm_pin_wait_ms(&guard, lv_tick_get())) show_wait(dm_pin_wait_ms(&guard, lv_tick_get()));
}

static void refresh_wifi(void);
static void scan(void);

// Settings on a tab (or the tab that shows: TAB_KEEP). message: a result for the Bluetooth or Security tab.
static void open_settings(int tab, const char *message) {
    unlocked = true, unlocked_at = lv_tick_get();
    forget_armed = false;
    lv_label_set_text(lv_obj_get_child(forget, 0), "Forget all phones");
    lv_label_set_text(bt_message, tab == TAB_BT && message ? message : "");
    bool default_pin = !strcmp(set.pin, DM_DEFAULT_PIN), note = tab == TAB_SECURITY && message;
    lv_label_set_text(pin_note, note ? message : default_pin ? "The PIN is the default PIN. Change it." : "");
    lv_obj_set_style_text_color(pin_note, lv_color_hex(note ? C_ENGAGED : C_CAUTION), 0);
    if (tab != TAB_KEEP) lv_tabview_set_active(page_settings, (uint32_t)tab, LV_ANIM_OFF);
    refresh_status();
    refresh_wifi();
    show_page(page_settings, "Settings");
    if (lv_tabview_get_tab_active(page_settings) == TAB_WIFI && !scanning && !lv_obj_get_child_count(wifi_list)) scan();
}

static void on_network(lv_event_t *e);
static void on_hidden(lv_event_t *e);

static lv_obj_t *list_button(const char *label, uint32_t color, lv_event_cb_t cb, int n) {
    lv_obj_t *b = lv_button_create(wifi_list);
    lv_obj_set_size(b, LV_PCT(100), 56);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_RAISED), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, label);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_font(l, small, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(uintptr_t)n);
    return b;
}

// The names of the last scan as buttons. A saved network (with a check mark) connects without the password. A
// hidden network sends no name: the last button asks for it.
static void fill_networks(const char *names) {
    lv_obj_clean(wifi_list);
    int n = 0;
    for (const char *p = names; *p && n < MAX_NETWORKS; n++) {
        size_t len = strcspn(p, "\n");
        snprintf(networks[n], sizeof networks[n], "%.*s", (int)(len < 32 ? len : 32), p);
        char label[48];
        snprintf(label, sizeof label, "%s%s", networks[n], plat->wifi_saved(networks[n]) ? "  " LV_SYMBOL_OK : "");
        list_button(label, C_TEXT, on_network, n);
        p += len;
        if (*p) p++;
    }
    if (!n) text(wifi_list, "No network found. Search again.", small, C_MUTED, 0);
    list_button("Hidden network…", C_MUTED, on_hidden, 0);
}

static void refresh_wifi(void) {
    static const uint32_t colors[] = {[MENU_WIFI_OFF] = C_MUTED, [MENU_WIFI_BUSY] = C_COMMAND,
                                      [MENU_WIFI_FAILED] = C_CAUTION, [MENU_WIFI_UP] = C_ENGAGED};
    char buf[200];
    int st = plat->wifi_status(buf, sizeof buf);
    if (strcmp(lv_label_get_text(wifi_status), buf)) lv_label_set_text(wifi_status, buf);
    lv_obj_set_style_text_color(wifi_status, lv_color_hex(colors[st >= 0 && st < (int)N(colors) ? st : 0]), 0);
    if (st == MENU_WIFI_OFF) lv_obj_add_flag(wifi_forget, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(wifi_forget, LV_OBJ_FLAG_HIDDEN);
    if (!scanning) return;
    char names[MAX_NETWORKS * 34];
    if (plat->wifi_networks(names, sizeof names)) scanning = false, fill_networks(names);
}

static void scan(void) {
    scanning = true;
    lv_obj_clean(wifi_list);
    text(wifi_list, "Searching…", small, C_MUTED, 0);
    plat->wifi_scan();
}


static void tick(lv_timer_t *t) {
    (void)t;
    uint32_t idle = lv_display_get_inactive_time(NULL);
    if (asleep) {
        // A touch or new content after the screen went off.
        if (idle < lv_tick_elaps(slept_at)) wake();
        return;
    }
    bool open = !lv_obj_has_flag(panel, LV_OBJ_FLAG_HIDDEN);
    if (open && idle > close_s[set.menu_close] * 1000u) close_menu();
    else if (open) refresh_status();
    if (open && visible(page_settings) && lv_tabview_get_tab_active(page_settings) == TAB_WIFI) refresh_wifi();
    if (open && mode == PIN_UNLOCK && !lv_obj_has_flag(page_pin, LV_OBJ_FLAG_HIDDEN)) {
        uint32_t w = dm_pin_wait_ms(&guard, lv_tick_get());
        if (w) show_wait(w);
    }
    uint32_t limit = sleep_s[set.sleep] * 1000u;
    if (limit && idle >= limit) sleep_now();
}

// --- Events ----------------------------------------------------------------------------------------------------

static void on_long_press(lv_event_t *e) {
    (void)e;
    if (!asleep) menu_open();
}

static void on_close(lv_event_t *e) {
    (void)e;
    close_menu();
}

// Back from the keypad: to Settings when the PIN changes, else to the main page.
static void on_back(lv_event_t *e) {
    (void)e;
    if (mode == PIN_UNLOCK) show_page(page_main, "DoorMoji");
    else open_settings(TAB_SECURITY, NULL);
}

static void on_top(lv_event_t *e) {
    (void)e;
    if (visible(page_pass)) {  // no password: back to the networks
        lv_textarea_set_text(pass_area, "");
        naming = false;
        open_settings(TAB_WIFI, NULL);
    } else if (visible(page_settings)) unlocked_at = lv_tick_get(), show_page(page_main, "DoorMoji");
    else if (in_grace()) open_settings(TAB_KEEP, NULL);
    else open_pin(PIN_UNLOCK, "");
}

static void on_off(lv_event_t *e) {
    (void)e;
    sleep_now();
}

static void show_preset(unsigned i) {
    preset_shown = i;
    uint8_t type;
    uint32_t len;
    uint8_t *p = dm_preset_load(i, &type, &len);
    if (p) plat->show(type, p, len);
    free(p);
}

void menu_presets_changed(void) {
    dm_preset_refresh();
    for (unsigned i = 0; i < DM_PRESETS; i++)
        if (preset_buttons[i]) lv_label_set_text(lv_obj_get_child(preset_buttons[i], 0), dm_preset_label(i));
}

static void on_preset(lv_event_t *e) {
    show_preset((unsigned)(uintptr_t)lv_event_get_user_data(e));
    close_menu();
}

// Content from the phone or the web page stays: the tap does nothing then. The tap that wakes the screen does not
// change the status.
static void on_tap(lv_event_t *e) {
    (void)e;
    if (set.tap && tap_allowed && !asleep && lv_tick_elaps(woke_at) > DM_LONG_PRESS_MS)
        show_preset((preset_shown + 1) % DM_PRESETS);
}

static void on_slider(lv_event_t *e) {
    set.brightness = (uint8_t)lv_slider_get_value(lv_event_get_target(e));
    plat->backlight(set.brightness);
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) plat->save(&set);
}

static void on_sleep(lv_event_t *e) {
    uint32_t i = lv_buttonmatrix_get_selected_button(lv_event_get_target(e));
    if (i >= N(sleep_s)) return;
    set.sleep = (uint8_t)i;
    plat->save(&set);
}

// The choice matrices of Settings: the user data is the setting.
static void on_choice(lv_event_t *e) {
    uint32_t i = lv_buttonmatrix_get_selected_button(lv_event_get_target(e));
    uint8_t *v = lv_event_get_user_data(e);
    size_t n = v == &set.grace ? N(grace_s) : v == &set.menu_close ? N(close_s) : 2;
    if (i >= n) return;
    *v = (uint8_t)i;
    plat->save(&set);
}

static void on_key(lv_event_t *e) {
    uint32_t id = lv_buttonmatrix_get_selected_button(lv_event_get_target(e));
    const char *key = lv_buttonmatrix_get_button_text(lv_event_get_target(e), id);
    if (!key) return;
    size_t n = strlen(entered);
    if (mode == PIN_UNLOCK && dm_pin_wait_ms(&guard, lv_tick_get())) return;
    if (!strcmp(key, "Clear")) {
        memset(entered, 0, sizeof entered);
    } else if (strcmp(key, "OK")) {
        if (n < DM_PIN_MAX) entered[n] = key[0];
    } else if (mode == PIN_UNLOCK) {
        int r = dm_pin_check(&guard, entered, set.pin, lv_tick_get());
        memset(entered, 0, sizeof entered);
        uint32_t w = dm_pin_wait_ms(&guard, lv_tick_get());
        if (r == DM_PIN_OK) {
            open_settings(TAB_KEEP, NULL);
            return;
        }
        if (w) show_wait(w);
        else lv_label_set_text(pin_message, "Wrong PIN.");
    } else if (mode == PIN_NEW) {
        if (!dm_pin_valid(entered)) {
            memset(entered, 0, sizeof entered);
            lv_label_set_text(pin_message, "Use 4 to 8 digits.");
        } else {
            memcpy(new_pin, entered, sizeof new_pin);
            open_pin(PIN_REPEAT, "Type the new PIN again.");
            return;
        }
    } else if (!strcmp(entered, new_pin)) {
        memcpy(set.pin, new_pin, sizeof set.pin);
        plat->save(&set);
        open_settings(TAB_SECURITY, "The PIN is changed.");
        return;
    } else {
        open_pin(PIN_NEW, "The two PINs are not the same.\nStart again.");
        return;
    }
    show_dots();
}

static void on_allow(lv_event_t *e) {
    (void)e;
    plat->allow_pairing();
    char m[64];
    snprintf(m, sizeof m, "A new phone can pair for %d s.", DM_PAIRING_WINDOW_S);
    open_settings(TAB_BT, m);
}

// Two taps: one tap must not remove all phones.
static void on_forget(lv_event_t *e) {
    (void)e;
    if (!forget_armed) {
        forget_armed = true;
        lv_label_set_text(lv_obj_get_child(forget, 0), "Tap again to forget all");
        return;
    }
    plat->forget_phones();
    open_settings(TAB_BT, "All phones are forgotten.\nA new phone can pair now.");
}

static void on_change_pin(lv_event_t *e) {
    (void)e;
    open_pin(PIN_NEW, "Type a new PIN: 4 to 8 digits.");
}

static void on_tab(lv_event_t *e) {
    (void)e;
    if (lv_tabview_get_tab_active(page_settings) == TAB_WIFI) {
        refresh_wifi();
        if (!scanning && !lv_obj_get_child_count(wifi_list)) scan();
    }
}

static void on_scan(lv_event_t *e) {
    (void)e;
    scan();
}

static void on_wifi_forget(lv_event_t *e) {
    (void)e;
    plat->wifi_forget();
    refresh_wifi();
}

// The keyboard page asks for the password of ssid, or (naming) for the name of a hidden network.
static void ask(bool name) {
    naming = name;
    lv_textarea_set_text(pass_area, "");
    lv_textarea_set_password_mode(pass_area, !name);
    lv_textarea_set_max_length(pass_area, name ? 32 : 63);
    lv_textarea_set_placeholder_text(pass_area, name ? "Network name" : "Password (empty: open network)");
    char heading[64];
    if (name) snprintf(heading, sizeof heading, "Name of the hidden network");
    else snprintf(heading, sizeof heading, "Password: %s", ssid);
    show_page(page_pass, heading);
}

// A saved network connects without the password.
static void choose(const char *name) {
    snprintf(ssid, sizeof ssid, "%s", name);
    naming = false;
    if (plat->wifi_saved(ssid)) {
        plat->wifi_connect(ssid, NULL);
        open_settings(TAB_WIFI, NULL);
    } else ask(false);
}

static void on_network(lv_event_t *e) {
    unsigned i = (unsigned)(uintptr_t)lv_event_get_user_data(e);
    if (i < MAX_NETWORKS) choose(networks[i]);
}

static void on_hidden(lv_event_t *e) {
    (void)e;
    ask(true);
}

// The OK key of the keyboard: the name, then the password connects. The close key goes back.
static void on_keyboard(lv_event_t *e) {
    const char *t = lv_textarea_get_text(pass_area);
    if (lv_event_get_code(e) == LV_EVENT_READY && naming) {
        if (t[0]) choose(t);  // choose copies t before the text area changes
        return;
    }
    if (lv_event_get_code(e) == LV_EVENT_READY) plat->wifi_connect(ssid, t);
    lv_textarea_set_text(pass_area, "");
    naming = false;
    open_settings(TAB_WIFI, NULL);
}

// --- Construction ----------------------------------------------------------------------------------------------

static void style_button(lv_obj_t *b, uint32_t bg) {
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_text_color(b, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_text_font(b, font, 0);
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, uint32_t bg, lv_event_cb_t cb, void *user) {
    lv_obj_t *b = lv_button_create(parent);
    style_button(b, bg);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    return b;
}

static lv_obj_t *text(lv_obj_t *parent, const char *s, lv_font_t *f, uint32_t color, int width) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, s);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_set_style_text_line_space(l, 4, 0);
    if (width) lv_obj_set_width(l, width);
    return l;
}

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, lv_flex_flow_t flow) {
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_set_pos(c, x, y);
    lv_obj_set_size(c, w, h);
    lv_obj_set_flex_flow(c, flow);
    lv_obj_set_style_pad_row(c, 12, 0);
    lv_obj_set_style_pad_column(c, 12, 0);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    return c;
}

static void style_matrix(lv_obj_t *m) {
    lv_obj_set_style_bg_opa(m, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(m, 0, 0);
    lv_obj_set_style_pad_all(m, 0, 0);
    lv_obj_set_style_pad_column(m, 6, 0);
    lv_obj_set_style_pad_row(m, 6, 0);
    lv_obj_set_style_text_color(m, lv_color_hex(C_TEXT), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(m, lv_color_hex(C_RAISED), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(m, lv_color_hex(C_PRESSED), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(m, lv_color_hex(C_COMMAND_FILL), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_radius(m, 8, LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(m, 0, LV_PART_ITEMS);
}

static lv_obj_t *matrix(lv_obj_t *parent, const char *const *map, int w, int h) {
    lv_obj_t *m = lv_buttonmatrix_create(parent);
    lv_buttonmatrix_set_map(m, map);
    lv_obj_set_size(m, w, h);
    style_matrix(m);
    return m;
}

static lv_obj_t *page(void) {
    lv_obj_t *p = box(panel, 0, TOP, DM_WIDTH, DM_HEIGHT - TOP, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_left(p, 24, 0);
    lv_obj_set_style_pad_right(p, 24, 0);
    lv_obj_set_style_pad_bottom(p, 16, 0);
    lv_obj_set_style_pad_column(p, 24, 0);
    return p;
}

static void build_main(void) {
    page_main = page();
    // Left: quick statuses. Each one replaces the content, as a message from the phone does.
    lv_obj_t *left = box(page_main, 0, 0, 372, LV_PCT(100), LV_FLEX_FLOW_COLUMN);
    text(left, "Show", small, C_MUTED, 0);
    lv_obj_t *grid = box(left, 0, 0, 372, 3 * 84, LV_FLEX_FLOW_ROW_WRAP);
    for (unsigned i = 0; i < DM_PRESETS; i++) {
        lv_obj_t *b = preset_buttons[i] = button(grid, dm_preset_label(i), C_RAISED, on_preset, (void *)(uintptr_t)i);
        lv_obj_set_size(b, 180, 72);
        lv_obj_set_style_border_side(b, LV_BORDER_SIDE_LEFT, 0);
        lv_obj_set_style_border_width(b, 8, 0);
        lv_obj_set_style_border_color(b, lv_color_hex(dm_preset_color(i)), 0);
        lv_obj_set_style_text_font(b, small, 0);
        // A long label from the app (up to DM_PRESET_LABEL_MAX bytes) wraps into two lines.
        lv_obj_t *l = lv_obj_get_child(b, 0);
        lv_obj_set_width(l, 152);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    }
    lv_obj_set_size(button(left, "Screen off now", C_COMMAND_FILL, on_off, NULL), 372, 64);

    // Right: settings and status.
    lv_obj_t *right = box(page_main, 0, 0, 356, LV_PCT(100), LV_FLEX_FLOW_COLUMN);
    text(right, "Brightness", small, C_MUTED, 0);
    slider = lv_slider_create(right);
    lv_obj_set_size(slider, 312, 20);
    lv_obj_set_style_margin_left(slider, 16, 0);
    lv_obj_set_style_margin_top(slider, 12, 0);
    lv_obj_set_style_margin_bottom(slider, 12, 0);
    lv_slider_set_range(slider, 8, 255);
    lv_slider_set_value(slider, set.brightness < 8 ? 8 : set.brightness, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(slider, lv_color_hex(C_RAISED), LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider, lv_color_hex(C_COMMAND), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider, lv_color_hex(C_TEXT), LV_PART_KNOB);
    lv_obj_set_style_pad_all(slider, 10, LV_PART_KNOB);
    lv_obj_add_event_cb(slider, on_slider, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(slider, on_slider, LV_EVENT_RELEASED, NULL);

    text(right, "Screen off after", small, C_MUTED, 0);
    lv_obj_t *m = sleep_matrix = matrix(right, sleep_map, 356, 64);
    lv_obj_set_style_pad_column(m, 4, 0);
    lv_obj_set_style_text_font(m, small, LV_PART_ITEMS);
    lv_buttonmatrix_set_button_ctrl_all(m, LV_BUTTONMATRIX_CTRL_CHECKABLE);
    lv_buttonmatrix_set_one_checked(m, true);
    lv_buttonmatrix_set_button_ctrl(m, set.sleep, LV_BUTTONMATRIX_CTRL_CHECKED);
    lv_obj_add_event_cb(m, on_sleep, LV_EVENT_VALUE_CHANGED, NULL);

    text(right, "Status", small, C_MUTED, 0);
    status = text(right, "", small, C_TEXT, 356);
}

static void build_pin(void) {
    page_pin = page();
    lv_obj_t *left = box(page_pin, 0, 0, 340, LV_PCT(100), LV_FLEX_FLOW_COLUMN);
    pin_dots = text(left, "", font, C_TEXT, 340);
    lv_obj_set_height(pin_dots, 48);
    pin_message = text(left, "", small, C_CAUTION, 340);
    lv_obj_set_flex_grow(pin_message, 1);
    lv_obj_set_size(button(left, "Back", C_RAISED, on_back, NULL), 160, 64);
    lv_obj_t *keys = matrix(page_pin, keypad_map, 388, LV_PCT(100));
    lv_obj_set_style_text_font(keys, font, LV_PART_ITEMS);
    lv_obj_add_event_cb(keys, on_key, LV_EVENT_VALUE_CHANGED, NULL);
}

// A row of choices; the one of *value is checked. on_choice saves it.
static lv_obj_t *choice(lv_obj_t *parent, const char *label, const char *const *map, uint8_t *value, int w) {
    text(parent, label, small, C_MUTED, 0);
    lv_obj_t *m = matrix(parent, map, w, 60);
    lv_obj_set_style_pad_column(m, 4, 0);
    lv_obj_set_style_text_font(m, small, LV_PART_ITEMS);
    lv_buttonmatrix_set_button_ctrl_all(m, LV_BUTTONMATRIX_CTRL_CHECKABLE);
    lv_buttonmatrix_set_one_checked(m, true);
    lv_buttonmatrix_set_button_ctrl(m, *value, LV_BUTTONMATRIX_CTRL_CHECKED);
    lv_obj_add_event_cb(m, on_choice, LV_EVENT_VALUE_CHANGED, value);
    return m;
}

#define TAB_BAR 176
#define TAB_W (DM_WIDTH - TAB_BAR - 48)  // the content of a tab, without its padding

// Colour tab: one slider per value of dm_calib, and a test picture. The panel shows each change at once.
static lv_obj_t *calib_label[6], *calib_slider[6];
static const char *const calib_names[6] = {"Saturation", "Contrast", "Gamma", "Red", "Green", "Blue"};

static void calib_labels(void) {
    const uint8_t *v = &set.calib.saturation;
    for (int i = 0; i < 6; i++) lv_label_set_text_fmt(calib_label[i], "%s  %u %%", calib_names[i], v[i]);
}

static void calib_apply(void) {
    plat->calibrate(&set.calib);
    lv_obj_invalidate(lv_screen_active());  // the frame buffers keep the old colours until all is drawn again
}

static void on_calib(lv_event_t *e) {
    int i = (int)(uintptr_t)lv_event_get_user_data(e);
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) return plat->save(&set);
    (&set.calib.saturation)[i] = (uint8_t)lv_slider_get_value(calib_slider[i]);
    calib_labels();
    calib_apply();
}

static void on_calib_reset(lv_event_t *e) {
    (void)e;
    set.calib = (dm_calib)DM_CALIB_NEUTRAL;
    for (int i = 0; i < 6; i++) lv_slider_set_value(calib_slider[i], 100, LV_ANIM_OFF);
    calib_labels();
    calib_apply();
    plat->save(&set);
}

static void build_colour_tab(lv_obj_t *t) {
    lv_obj_t *left = box(t, 0, 0, 392, LV_PCT(100), LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(left, 2, 0);
    for (int i = 0; i < 6; i++) {
        calib_label[i] = text(left, "", small, C_MUTED, 0);
        lv_obj_t *sl = calib_slider[i] = lv_slider_create(left);
        lv_obj_set_size(sl, 352, 14);
        lv_obj_set_style_margin_left(sl, 16, 0);
        lv_obj_set_style_margin_top(sl, 8, 0);
        lv_obj_set_style_margin_bottom(sl, 8, 0);
        lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_MAIN);
        lv_slider_set_range(sl, dm_calib_min[i], dm_calib_max[i]);
        lv_slider_set_value(sl, (&set.calib.saturation)[i], LV_ANIM_OFF);
        lv_obj_set_style_bg_color(sl, lv_color_hex(C_RAISED), LV_PART_MAIN);
        lv_obj_set_style_bg_color(sl, lv_color_hex(C_COMMAND), LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(sl, lv_color_hex(C_TEXT), LV_PART_KNOB);
        lv_obj_set_style_pad_all(sl, 8, LV_PART_KNOB);
        lv_obj_add_event_cb(sl, on_calib, LV_EVENT_VALUE_CHANGED, (void *)(uintptr_t)i);
        lv_obj_add_event_cb(sl, on_calib, LV_EVENT_RELEASED, (void *)(uintptr_t)i);
    }
    calib_labels();
    // A grey ramp and the primary colours: grey must stay grey from black to white.
    lv_obj_t *right = box(t, 0, 0, TAB_W - 392 - 24, LV_PCT(100), LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(right, 0, 0);
    for (int i = 0; i < 8; i++) {
        lv_obj_t *g = box(right, 0, 0, LV_PCT(100), 22, LV_FLEX_FLOW_ROW);
        uint32_t v = (uint32_t)(i * 255 / 7);
        lv_obj_set_style_bg_color(g, lv_color_hex(v << 16 | v << 8 | v), 0);
        lv_obj_set_style_bg_opa(g, LV_OPA_COVER, 0);
    }
    static const uint32_t primaries[] = {0xFF0000, 0x00FF00, 0x0000FF, 0xF7EDDC};
    for (int i = 0; i < 4; i++) {
        lv_obj_t *g = box(right, 0, 0, LV_PCT(100), 26, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_bg_color(g, lv_color_hex(primaries[i]), 0);
        lv_obj_set_style_bg_opa(g, LV_OPA_COVER, 0);
    }
    lv_obj_t *reset = button(right, "Reset", C_RAISED, on_calib_reset, NULL);
    lv_obj_set_size(reset, LV_PCT(100), 60);
    lv_obj_set_style_margin_top(reset, 12, 0);
}


static lv_obj_t *tab(const char *name, lv_flex_flow_t flow) {
    lv_obj_t *t = lv_tabview_add_tab(page_settings, name);
    lv_obj_set_flex_flow(t, flow);
    lv_obj_set_style_pad_all(t, 0, 0);
    lv_obj_set_style_pad_left(t, 24, 0);
    lv_obj_set_style_pad_right(t, 24, 0);
    lv_obj_set_style_pad_bottom(t, 16, 0);
    lv_obj_set_style_pad_row(t, 12, 0);
    lv_obj_set_style_pad_column(t, 24, 0);
    return t;
}

static void build_settings(void) {
    page_settings = lv_tabview_create(panel);
    lv_obj_set_pos(page_settings, 0, TOP);
    lv_obj_set_size(page_settings, DM_WIDTH, DM_HEIGHT - TOP);
    lv_tabview_set_tab_bar_position(page_settings, LV_DIR_LEFT);
    lv_tabview_set_tab_bar_size(page_settings, TAB_BAR);
    lv_obj_set_style_bg_opa(page_settings, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(lv_tabview_get_content(page_settings), LV_OBJ_FLAG_SCROLLABLE);  // no swipe between tabs
    lv_obj_add_event_cb(page_settings, on_tab, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *t = tab("Display", LV_FLEX_FLOW_COLUMN);
    choice(t, "A tap on the screen", tap_map, &set.tap, TAB_W);
    choice(t, "The menu closes after", close_map, &set.menu_close, TAB_W);
    text(t, "Brightness and \"Screen off after\" are on the main page of the menu.", small, C_MUTED, TAB_W);

    build_colour_tab(tab("Colour", LV_FLEX_FLOW_ROW));

    t = tab("Wi-Fi", LV_FLEX_FLOW_ROW);
    lv_obj_t *left = box(t, 0, 0, 236, LV_PCT(100), LV_FLEX_FLOW_COLUMN);
    wifi_status = text(left, "", small, C_TEXT, 236);
    lv_obj_set_flex_grow(wifi_status, 1);
    text(left, LV_SYMBOL_OK " the display has the password.", small, C_MUTED, 236);
    wifi_forget = button(left, "Forget this network", C_COMMAND_FILL, on_wifi_forget, NULL);
    lv_obj_set_size(wifi_forget, 236, 64);
    lv_obj_set_style_text_font(wifi_forget, small, 0);
    lv_obj_t *right = box(t, 0, 0, TAB_W - 236 - 24, LV_PCT(100), LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(button(right, "Search networks", C_RAISED, on_scan, NULL), TAB_W - 236 - 24, 60);
    wifi_list = box(right, 0, 0, TAB_W - 236 - 24, 0, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_grow(wifi_list, 1);
    lv_obj_set_style_pad_row(wifi_list, 8, 0);
    lv_obj_add_flag(wifi_list, LV_OBJ_FLAG_SCROLLABLE);

    t = tab("Bluetooth", LV_FLEX_FLOW_COLUMN);
    char allow[48];
    snprintf(allow, sizeof allow, "Allow a new phone (%d s)", DM_PAIRING_WINDOW_S);
    lv_obj_t *row = box(t, 0, 0, TAB_W, 72, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(button(row, allow, C_RAISED, on_allow, NULL), (TAB_W - 12) / 2, 72);
    forget = button(row, "Forget all phones", C_COMMAND_FILL, on_forget, NULL);
    lv_obj_set_size(forget, (TAB_W - 12) / 2, 72);
    lv_obj_set_style_text_font(lv_obj_get_child(row, 0), small, 0), lv_obj_set_style_text_font(forget, small, 0);
    bt_message = text(t, "", small, C_ENGAGED, TAB_W);
    bt_status = text(t, "", small, C_TEXT, TAB_W);

    t = tab("Security", LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(button(t, "Change PIN", C_RAISED, on_change_pin, NULL), 280, 64);
    pin_note = text(t, "", small, C_CAUTION, TAB_W);
    choice(t, "Ask for the PIN again after", grace_map, &set.grace, TAB_W);
    text(t, "In this time after the PIN, Settings opens without the PIN. A person at the door can open it then.",
         small, C_MUTED, TAB_W);

    t = tab("Info", LV_FLEX_FLOW_COLUMN);
    info = text(t, "", small, C_TEXT, TAB_W);

    lv_obj_t *bar = lv_tabview_get_tab_bar(page_settings);
    lv_obj_set_style_bg_color(bar, lv_color_hex(C_BG), 0);
    lv_obj_set_style_pad_left(bar, 16, 0);
    lv_obj_set_style_pad_row(bar, 8, 0);
    for (uint32_t i = 0; i < lv_obj_get_child_count(bar); i++) {
        lv_obj_t *b = lv_obj_get_child(bar, (int32_t)i);
        style_button(b, C_RAISED);
        lv_obj_set_style_text_font(b, small, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_CHECKED);
        lv_obj_set_style_bg_color(b, lv_color_hex(C_COMMAND_FILL), LV_STATE_CHECKED);
        lv_obj_set_style_text_color(b, lv_color_hex(C_TEXT), LV_STATE_CHECKED);
        lv_obj_set_style_border_width(b, 0, LV_STATE_CHECKED);
        lv_obj_set_style_margin_right(b, 8, 0);
    }
}

// A WPA password can have each printable ASCII character: the letters pages and the symbols page have all of
// them. Only the keys that are commands have the command colour.
#define CMD(w) (LV_KEYBOARD_CTRL_BUTTON_FLAGS | (w))
#define BOTTOM_ROW LV_SYMBOL_KEYBOARD, LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_OK, ""
#define BOTTOM_CTRL CMD(2), CMD(2), 6, CMD(2), CMD(2)
static const char *const kb_lower[] = {
    "1#", "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", LV_SYMBOL_BACKSPACE, "\n",
    "ABC", "a", "s", "d", "f", "g", "h", "j", "k", "l", "\n",
    "-", "_", "z", "x", "c", "v", "b", "n", "m", ".", ",", "@", "\n", BOTTOM_ROW};
static const char *const kb_upper[] = {
    "1#", "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", LV_SYMBOL_BACKSPACE, "\n",
    "abc", "A", "S", "D", "F", "G", "H", "J", "K", "L", "\n",
    "-", "_", "Z", "X", "C", "V", "B", "N", "M", ".", ",", "@", "\n", BOTTOM_ROW};
static const lv_buttonmatrix_ctrl_t kb_letters_ctrl[] = {
    CMD(6), 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, CMD(6),
    CMD(8), 4, 4, 4, 4, 4, 4, 4, 4, 4,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    BOTTOM_CTRL};
static const char *const kb_symbols[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", LV_SYMBOL_BACKSPACE, "\n",
    "abc", "!", "@", "#", "$", "%", "^", "&", "*", "(", ")", "\n",
    "-", "_", "=", "+", "[", "]", "{", "}", "\\", "|", ";", "\n",
    ":", "'", "\"", ",", ".", "<", ">", "/", "?", "`", "~", "\n", BOTTOM_ROW};
static const lv_buttonmatrix_ctrl_t kb_symbols_ctrl[] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, CMD(2),
    CMD(2), 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    BOTTOM_CTRL};

static void build_password(void) {
    page_pass = box(panel, 0, TOP, DM_WIDTH, DM_HEIGHT - TOP, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(page_pass, 16, 0);
    lv_obj_set_style_pad_bottom(page_pass, 8, 0);
    lv_obj_set_style_pad_row(page_pass, 8, 0);
    pass_area = lv_textarea_create(page_pass);
    lv_textarea_set_one_line(pass_area, true);
    lv_textarea_set_password_mode(pass_area, true);
    lv_textarea_set_max_length(pass_area, 63);
    lv_textarea_set_placeholder_text(pass_area, "Password");
    lv_obj_set_width(pass_area, LV_PCT(100));
    lv_obj_set_style_text_font(pass_area, font, 0);
    lv_obj_set_style_text_color(pass_area, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_bg_color(pass_area, lv_color_hex(0x0B0F13), 0);
    lv_obj_set_style_border_color(pass_area, lv_color_hex(0x8C8778), 0);
    lv_obj_t *kb = lv_keyboard_create(page_pass);
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_TEXT_LOWER, kb_lower, kb_letters_ctrl);
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_TEXT_UPPER, kb_upper, kb_letters_ctrl);
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_SPECIAL, kb_symbols, kb_symbols_ctrl);
    lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_keyboard_set_textarea(kb, pass_area);
    lv_obj_set_width(kb, LV_PCT(100));
    lv_obj_set_flex_grow(kb, 1);
    style_matrix(kb);
    lv_obj_set_style_text_font(kb, small, LV_PART_ITEMS);
    lv_obj_add_event_cb(kb, on_keyboard, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb, on_keyboard, LV_EVENT_CANCEL, NULL);
}

void menu_init(const menu_platform *p, menu_settings s) {
    plat = p, set = s;
    if (set.sleep >= N(sleep_s)) set.sleep = 0;
    if (set.grace >= N(grace_s)) set.grace = 0;
    if (set.menu_close >= N(close_s)) set.menu_close = 0;
    if (set.tap > 1) set.tap = DM_TAP_NEXT_STATUS;
    if (!dm_pin_valid(set.pin)) memcpy(set.pin, DM_DEFAULT_PIN, sizeof DM_DEFAULT_PIN);
    dm_calib_clamp(&set.calib);
    plat->calibrate(&set.calib);
    font = lv_tiny_ttf_create_data(b612_bold_ttf, b612_bold_ttf_len, 26);
    small = lv_tiny_ttf_create_data(b612_bold_ttf, b612_bold_ttf_len, 20);
    // B612 has no LVGL symbols (keyboard keys): they come from Montserrat.
    if (font) font->fallback = &lv_font_montserrat_20;
    if (small) small->fallback = &lv_font_montserrat_20;

    for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i))
        lv_indev_set_long_press_time(i, DM_LONG_PRESS_MS);
    lv_obj_add_event_cb(lv_screen_active(), on_long_press, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_event_cb(lv_screen_active(), on_tap, LV_EVENT_SHORT_CLICKED, NULL);
    lv_timer_create(tick, 500, NULL);

    panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel, DM_WIDTH, DM_HEIGHT);
    lv_obj_set_style_bg_color(panel, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);  // no press goes through to the content
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    title = text(panel, "DoorMoji", font, C_TEXT, 0);
    lv_obj_set_pos(title, 24, 18);
    lv_obj_t *close = button(panel, "Close", C_RAISED, on_close, NULL);
    lv_obj_set_size(close, 140, 56);
    lv_obj_align(close, LV_ALIGN_TOP_RIGHT, -16, 8);
    top_button = button(panel, "Settings", C_RAISED, on_top, NULL);
    lv_obj_set_size(top_button, 180, 56);
    lv_obj_align(top_button, LV_ALIGN_TOP_RIGHT, -168, 8);

    build_main();
    build_pin();
    build_settings();
    build_password();
    close_menu();
}

void menu_brightness(uint8_t level) {
    set.brightness = level;
    lv_slider_set_value(slider, level, LV_ANIM_OFF);
    if (!asleep) plat->backlight(level);
    plat->save(&set);
}

void menu_calibrate(const dm_calib *c) {
    set.calib = *c;
    if (calib_slider[0]) {
        for (int i = 0; i < 6; i++) lv_slider_set_value(calib_slider[i], (&set.calib.saturation)[i], LV_ANIM_OFF);
        calib_labels();
    }
    calib_apply();
    plat->save(&set);
}

int menu_set_pin(const uint8_t *p, uint32_t len) {
    char pin[DM_PIN_MAX + 1] = "";
    if (len < DM_PIN_MIN || len > DM_PIN_MAX) return DM_ERR_FORMAT;
    memcpy(pin, p, len);
    if (!dm_pin_valid(pin)) return DM_ERR_FORMAT;
    memcpy(set.pin, pin, sizeof set.pin);
    plat->save(&set);
    return DM_OK;
}

int menu_pin_check(const char *pin, uint32_t *wait_ms) {
    int r = dm_pin_check(&guard, pin, set.pin, lv_tick_get());
    *wait_ms = dm_pin_wait_ms(&guard, lv_tick_get());
    return r;
}

void menu_get_settings(menu_settings *out) { *out = set; }

void menu_set_sleep(uint8_t index) {
    if (index >= N(sleep_s)) return;
    set.sleep = index;
    lv_buttonmatrix_set_button_ctrl(sleep_matrix, index, LV_BUTTONMATRIX_CTRL_CHECKED);
    plat->save(&set);
}

void menu_allow_tap(bool on) { tap_allowed = on; }

void menu_open(void) {
    refresh_status();
    if (lv_obj_has_flag(panel, LV_OBJ_FLAG_HIDDEN)) content_sleep(true), player_sleep(true), fast(true);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_HIDDEN);
}

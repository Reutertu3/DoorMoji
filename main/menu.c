#include "menu.h"

#include <stdio.h>
#include <string.h>

#include "content.h"
#include "lvgl.h"
#include "proto.h"

extern const unsigned char b612_bold_ttf[];
extern const size_t b612_bold_ttf_len;

// The Dark theme of DoorMoji Studio (OxideFPV).
#define C_BG 0x10100C
#define C_SURFACE 0x272720
#define C_RAISED 0x36352D
#define C_PRESSED 0x4E4C41
#define C_TEXT 0xF7EDDC
#define C_MUTED 0xB8AE9C
#define C_COMMAND 0xF29C72
#define C_COMMAND_FILL 0xB34C2A
#define C_ENGAGED 0xABBD86
#define C_CAUTION 0xF0B24A
#define C_WARNING 0xFF7370

#define LONG_PRESS_MS 1000
#define MENU_IDLE_MS 30000

static const uint16_t sleep_s[] = {0, 60, 300, 900, 3600};
static const char *const sleep_map[] = {"Never", "1 min", "5 min", "15 min", "1 h", ""};

static const struct {
    const char *text;
    uint32_t color;
} presets[] = {
    {"Come in", C_ENGAGED},   {"Busy", C_CAUTION},     {"Do not disturb", C_WARNING},
    {"Back soon", C_TEXT},    {"Away", C_MUTED},       {"In a meeting", C_COMMAND},
};

static const menu_platform *plat;
static menu_settings set;
static lv_obj_t *panel, *status, *slider;
static lv_font_t *font, *small;
static bool asleep;
static uint32_t slept_at;

static void close_menu(void) { lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN); }

static void sleep_now(void) {
    close_menu();
    content_sleep(true);
    plat->backlight(0);
    asleep = true, slept_at = lv_tick_get();
}

static void wake(void) {
    asleep = false;
    content_sleep(false);
    plat->backlight(set.brightness);
}

static void refresh_status(void) {
    char buf[320];
    plat->status(buf, sizeof buf);
    lv_label_set_text(status, buf);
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
    if (open && idle > MENU_IDLE_MS) close_menu();
    else if (open) refresh_status();
    uint32_t limit = sleep_s[set.sleep] * 1000u;
    if (limit && idle >= limit) sleep_now();
}

static void on_long_press(lv_event_t *e) {
    (void)e;
    if (!asleep) menu_open();
}

static void on_close(lv_event_t *e) {
    (void)e;
    close_menu();
}

static void on_off(lv_event_t *e) {
    (void)e;
    sleep_now();
}

static void on_preset(lv_event_t *e) {
    unsigned i = (unsigned)(uintptr_t)lv_event_get_user_data(e);
    dm_text t = {.bg = {0x10, 0x10, 0x0C}, .size = 112, .text = presets[i].text,
                 .text_len = (uint32_t)strlen(presets[i].text)};
    uint32_t c = presets[i].color;
    t.fg = (dm_rgb){(uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c};
    uint8_t p[64];
    uint32_t n = dm_text_build(&t, p, sizeof p);
    if (n) plat->show(p, n);
    close_menu();
}

static void on_slider(lv_event_t *e) {
    lv_obj_t *s = lv_event_get_target(e);
    set.brightness = (uint8_t)lv_slider_get_value(s);
    plat->backlight(set.brightness);
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) plat->save(&set);
}

static void on_sleep(lv_event_t *e) {
    uint32_t i = lv_buttonmatrix_get_selected_button(lv_event_get_target(e));
    if (i >= sizeof sleep_s / sizeof *sleep_s) return;
    set.sleep = (uint8_t)i;
    plat->save(&set);
}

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

static lv_obj_t *caption(lv_obj_t *parent, const char *text) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, small, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(C_MUTED), 0);
    return l;
}

static lv_obj_t *column(lv_obj_t *parent, int x, int w) {
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_set_pos(c, x, 72);
    lv_obj_set_size(c, w, 480 - 72 - 16);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, 12, 0);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    return c;
}

void menu_init(const menu_platform *p, menu_settings s) {
    plat = p, set = s;
    if (set.sleep >= sizeof sleep_s / sizeof *sleep_s) set.sleep = 0;
    font = lv_tiny_ttf_create_data(b612_bold_ttf, b612_bold_ttf_len, 26);
    small = lv_tiny_ttf_create_data(b612_bold_ttf, b612_bold_ttf_len, 20);

    for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i))
        lv_indev_set_long_press_time(i, LONG_PRESS_MS);
    lv_obj_add_event_cb(lv_screen_active(), on_long_press, LV_EVENT_LONG_PRESSED, NULL);
    lv_timer_create(tick, 500, NULL);

    panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel, DM_WIDTH, DM_HEIGHT);
    lv_obj_set_style_bg_color(panel, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);  // no press goes through to the content
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(panel);
    lv_label_set_text(title, "DoorMoji");
    lv_obj_set_style_text_font(title, font, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(C_TEXT), 0);
    lv_obj_set_pos(title, 24, 18);
    lv_obj_t *close = button(panel, "Close", C_RAISED, on_close, NULL);
    lv_obj_set_size(close, 140, 56);
    lv_obj_align(close, LV_ALIGN_TOP_RIGHT, -16, 8);

    // Left: quick statuses. Each one replaces the content, as a message from the phone does.
    lv_obj_t *left = column(panel, 24, 372);
    caption(left, "Show");
    lv_obj_t *grid = lv_obj_create(left);
    lv_obj_remove_style_all(grid);
    lv_obj_set_size(grid, 372, 3 * 84);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(grid, 12, 0);
    lv_obj_set_style_pad_column(grid, 12, 0);
    for (unsigned i = 0; i < sizeof presets / sizeof *presets; i++) {
        lv_obj_t *b = button(grid, presets[i].text, C_RAISED, on_preset, (void *)(uintptr_t)i);
        lv_obj_set_size(b, 180, 72);
        lv_obj_set_style_border_side(b, LV_BORDER_SIDE_LEFT, 0);
        lv_obj_set_style_border_width(b, 8, 0);
        lv_obj_set_style_border_color(b, lv_color_hex(presets[i].color), 0);
        lv_obj_set_style_text_font(b, small, 0);
    }
    lv_obj_t *off = button(left, "Screen off now", C_COMMAND_FILL, on_off, NULL);
    lv_obj_set_size(off, 372, 64);

    // Right: settings and status.
    lv_obj_t *right = column(panel, 420, 356);
    caption(right, "Brightness");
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

    caption(right, "Screen off after");
    lv_obj_t *m = lv_buttonmatrix_create(right);
    lv_buttonmatrix_set_map(m, sleep_map);
    lv_buttonmatrix_set_button_ctrl_all(m, LV_BUTTONMATRIX_CTRL_CHECKABLE);
    lv_buttonmatrix_set_one_checked(m, true);
    lv_buttonmatrix_set_button_ctrl(m, set.sleep, LV_BUTTONMATRIX_CTRL_CHECKED);
    lv_obj_set_size(m, 356, 64);
    lv_obj_set_style_bg_opa(m, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(m, 0, 0);
    lv_obj_set_style_pad_all(m, 0, 0);
    lv_obj_set_style_pad_column(m, 4, 0);
    lv_obj_set_style_text_font(m, small, LV_PART_ITEMS);
    lv_obj_set_style_text_color(m, lv_color_hex(C_TEXT), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(m, lv_color_hex(C_RAISED), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(m, lv_color_hex(C_COMMAND_FILL), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_radius(m, 8, LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(m, 0, LV_PART_ITEMS);
    lv_obj_add_event_cb(m, on_sleep, LV_EVENT_VALUE_CHANGED, NULL);

    caption(right, "Status");
    status = lv_label_create(right);
    lv_obj_set_width(status, 356);
    lv_obj_set_style_text_font(status, small, 0);
    lv_obj_set_style_text_color(status, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_text_line_space(status, 4, 0);

    close_menu();
}

void menu_brightness(uint8_t level) {
    set.brightness = level;
    lv_slider_set_value(slider, level, LV_ANIM_OFF);
    if (!asleep) plat->backlight(level);
    plat->save(&set);
}

void menu_open(void) {
    refresh_status();
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_HIDDEN);
}

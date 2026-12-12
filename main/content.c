#include "content.h"

#include <stdlib.h>
#include <string.h>

#include "lvgl.h"
#include "proto.h"

extern const unsigned char b612_bold_ttf[];
extern const size_t b612_bold_ttf_len;

static lv_obj_t *root, *label, *canvas, *notice;
static lv_font_t *text_font, *notice_font;
static uint16_t *pixels;  // the canvas buffer, DM_WIDTH x DM_HEIGHT RGB565
static dm_image image;
static uint16_t frame, pal[256];
static const uint8_t *shown;  // the indices on the canvas now; NULL: the canvas holds no frame
static lv_timer_t *timer;
static char *text_copy;

static lv_color_t color(dm_rgb c) { return lv_color_make(c.r, c.g, c.b); }

// Only the box of the pixels that changed since the last frame is drawn and sent to the panel. Most animations
// change a small part of the image, and each changed pixel costs PSRAM bandwidth three times (canvas, frame
// buffer, copy to the second frame buffer).
static void draw_frame(void) {
    const int w = image.w, h = image.h;
    // Integer scale: pixel art keeps sharp square pixels.
    int s = DM_WIDTH / w < DM_HEIGHT / h ? DM_WIDTH / w : DM_HEIGHT / h;
    int ox = (DM_WIDTH - w * s) / 2, oy = (DM_HEIGHT - h * s) / 2;
    uint16_t delay;
    const uint8_t *px = dm_image_frame(&image, frame, &delay);
    if (timer) lv_timer_set_period(timer, delay < 20 ? 20 : delay);
    int x0 = 0, y0 = 0, x1 = w - 1, y1 = h - 1;
    if (shown) {
        x0 = w, y0 = h, x1 = -1, y1 = -1;
        for (int y = 0; y < h; y++) {
            const uint8_t *a = px + (size_t)y * w, *b = shown + (size_t)y * w;
            if (!memcmp(a, b, (size_t)w)) continue;
            int l = 0, r = w - 1;
            while (a[l] == b[l]) l++;
            while (a[r] == b[r]) r--;
            if (y0 > y) y0 = y;
            y1 = y;
            if (x0 > l) x0 = l;
            if (x1 < r) x1 = r;
        }
    }
    shown = px;
    if (x1 < 0) return;
    const size_t run = (size_t)(x1 - x0 + 1) * s;
    for (int y = y0; y <= y1; y++) {
        uint16_t *row = pixels + (size_t)(oy + y * s) * DM_WIDTH + ox + x0 * s;
        const uint8_t *src = px + (size_t)y * w;
        for (int x = x0; x <= x1; x++)
            for (int k = 0; k < s; k++) row[(x - x0) * s + k] = pal[src[x]];
        for (int k = 1; k < s; k++) memcpy(row + (size_t)k * DM_WIDTH, row, run * 2);
    }
    lv_area_t a = {ox + x0 * s, oy + y0 * s, ox + (x1 + 1) * s - 1, oy + (y1 + 1) * s - 1};
    lv_obj_invalidate_area(canvas, &a);
}

static void next_frame(lv_timer_t *t) {
    (void)t;
    frame = (uint16_t)((frame + 1) % image.frames);
    draw_frame();
}

static void clear(void) {
    if (timer) lv_timer_delete(timer), timer = NULL;
    free(image.data);
    image.data = NULL;
    shown = NULL;
    lv_obj_add_flag(canvas, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(label, LV_OBJ_FLAG_HIDDEN);
}

static void show_text(dm_text *t) {
    clear();
    lv_font_t *font = lv_tiny_ttf_create_data(b612_bold_ttf, b612_bold_ttf_len, t->size);
    if (!font) return;
    char *copy = malloc(t->text_len + 1);
    if (!copy) {
        lv_tiny_ttf_destroy(font);
        return;
    }
    memcpy(copy, t->text, t->text_len);
    copy[t->text_len] = 0;
    lv_obj_set_style_bg_color(root, color(t->bg), 0);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color(t->fg), 0);
    lv_label_set_long_mode(label, t->scroll ? LV_LABEL_LONG_SCROLL_CIRCULAR : LV_LABEL_LONG_WRAP);
    lv_obj_set_width(label, t->scroll ? DM_WIDTH : DM_WIDTH - 32);
    lv_label_set_text_static(label, copy);
    lv_obj_center(label);
    lv_obj_remove_flag(label, LV_OBJ_FLAG_HIDDEN);
    // The label used the old font and text until here.
    if (text_font) lv_tiny_ttf_destroy(text_font);
    free(text_copy);
    text_font = font, text_copy = copy;
}

void content_init(void) {
    lv_obj_t *scr = lv_screen_active();
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    // root holds the content: content_sleep hides it. It is not clickable, so a press goes to the screen.
    root = lv_obj_create(scr);
    lv_obj_remove_style_all(root);
    lv_obj_set_size(root, DM_WIDTH, DM_HEIGHT);
    lv_obj_remove_flag(root, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    // The background is on root, not on the screen: a snapshot of root is the full picture (player.c).
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root, lv_color_black(), 0);
    pixels = malloc((size_t)DM_WIDTH * DM_HEIGHT * 2);
    canvas = lv_canvas_create(root);
    if (pixels) lv_canvas_set_buffer(canvas, pixels, DM_WIDTH, DM_HEIGHT, LV_COLOR_FORMAT_RGB565);
    label = lv_label_create(root);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);

    notice_font = lv_tiny_ttf_create_data(b612_bold_ttf, b612_bold_ttf_len, 56);
    notice = lv_label_create(lv_layer_top());
    lv_obj_set_style_text_font(notice, notice_font, 0);
    lv_obj_set_style_text_color(notice, lv_color_hex(0xF7EDDC), 0);
    lv_obj_set_style_text_align(notice, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_color(notice, lv_color_hex(0x272720), 0);
    lv_obj_set_style_bg_opa(notice, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(notice, lv_color_hex(0xF29C72), 0);
    lv_obj_set_style_border_width(notice, 3, 0);
    lv_obj_set_style_radius(notice, 8, 0);
    lv_obj_set_style_pad_all(notice, 32, 0);
    lv_obj_add_flag(notice, LV_OBJ_FLAG_HIDDEN);

    static const char waiting[] = "DoorMoji\nOpen DoorMoji Studio";
    dm_text t = {.fg = {0xF7, 0xED, 0xDC}, .bg = {0x10, 0x10, 0x0C}, .size = 56, .text = waiting,
                 .text_len = sizeof waiting - 1};
    show_text(&t);
}

int content_apply(uint8_t type, const uint8_t *p, uint32_t len) {
    if (len > DM_MAX_PAYLOAD) return DM_ERR_SIZE;
    if (type == DM_TEXT) {
        dm_text t;
        int r = dm_text_parse(p, len, &t);
        if (r == DM_OK) show_text(&t), lv_display_trigger_activity(NULL);
        return r;
    }
    if (type != DM_IMAGE) return DM_ERR_FORMAT;
    if (!pixels) return DM_ERR_MEMORY;
    dm_image im;
    int r = dm_image_decode(p, len, &im);
    if (r != DM_OK) return r;
    clear();
    image = im, frame = 0;
    for (int i = 0; i < im.colors; i++) {
        const uint8_t *c = im.data + i * 3;
        pal[i] = lv_color_to_u16(lv_color_make(c[0], c[1], c[2]));
    }
    lv_obj_set_style_bg_color(root, color(im.bg), 0);
    lv_canvas_fill_bg(canvas, color(im.bg), LV_OPA_COVER);
    lv_obj_remove_flag(canvas, LV_OBJ_FLAG_HIDDEN);
    if (im.frames > 1) timer = lv_timer_create(next_frame, 100, NULL);
    draw_frame();
    // New content wakes the screen.
    lv_display_trigger_activity(NULL);
    return DM_OK;
}

void content_sleep(bool off) {
    if (off) lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(root, LV_OBJ_FLAG_HIDDEN);
    if (timer) off ? lv_timer_pause(timer) : lv_timer_resume(timer);
}

lv_obj_t *content_root(void) { return root; }

void content_pause(bool on) {
    if (timer) on ? lv_timer_pause(timer) : lv_timer_resume(timer);
}

void content_notice(const char *text) {
    if (!text) {
        lv_obj_add_flag(notice, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_label_set_text(notice, text);
    lv_obj_center(notice);
    lv_obj_move_foreground(notice);  // above the menu
    lv_obj_remove_flag(notice, LV_OBJ_FLAG_HIDDEN);
    lv_display_trigger_activity(NULL);
}

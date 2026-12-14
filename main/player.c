#include "player.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "content.h"
#include "lvgl.h"
#include "src/lvgl_private.h"
#include "proto.h"
#include "seq.h"
#include "config.h"

#define FRAME_MS 33     // up to 30 pictures per second in a transition

static dm_seq seq;
static bool playing, asleep;
static uint16_t cur;
static uint32_t seed;
static lv_timer_t *hold, *step_timer;
static uint32_t hold_ms, hold_at, hold_left;  // the hold timer: its period, its start, the rest while paused
// The transition, above the content. It draws the two frozen pictures straight into the draw buffer of LVGL (a strip
// in internal RAM on the display): no third full-screen picture to write and read again in PSRAM.
static lv_obj_t *overlay;
static lv_draw_buf_t *from, *to;  // RGB565, full screen
static uint32_t started;
static uint16_t duration;
static uint8_t kind;
static float shown_t;
static bool clip;    // Fade, Dissolve, Blinds: only the box where the two pictures are different changes
static int box[4];
static uint32_t bench_pictures;
static uint64_t bench_us;

static void free_buffers(void) {
    lv_draw_buf_t **b[] = {&from, &to};
    for (int i = 0; i < 2; i++)
        if (*b[i]) lv_draw_buf_destroy(*b[i]), *b[i] = NULL;
}

static void end_transition(void) {
    if (step_timer) lv_timer_delete(step_timer), step_timer = NULL;
    if (overlay) lv_obj_add_flag(overlay, LV_OBJ_FLAG_HIDDEN);
    free_buffers();
    content_pause(false);
}

static void invalidate(void *ctx, int x0, int y0, int x1, int y1) {
    if (clip) {
        x0 = LV_MAX(x0, box[0]), y0 = LV_MAX(y0, box[1]), x1 = LV_MIN(x1, box[2]), y1 = LV_MIN(y1, box[3]);
        if (x0 > x1 || y0 > y1) return;
    }
    lv_area_t a = {x0, y0, x1, y1};
    lv_obj_invalidate_area(ctx, &a);
}

static void run_hold(uint32_t ms) {
    hold_ms = ms, hold_at = lv_tick_get();
    lv_timer_set_period(hold, ms);
    lv_timer_reset(hold);
    lv_timer_resume(hold);
}

static void start_hold(void) { run_hold(seq.steps[cur].hold_ms); }

static void on_frame(lv_timer_t *t) {
    (void)t;
    // The last picture (the new screen) is on the panel, and the content below is the same picture: the overlay goes
    // without a full redraw of the screen.
    if (shown_t >= 1) {
        if (DM_BENCH)
            printf("bench: transition %u, %lu pictures in %lu ms, %lu us to draw each\n", kind,
                   (unsigned long)bench_pictures, (unsigned long)lv_tick_elaps(started),
                   (unsigned long)(bench_us / (bench_pictures ? bench_pictures : 1)));
        bench_pictures = 0, bench_us = 0;
        lv_display_enable_invalidation(NULL, false);
        end_transition();
        lv_display_enable_invalidation(NULL, true);
        start_hold();
        return;
    }
    float v = (float)lv_tick_elaps(started) / duration;
    if (v > shown_t) {
        float t0 = shown_t;
        shown_t = v;
        bench_pictures++;
        dm_transition_dirty(kind, t0, v, invalidate, overlay);
    }
}

static void on_overlay(lv_event_t *e) {
    if (lv_event_get_code(e) == LV_EVENT_COVER_CHECK) {
        lv_event_set_cover_res(e, LV_COVER_RES_COVER);  // LVGL does not draw the paused content below
        return;
    }
    lv_layer_t *layer = lv_event_get_layer(e);
    const lv_area_t *c = &layer->_clip_area, *b = &layer->buf_area;
    lv_area_t a = {LV_MAX(c->x1, b->x1), LV_MAX(c->y1, b->y1), LV_MIN(c->x2, b->x2), LV_MIN(c->y2, b->y2)};
    if (!from || !to || layer->color_format != LV_COLOR_FORMAT_RGB565 || a.x1 > a.x2 || a.y1 > a.y2) return;
    // The tasks of the objects below must be done before the direct write (LV_OS_NONE: they run at once).
    for (int i = 0; layer->draw_task_head && i < 64; i++) lv_draw_dispatch();
    uint32_t stride = layer->draw_buf->header.stride / 2;
    uint16_t *dst = (uint16_t *)layer->draw_buf->data + (size_t)(a.y1 - layer->buf_area.y1) * stride +
                    (a.x1 - layer->buf_area.x1);
    uint64_t t0 = DM_BENCH ? dm_now_us() : 0;
    dm_transition_area(kind, (const uint16_t *)from->data, (const uint16_t *)to->data, shown_t, dst, (int)stride,
                       a.x1, a.y1, a.x2, a.y2);
    if (DM_BENCH) bench_us += dm_now_us() - t0;
}

// The picture of the content, drawn in bands with a pause after each. lv_snapshot_take clears the full picture and
// then draws it in one go: for about 90 ms the PSRAM had no time left for the panel, which then showed wrong lines.
// The content root has an opaque background, so the buffer needs no clear.
static lv_draw_buf_t *snapshot(void) {
    lv_obj_t *root = content_root();
    lv_draw_buf_t *b = lv_draw_buf_create(DM_WIDTH, DM_HEIGHT, LV_COLOR_FORMAT_RGB565, DM_WIDTH * 2);
    if (!b) return NULL;
    lv_obj_update_layout(root);
    lv_display_t *d = lv_obj_get_display(root);
    lv_display_t *refreshing = lv_refr_get_disp_refreshing();
    lv_layer_t *head = d->layer_head;
    for (int32_t y = 0; y < DM_HEIGHT; y += DM_PACE_LINES) {
        int32_t n = DM_HEIGHT - y < DM_PACE_LINES ? DM_HEIGHT - y : DM_PACE_LINES;
        lv_draw_buf_t band = *b;
        band.data = b->data + (size_t)y * b->header.stride;
        band.unaligned_data = band.data;
        band.header.h = (uint32_t)n;
        band.data_size = (uint32_t)n * b->header.stride;
        lv_layer_t layer;
        lv_memzero(&layer, sizeof layer);
        layer.draw_buf = &band;
        layer.buf_area = (lv_area_t){0, y, DM_WIDTH - 1, y + n - 1};
        layer.color_format = LV_COLOR_FORMAT_RGB565;
        layer._clip_area = layer.phy_clip_area = layer.buf_area;
        d->layer_head = &layer;
        lv_refr_set_disp_refreshing(d);
        lv_obj_redraw(&layer, root);
        while (layer.draw_task_head) {
            lv_draw_dispatch_wait_for_request();
            lv_draw_dispatch();
        }
        d->layer_head = head;
        lv_refr_set_disp_refreshing(refreshing);
        dm_pace();
    }
    return b;
}

// Shows step i: the old picture, the new content, then the transition between their two pictures.
static void show(uint16_t i) {
    end_transition();
    cur = i;
    const dm_seq_step *s = &seq.steps[i];
    bool animate = s->transition != DM_CUT && s->transition_ms > 0;
    if (animate) from = snapshot();
    uint8_t *p = malloc(s->len ? s->len : 1);
    int r = p && dm_seq_read(s, p) ? content_apply(s->type, p, s->len) : DM_ERR_MEMORY;
    free(p);
    if (r != DM_OK) LV_LOG_WARN("sequence step %u: status %d", i, r);
    if (r == DM_OK && animate && from) {
        content_pause(true);
        to = snapshot();
    }
    if (!to) {  // a cut, or not enough memory for the pictures
        end_transition();
        start_hold();
        return;
    }
    if (!overlay) {
        overlay = lv_obj_create(content_root());
        lv_obj_remove_style_all(overlay);
        lv_obj_set_size(overlay, DM_WIDTH, DM_HEIGHT);
        lv_obj_remove_flag(overlay, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(overlay, on_overlay, LV_EVENT_DRAW_MAIN, NULL);
        lv_obj_add_event_cb(overlay, on_overlay, LV_EVENT_COVER_CHECK, NULL);
    }
    kind = s->transition, duration = s->transition_ms, shown_t = 0, started = lv_tick_get();
    // The first picture (lv_obj_invalidate below) is the full screen: the panel can show effects that the pictures
    // do not have.
    clip = kind == DM_FADE || kind == DM_DISSOLVE || kind == DM_BLINDS;
    if (clip && !dm_diff_box((const uint16_t *)from->data, (const uint16_t *)to->data, box))
        box[0] = box[1] = 1, box[2] = box[3] = 0;  // the same pictures: nothing to change
    lv_obj_move_foreground(overlay);
    lv_obj_remove_flag(overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(overlay);
    step_timer = lv_timer_create(on_frame, FRAME_MS, NULL);
}

static void on_hold(lv_timer_t *t) {
    lv_timer_pause(t);
    show(dm_seq_next(seq.count, seq.random, cur, &seed));
}

int player_start(uint32_t s) {
    player_stop();
    int r = dm_seq_load(&seq);
    if (r != DM_OK) return r;
    if (!hold) hold = lv_timer_create(on_hold, 1000, NULL);
    lv_timer_pause(hold);
    seed = s ? s : 1, playing = true;
    show(0);
    if (asleep) player_sleep(true);
    return DM_OK;
}

void player_stop(void) {
    playing = false;
    end_transition();
    if (hold) lv_timer_pause(hold);
}

void player_sleep(bool off) {
    asleep = off;
    if (!playing) return;
    if (off) {
        // The rest of a transition is not visible: the new step shows at once.
        if (step_timer) end_transition(), start_hold();
        uint32_t gone = lv_tick_elaps(hold_at);
        hold_left = gone < hold_ms ? hold_ms - gone : 1;
        lv_timer_pause(hold);
    } else {
        run_hold(hold_left);
    }
}

bool player_status(char *buf, size_t cap) {
    if (!playing) return false;
    snprintf(buf, cap, "Sequence: %s, step %u of %u", seq.name[0] ? seq.name : "no name",
             (unsigned)cur + 1, (unsigned)seq.count);
    return true;
}

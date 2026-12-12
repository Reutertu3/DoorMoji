#include "player.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "content.h"
#include "lvgl.h"
#include "proto.h"
#include "seq.h"

#define FRAME_MS 50     // 20 pictures per second in a transition
#define FADE_STEPS 10   // a fade changes the full screen: fewer pictures

static dm_seq seq;
static bool playing, asleep;
static uint16_t cur;
static uint32_t seed;
static lv_timer_t *hold, *step_timer;
static uint32_t hold_ms, hold_at, hold_left;  // the hold timer: its period, its start, the rest while paused
static lv_obj_t *overlay;                  // the transition picture, above the content
static lv_draw_buf_t *from, *to, *picture;  // RGB565, full screen
static uint32_t started;
static uint16_t duration;
static uint8_t kind;
static float shown_t;

static void free_buffers(void) {
    lv_draw_buf_t **b[] = {&from, &to, &picture};
    for (int i = 0; i < 3; i++)
        if (*b[i]) lv_draw_buf_destroy(*b[i]), *b[i] = NULL;
}

static void end_transition(void) {
    if (step_timer) lv_timer_delete(step_timer), step_timer = NULL;
    if (overlay) lv_obj_add_flag(overlay, LV_OBJ_FLAG_HIDDEN);
    free_buffers();
    content_pause(false);
}

static void invalidate(void *ctx, int x0, int y0, int x1, int y1) {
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
    float v = (float)lv_tick_elaps(started) / duration;
    if (kind == DM_FADE && v < 1) v = (float)(int)(v * FADE_STEPS) / FADE_STEPS;
    if (v > shown_t) {
        dm_transition(kind, (const uint16_t *)from->data, (const uint16_t *)to->data, (uint16_t *)picture->data,
                      shown_t, v, invalidate, overlay);
        shown_t = v;
    }
    if (v >= 1) end_transition(), start_hold();
}

static lv_draw_buf_t *snapshot(void) {
    lv_draw_buf_t *b = lv_snapshot_take(content_root(), LV_COLOR_FORMAT_RGB565);
    if (b && (b->header.w != DM_WIDTH || b->header.h != DM_HEIGHT || b->header.stride != DM_WIDTH * 2))
        lv_draw_buf_destroy(b), b = NULL;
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
        picture = lv_draw_buf_dup(from);
    }
    if (!to || !picture) {  // a cut, or not enough memory for the pictures
        end_transition();
        start_hold();
        return;
    }
    if (!overlay) {
        overlay = lv_canvas_create(content_root());
        lv_obj_remove_flag(overlay, LV_OBJ_FLAG_CLICKABLE);
    }
    lv_canvas_set_draw_buf(overlay, picture);
    lv_obj_move_foreground(overlay);
    lv_obj_remove_flag(overlay, LV_OBJ_FLAG_HIDDEN);
    kind = s->transition, duration = s->transition_ms, shown_t = 0, started = lv_tick_get();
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

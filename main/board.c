// Guition JC8048W550 (ESP32-S3-WROOM-1 N16R8): 5" 800 x 480 RGB565 panel, GT911 touch and backlight PWM.
// Pins and timings: Doc/5.0 inches IO pin distribution.xlsx and the vendor example. They are known to work.
#include "board.h"

#include <string.h>

#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_rom_sys.h"
#include "content.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_async_memcpy.h"
#include "esp_timer.h"
#include "esp_lvgl_port.h"
#include "config.h"
#include "display/lv_display_private.h"
#include "misc/lv_area_private.h"
#include "proto.h"
#include "seq.h"

// The calibration values (DM_PCLK_HZ, DM_BOUNCE_LINES, DM_BACKLIGHT_HZ, DM_PM_MIN_MHZ) are in config.h.
#define PIN_BACKLIGHT 2
// GT911 on I2C (Doc/: TP_SDA IO19, TP_SCL IO20). The board does not connect its reset and interrupt lines.
#define PIN_TOUCH_SDA 19
#define PIN_TOUCH_SCL 20

static void touch_init(lv_display_t *disp) {
    i2c_master_bus_config_t bc = {.i2c_port = 0, .sda_io_num = PIN_TOUCH_SDA, .scl_io_num = PIN_TOUCH_SCL,
                                  .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
                                  .flags.enable_internal_pullup = true};
    i2c_master_bus_handle_t bus;
    if (i2c_new_master_bus(&bc, &bus) != ESP_OK) return;
    // The GT911 takes its address from the INT level at power-on. INT floats here: try the two.
    const uint8_t addrs[] = {ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS, ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP};
    for (size_t i = 0; i < sizeof addrs; i++) {
        if (i2c_master_probe(bus, addrs[i], 50) != ESP_OK) continue;
        esp_lcd_panel_io_i2c_config_t io_cfg = ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
        io_cfg.dev_addr = addrs[i];
        io_cfg.scl_speed_hz = DM_TOUCH_I2C_HZ;
        esp_lcd_touch_io_gt911_config_t gt = {.dev_addr = addrs[i]};
        esp_lcd_touch_config_t tc = {.x_max = DM_WIDTH, .y_max = DM_HEIGHT, .rst_gpio_num = GPIO_NUM_NC,
                                     .int_gpio_num = GPIO_NUM_NC, .driver_data = &gt};
        esp_lcd_panel_io_handle_t io;
        esp_lcd_touch_handle_t tp;
        if (esp_lcd_new_panel_io_i2c(bus, &io_cfg, &io) != ESP_OK || esp_lcd_touch_new_i2c_gt911(io, &tc, &tp) != ESP_OK)
            continue;
        lvgl_port_touch_cfg_t t = {.disp = disp, .handle = tp};
        lvgl_port_add_touch(&t);
        ESP_LOGI("board", "touch: GT911 at 0x%02x", addrs[i]);
        return;
    }
    ESP_LOGW("board", "touch: no GT911 found");
}

// The display path. LVGL draws strips of DM_DRAW_LINES lines into two buffers in internal RAM. A copy task on core 0
// copies each strip into a frame buffer in PSRAM while LVGL draws the next strip on core 1. With three frame buffers
// (shown, waiting for the vsync, being written), neither LVGL nor the copy task waits for the panel. LVGL never
// blends in PSRAM, and writes each changed pixel there once.
// A frame buffer must contain the full picture: before the first strip of frame N goes into its buffer (written last
// for frame N - 3), the copy task copies the areas of frames N - 2 and N - 1 from the buffer of frame N - 1, except
// the parts that frame N draws again.
#define FBS 3
#define SLOTS 4  // area lists: LVGL fills one while the copy task still uses the lists of the two frames before

typedef struct {
    lv_area_t a[LV_INV_BUF_SIZE];
    uint32_t n;
} frame_areas;

typedef struct {
    lv_area_t area;
    const uint16_t *px;
    const frame_areas *frame;  // set on the first strip of a frame
    bool last;
} strip;

static esp_lcd_panel_handle_t panel;
static lv_display_t *disp;
static uint16_t *fb[FBS];
static SemaphoreHandle_t frame_done, strip_done;
static volatile uint32_t frames_shown;
static QueueHandle_t strips;
static frame_areas slots[SLOTS];
static int slot;
static bool in_frame;

static bool IRAM_ATTR on_frame_done(esp_lcd_panel_handle_t p, const esp_lcd_rgb_panel_event_data_t *e, void *ctx) {
    BaseType_t woken = pdFALSE;
    frames_shown++;
    xSemaphoreGiveFromISR(frame_done, &woken);
    return woken == pdTRUE;
}

static async_memcpy_handle_t dma;

static void copy_area(uint16_t *dst, const uint16_t *src, int32_t src_stride_px, const lv_area_t *a) {
    int32_t w = lv_area_get_width(a);
    // A full-width strip is one block in the frame buffer. The DMA writes PSRAM directly: a CPU write first reads
    // each cache line from PSRAM, so it needs twice the bus time.
    if (dma && w == DM_WIDTH && src_stride_px == DM_WIDTH &&
        esp_memcpy_blocking(dma, dst + (size_t)a->y1 * DM_WIDTH, (void *)src, (size_t)w * lv_area_get_height(a) * 2,
                            -1) == ESP_OK)
        return;
    for (int32_t y = a->y1; y <= a->y2; y++, src += src_stride_px)
        memcpy(dst + (size_t)y * DM_WIDTH + a->x1, src, (size_t)w * 2);
}

// The colour table (calib.h) in PSRAM; NULL: the calibration is neutral and the strips are copied as they are.
static uint16_t *lut_mem;
static uint16_t *volatile lut;

void board_calibrate(const dm_calib *c) {
    if (dm_calib_neutral(c)) {
        lut = NULL;
        return;
    }
    if (!lut_mem && !(lut_mem = heap_caps_malloc(65536 * 2, MALLOC_CAP_SPIRAM))) return;
    dm_calib_lut(c, lut_mem);
    lut = lut_mem;
}

// A strip from LVGL into the frame buffer, through the colour table. The strip is in internal RAM and LVGL does not
// use it until flush_ready: convert it there, then copy it as it is.
static void copy_strip(uint16_t *dst, uint16_t *src, int32_t src_stride_px, const lv_area_t *a) {
    const uint16_t *t = lut;
    if (t) {
        int32_t w = lv_area_get_width(a);
        uint16_t *s = src;
        for (int32_t y = a->y1; y <= a->y2; y++, s += src_stride_px)
            for (int32_t x = 0; x < w; x++) s[x] = t[s[x]];
    }
    copy_area(dst, src, src_stride_px, a);
}

// The areas of `old` minus the areas of `skip1` and `skip2` (may be NULL), from src into dst.
static void sync_areas(uint16_t *dst, const uint16_t *src, const frame_areas *old, const frame_areas *skip1,
                       const frame_areas *skip2) {
    static const frame_areas none;
    if (!skip2) skip2 = &none;
    for (uint32_t i = 0; i < old->n; i++) {
        lv_area_t todo[16] = {old->a[i]};
        int n = 1;
        for (uint32_t j = 0; j < skip1->n + skip2->n && n; j++) {
            const lv_area_t *cut = j < skip1->n ? &skip1->a[j] : &skip2->a[j - skip1->n];
            lv_area_t next[16];
            int m = 0;
            for (int k = 0; k < n; k++) {
                lv_area_t res[4];
                int8_t c = lv_area_diff(res, &todo[k], cut);
                // No room for the pieces (the areas after k need one place each): copy the area whole. Too much is
                // safe: the strips of the new frame are written after the sync.
                if (c < 0 || m + c + (n - k - 1) > 16) next[m++] = todo[k];
                else
                    for (int r = 0; r < c; r++) next[m++] = res[r];
            }
            memcpy(todo, next, sizeof next[0] * (size_t)m), n = m;
        }
        for (int k = 0; k < n; k++) copy_area(dst, src + (size_t)todo[k].y1 * DM_WIDTH + todo[k].x1, DM_WIDTH, &todo[k]);
    }
}

static void copy_task(void *arg) {
    const frame_areas *older = NULL, *prev = NULL, *now = NULL;
    int w = 1, last_fb = 0;  // the panel shows fb[0] after init
    uint32_t submitted_at = 0;
    bool pending = false;
    uint64_t bench_at = 0, bench_copy = 0, bench_sync = 0, bench_start = 0;
    uint32_t bench_frames = 0;
    for (;;) {
        strip s;
        xQueueReceive(strips, &s, portMAX_DELAY);
        uint64_t t0 = DM_BENCH ? dm_now_us() : 0;
        if (s.frame) {
            // The areas that the two frames since the last use of fb[w] changed, each pixel once.
            if (older) sync_areas(fb[w], fb[last_fb], older, s.frame, prev);
            if (prev) sync_areas(fb[w], fb[last_fb], prev, s.frame, NULL);
            now = s.frame;
            if (DM_BENCH) bench_start = t0, bench_sync += dm_now_us() - t0;
        }
        uint64_t t1 = DM_BENCH ? dm_now_us() : 0;
        copy_strip(fb[w], (uint16_t *)s.px, lv_area_get_width(&s.area), &s.area);
        if (DM_BENCH) bench_copy += dm_now_us() - t1;
        lv_display_flush_ready(disp);
        xSemaphoreGive(strip_done);
        if (s.last && DM_BENCH && ++bench_frames && dm_now_us() - bench_at > 1000000) {
            ESP_LOGI("bench", "%lu frames/s, last frame %llu us; for each frame: copy %llu us, sync %llu us",
                     (unsigned long)bench_frames, dm_now_us() - bench_start, bench_copy / bench_frames,
                     bench_sync / bench_frames);
            bench_at = dm_now_us(), bench_frames = 0, bench_copy = bench_sync = 0;
        }
        if (s.last) {
            // One buffer switch at a time: the panel must show the frame before, so that its old buffer is free.
            while (pending && frames_shown - submitted_at < 1) xSemaphoreTake(frame_done, portMAX_DELAY);
            // One line: the driver writes the cache back for the lines of the call, with the interrupts of this core
            // off (esp_cache_msync). The bounce fill reads through the same cache and needs no write-back.
            esp_lcd_panel_draw_bitmap(panel, 0, 0, DM_WIDTH, 1, fb[w]);
            // Count from after the request: a frame end between the two would else count as the switch, and the
            // next frame would be written into the buffer on the panel.
            submitted_at = frames_shown, pending = true;
            older = prev, prev = now, last_fb = w;
            w = (w + 1) % FBS;
        }
    }
}

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) {
    strip s = {.area = *a, .px = (const uint16_t *)px, .last = lv_display_flush_is_last(d)};
    if (!in_frame) {
        frame_areas *f = &slots[slot = (slot + 1) % SLOTS];
        f->n = 0;
        for (uint32_t i = 0; i < d->inv_p; i++)
            if (!d->inv_area_joined[i]) f->a[f->n++] = d->inv_areas[i];
        s.frame = f, in_frame = true;
    }
    if (s.last) in_frame = false;
    xQueueSend(strips, &s, portMAX_DELAY);
}

static void flush_wait(lv_display_t *d) {
    while (d->flushing) xSemaphoreTake(strip_done, portMAX_DELAY);
}

// A change from another task (content, menu) wakes the LVGL task, which can sleep up to 500 ms.
static void on_invalidate(lv_event_t *e) { lvgl_port_task_wake(LVGL_PORT_EVENT_DISPLAY, NULL); }

static lv_display_t *display_init(void) {
    void *f[FBS];
    ESP_ERROR_CHECK(esp_lcd_rgb_panel_get_frame_buffer(panel, FBS, &f[0], &f[1], &f[2]));
    for (int i = 0; i < FBS; i++) fb[i] = f[i];
    async_memcpy_config_t mc = ASYNC_MEMCPY_DEFAULT_CONFIG();
    mc.dma_burst_size = 64;
    if (esp_async_memcpy_install_gdma_ahb(&mc, &dma) != ESP_OK) dma = NULL;
    frame_done = xSemaphoreCreateBinary();
    strip_done = xSemaphoreCreateBinary();
    strips = xQueueCreate(1, sizeof(strip));
    const esp_lcd_rgb_panel_event_callbacks_t cbs = {.on_frame_buf_complete = on_frame_done};
    ESP_ERROR_CHECK(esp_lcd_rgb_panel_register_event_callbacks(panel, &cbs, NULL));
    size_t size = (size_t)DM_WIDTH * DM_DRAW_LINES * 2;
    // 16 bytes: the SIMD loads and stores of dm_fade8_s3
    void *buf1 = heap_caps_aligned_alloc(16, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    void *buf2 = heap_caps_aligned_alloc(16, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    assert(buf1 && buf2);
    lvgl_port_lock(0);
    disp = lv_display_create(DM_WIDTH, DM_HEIGHT);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(disp, buf1, buf2, size, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(disp, flush);
    lv_display_set_flush_wait_cb(disp, flush_wait);
    lv_display_add_event_cb(disp, on_invalidate, LV_EVENT_INVALIDATE_AREA, NULL);
    lvgl_port_unlock();
    xTaskCreatePinnedToCore(copy_task, "lcd_copy", 3072, NULL, 10, NULL, 0);
    return disp;
}

void dm_fade8_s3(uint16_t *o, const uint16_t *f, const uint16_t *g, int n8, unsigned a);

// The SIMD fade only if it gives the same pixels as its formula in C, for some alpha values and random pixels.
static void fade_simd_init(void) {
    static uint16_t f[64] __attribute__((aligned(16))), g[64] __attribute__((aligned(16))),
        o[64] __attribute__((aligned(16)));
    uint32_t r = 12345;
    for (int i = 0; i < 64; i++) r = r * 1103515245u + 12345u, f[i] = (uint16_t)(r >> 8), g[i] = (uint16_t)(r >> 16);
    static const unsigned alphas[] = {0, 1, 7, 16, 31, 32};
    for (int k = 0; k < 6; k++) {
        unsigned a = alphas[k];
        dm_fade8_s3(o, f, g, 8, a);
        for (int i = 0; i < 64; i++) {
            int c[3], sh[3] = {0, 5, 11}, mk[3] = {31, 63, 31};
            for (int j = 0; j < 3; j++) {
                int cf = f[i] >> sh[j] & mk[j], cg = g[i] >> sh[j] & mk[j];
                c[j] = cf + (((cg - cf) * (int)a) >> 5);
            }
            if (o[i] != (uint16_t)(c[0] | c[1] << 5 | c[2] << 11)) {
                ESP_LOGW("board", "SIMD fade off: pixel %d, alpha %u: %04x, not %04x", i, a, o[i],
                         c[0] | c[1] << 5 | c[2] << 11);
                return;
            }
        }
    }
    dm_fade8 = dm_fade8_s3;
    ESP_LOGI("board", "SIMD fade on");
}

void dm_pace(void) { esp_rom_delay_us(DM_PACE_US); }

uint64_t dm_now_us(void) { return (uint64_t)esp_timer_get_time(); }

void board_backlight(uint8_t level) {
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, level);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

void board_init(uint8_t brightness) {
    esp_pm_config_t pm = {.max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, .min_freq_mhz = DM_PM_MIN_MHZ};
    ESP_ERROR_CHECK(esp_pm_configure(&pm));
    ledc_timer_config_t t = {.speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_8_BIT,
                             .timer_num = LEDC_TIMER_0, .freq_hz = DM_BACKLIGHT_HZ, .clk_cfg = LEDC_AUTO_CLK};
    ESP_ERROR_CHECK(ledc_timer_config(&t));
    ledc_channel_config_t c = {.gpio_num = PIN_BACKLIGHT, .speed_mode = LEDC_LOW_SPEED_MODE,
                               .channel = LEDC_CHANNEL_0, .timer_sel = LEDC_TIMER_0, .duty = 0};
    ESP_ERROR_CHECK(ledc_channel_config(&c));

    esp_lcd_rgb_panel_config_t cfg = {
        .data_width = 16,
        .num_fbs = FBS,
        .bounce_buffer_size_px = DM_BOUNCE_LINES * DM_WIDTH,
        .clk_src = LCD_CLK_SRC_DEFAULT,
        .disp_gpio_num = -1,
        .pclk_gpio_num = 42,
        .vsync_gpio_num = 41,
        .hsync_gpio_num = 39,
        .de_gpio_num = 40,
        // B0..B4, G0..G5, R0..R4
        .data_gpio_nums = {8, 3, 46, 9, 1, 5, 6, 7, 15, 16, 4, 45, 48, 47, 21, 14},
        .timings = {
            .pclk_hz = DM_PCLK_HZ,
            .h_res = DM_WIDTH,
            .v_res = DM_HEIGHT,
            .hsync_back_porch = 40,
            .hsync_front_porch = 20,
            .hsync_pulse_width = 4,
            .vsync_back_porch = 8,
            .vsync_front_porch = 8,
            .vsync_pulse_width = 4,
            .flags.pclk_active_neg = true,
        },
        .flags.fb_in_psram = true,
    };
    ESP_ERROR_CHECK(esp_lcd_new_rgb_panel(&cfg, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));

    lvgl_port_cfg_t port = ESP_LVGL_PORT_INIT_CONFIG();
    port.task_affinity = 1;  // core 0 has Bluetooth
    port.task_stack = 8192;
    ESP_ERROR_CHECK(lvgl_port_init(&port));
    fade_simd_init();
    touch_init(display_init());
    board_backlight(brightness);
}

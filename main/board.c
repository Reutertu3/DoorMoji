// Guition JC8048W550 (ESP32-S3-WROOM-1 N16R8): 5" 800 x 480 RGB565 panel, GT911 touch and backlight PWM.
// Pins and timings: Doc/5.0 inches IO pin distribution.xlsx and the vendor example. They are known to work.
#include "board.h"

#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_lvgl_port.h"
#include "proto.h"

// Calibration: the datasheet allows 25 MHz, but above ~18 MHz the PSRAM cannot feed the panel and the picture
// shifts. Lower it if the picture drifts sideways; raise it only together with a larger bounce buffer.
#define PCLK_HZ (18 * 1000 * 1000)
#define BOUNCE_LINES 10
// Calibration: PWM frequency of the backlight. Change it if the backlight whines or flickers on camera.
#define BACKLIGHT_HZ 5000
#define PIN_BACKLIGHT 2
// Calibration: the lowest CPU clock when the CPU has nothing to do. The CPU fills the bounce buffers in an
// interrupt; at 80 MHz it can be too slow and the picture drifts. Try 80 on the board for more power saving.
#define PM_MIN_MHZ 160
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
        io_cfg.scl_speed_hz = 400000;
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

void board_backlight(uint8_t level) {
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, level);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

void board_init(uint8_t brightness) {
    esp_pm_config_t pm = {.max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, .min_freq_mhz = PM_MIN_MHZ};
    ESP_ERROR_CHECK(esp_pm_configure(&pm));
    ledc_timer_config_t t = {.speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_8_BIT,
                             .timer_num = LEDC_TIMER_0, .freq_hz = BACKLIGHT_HZ, .clk_cfg = LEDC_AUTO_CLK};
    ESP_ERROR_CHECK(ledc_timer_config(&t));
    ledc_channel_config_t c = {.gpio_num = PIN_BACKLIGHT, .speed_mode = LEDC_LOW_SPEED_MODE,
                               .channel = LEDC_CHANNEL_0, .timer_sel = LEDC_TIMER_0, .duty = 0};
    ESP_ERROR_CHECK(ledc_channel_config(&c));

    esp_lcd_rgb_panel_config_t cfg = {
        .data_width = 16,
        .num_fbs = 2,
        .bounce_buffer_size_px = BOUNCE_LINES * DM_WIDTH,
        .clk_src = LCD_CLK_SRC_DEFAULT,
        .disp_gpio_num = -1,
        .pclk_gpio_num = 42,
        .vsync_gpio_num = 41,
        .hsync_gpio_num = 39,
        .de_gpio_num = 40,
        // B0..B4, G0..G5, R0..R4
        .data_gpio_nums = {8, 3, 46, 9, 1, 5, 6, 7, 15, 16, 4, 45, 48, 47, 21, 14},
        .timings = {
            .pclk_hz = PCLK_HZ,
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
    esp_lcd_panel_handle_t panel;
    ESP_ERROR_CHECK(esp_lcd_new_rgb_panel(&cfg, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));

    lvgl_port_cfg_t port = ESP_LVGL_PORT_INIT_CONFIG();
    port.task_affinity = 1;  // core 0 has Bluetooth
    port.task_stack = 8192;
    ESP_ERROR_CHECK(lvgl_port_init(&port));
    // The two frame buffers of the panel are the LVGL buffers: no tearing in animations.
    lvgl_port_display_cfg_t disp = {
        .panel_handle = panel,
        .buffer_size = DM_WIDTH * DM_HEIGHT,
        .double_buffer = true,
        .hres = DM_WIDTH,
        .vres = DM_HEIGHT,
        .color_format = LV_COLOR_FORMAT_RGB565,
        .flags = {.buff_spiram = true, .direct_mode = true},
    };
    lvgl_port_display_rgb_cfg_t rgb = {.flags = {.bb_mode = true, .avoid_tearing = true}};
    touch_init(lvgl_port_add_disp_rgb(&disp, &rgb));
    board_backlight(brightness);
}

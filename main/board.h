#pragma once
#include "calib.h"
#include <stdint.h>

void board_init(uint8_t brightness);  // panel, LVGL (esp_lvgl_port) and backlight
void board_backlight(uint8_t level);  // 0 off .. 255 full
void board_calibrate(const dm_calib *c);  // the colours of the panel (calib.h)

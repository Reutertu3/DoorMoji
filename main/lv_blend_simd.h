// The SIMD (PIE) hooks of esp_lvgl_port for LVGL (sdkconfig.defaults, CONFIG_LV_DRAW_SW_ASM_CUSTOM_INCLUDE). The header
// of esp_lvgl_port uses the type names of LVGL 9.1; LVGL 9.2 has the same structs without the "_".
#pragma once
#include "draw/sw/blend/lv_draw_sw_blend_private.h"
#define _lv_draw_sw_blend_fill_dsc_t lv_draw_sw_blend_fill_dsc_t
#define _lv_draw_sw_blend_image_dsc_t lv_draw_sw_blend_image_dsc_t
#include "esp_lvgl_port_lv_blend.h"

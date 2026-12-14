if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    include(${CMAKE_CURRENT_LIST_DIR}/web/embed.cmake)
    dm_embed_web_page(${CMAKE_CURRENT_BINARY_DIR}/web_page.c)
endif()

idf_component_register(
    SRCS main.c board.c ble.c proto.c content.c menu.c pin.c web.c net.c seq.c fade_s3.S player.c demo.c effect.c preset.c calib.c font_b612.c ${CMAKE_CURRENT_BINARY_DIR}/web_page.c
    INCLUDE_DIRS .
    PRIV_REQUIRES esp_driver_dma bt nvs_flash esp_lcd esp_driver_ledc esp_driver_i2c esp_pm esp_app_format esp_wifi esp_netif esp_event esp_http_server esp_partition esp_timer esp_rom
)

# The SIMD (PIE) fill and copy of esp_lvgl_port for the software renderer of LVGL (sdkconfig.defaults,
# CONFIG_LV_DRAW_SW_ASM_CUSTOM). esp_lvgl_port compiles them only for LVGL 9.1, but the hooks of LVGL 9.2 are the same.
# The hooks are in the LVGL library, so the linker must keep the functions (-u).
if(CONFIG_LV_DRAW_SW_ASM_CUSTOM)
    idf_component_get_property(port_dir espressif__esp_lvgl_port COMPONENT_DIR)
    file(GLOB simd ${port_dir}/src/lvgl9/simd/*_esp32s3.S ${port_dir}/src/lvgl9/simd/lv_macro_*.S)
    target_sources(${COMPONENT_LIB} PRIVATE ${simd})
    idf_component_get_property(lvgl_lib lvgl__lvgl COMPONENT_LIB)
    target_include_directories(${lvgl_lib} PRIVATE ${port_dir}/include ${CMAKE_CURRENT_LIST_DIR})
    foreach(f lv_color_blend_to_argb8888_esp lv_color_blend_to_rgb565_esp lv_color_blend_to_rgb888_esp
              lv_rgb565_blend_normal_to_rgb565_esp lv_rgb888_blend_normal_to_rgb888_esp)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u ${f}")
    endforeach()
endif()

if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    include(${CMAKE_CURRENT_LIST_DIR}/web/embed.cmake)
    dm_embed_web_page(${CMAKE_CURRENT_BINARY_DIR}/web_page.c)
endif()

idf_component_register(
    SRCS main.c board.c ble.c proto.c content.c menu.c pin.c web.c net.c seq.c player.c demo.c effect.c font_b612.c ${CMAKE_CURRENT_BINARY_DIR}/web_page.c
    INCLUDE_DIRS .
    PRIV_REQUIRES bt nvs_flash esp_lcd esp_driver_ledc esp_driver_i2c esp_pm esp_app_format esp_wifi esp_netif esp_event esp_http_server esp_partition esp_timer esp_rom
)

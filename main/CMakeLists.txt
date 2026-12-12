idf_component_register(
    SRCS main.c board.c ble.c proto.c content.c menu.c font_b612.c
    INCLUDE_DIRS .
    PRIV_REQUIRES bt nvs_flash esp_lcd esp_driver_ledc esp_driver_i2c esp_pm esp_app_format esp_partition esp_timer esp_rom
)

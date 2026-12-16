idf_component_register(
    SRCS "bsp_sticky.c"
    INCLUDE_DIRS "include"
    REQUIRES seeed_epaper esp_driver_gpio esp_driver_i2c esp_driver_spi esp_driver_sdspi
             esp_driver_ledc esp_timer fatfs sdmmc
)

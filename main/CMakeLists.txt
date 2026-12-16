idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES board ui vault totp ble esp_timer esp_app_format
)

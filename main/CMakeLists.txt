idf_component_register(
    SRCS "main.c" "console.c" "files.c" "app.c" "app_bluetooth.c" "owner.c" "app_macros.c" "app_generator.c" "clock_sync.c" "log_ring.c" "usb_lock.c"
    INCLUDE_DIRS "."
    REQUIRES board ui vault totp ble esp_timer esp_app_format esp_driver_uart nvs_flash mbedtls fatfs esp_wifi esp_netif
)

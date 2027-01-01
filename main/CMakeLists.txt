idf_component_register(
    SRCS "main.c" "console.c" "files.c" "app.c" "app_bluetooth.c" "owner.c" "app_macros.c" "app_generator.c" "clock_sync.c" "log_ring.c" "usb_lock.c" "crash_note.c" "phone_away.c"
    INCLUDE_DIRS "."
    REQUIRES board ui vault totp ble esp_timer esp_app_format esp_driver_uart nvs_flash mbedtls fatfs esp_wifi esp_netif
)
# crash_note.c notes where a crash happened before the normal handler runs.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler" "-u __wrap_esp_panic_handler")

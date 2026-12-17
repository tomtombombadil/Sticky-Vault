# NimBLE HID keyboard (pairing with a passkey, bonding) and keymaps.
idf_component_register(SRCS "keymap.c" "macro.c" "ble_keyboard.c" "ble_nearby.c" "ble_rpa.c"
                       INCLUDE_DIRS "include"
                       REQUIRES bt esp_hid mbedtls nvs_flash esp_timer board)

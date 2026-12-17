# LVGL user interface for the e-paper screen.
idf_component_register(
    SRCS "ui_theme.c" "ui_display.cpp" "ui_screens.c" "ui_vault_screens.c" "ui_bluetooth_screen.c" "ui_macro_screen.c" "ui_pair_screen.c" "ui_font_code_120.c"
    INCLUDE_DIRS "include"
    REQUIRES board lvgl gt911 esp_timer totp
)

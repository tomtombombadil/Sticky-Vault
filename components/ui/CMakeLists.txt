# LVGL user interface for the e-paper screen.
idf_component_register(
    SRCS "ui_theme.c"
    INCLUDE_DIRS "include"
    REQUIRES board lvgl
)

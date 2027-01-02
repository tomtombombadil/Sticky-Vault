// LVGL settings for the PC preview: the same look as the firmware's sdkconfig.
#ifndef LV_CONF_H
#define LV_CONF_H
#define LV_COLOR_DEPTH 8
#define LV_USE_STDLIB_MALLOC LV_STDLIB_CLIB
#define LV_USE_STDLIB_STRING LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF LV_STDLIB_CLIB
#define LV_USE_OS LV_OS_NONE
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_28 1
#define LV_FONT_MONTSERRAT_34 1
#define LV_FONT_MONTSERRAT_40 1
#define LV_FONT_MONTSERRAT_48 1
#define LV_FONT_DEFAULT &lv_font_montserrat_20
#define LV_USE_THEME_MONO 1
#define LV_USE_QRCODE 1
#define LV_USE_LOG 0
#endif

// Preview stand-in for the board header: only what the screens use.
#pragma once
#include <stdint.h>
#include "esp_err.h"
typedef void (*bsp_wipe_hook_t)(void);
typedef esp_err_t (*bsp_sleep_screen_t)(void);
static inline int bsp_register_wipe_hook(bsp_wipe_hook_t hook) { (void)hook; return 0; }
static inline int bsp_register_sleep_hook(bsp_wipe_hook_t hook) { (void)hook; return 0; }
static inline void bsp_set_sleep_screen(bsp_sleep_screen_t draw) { (void)draw; }
static inline esp_err_t bsp_buzzer_tone(uint32_t hz, uint32_t ms) { (void)hz; (void)ms; return 0; }

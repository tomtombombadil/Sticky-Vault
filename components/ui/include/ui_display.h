// Sticky Vault - LVGL on the e-paper screen and GT911 touch.
//
// How the screen is driven (Tom's e-paper lessons from the Classic Games port):
// - LVGL draws 8-bit grey into a full-screen buffer in PSRAM.
// - Each finished frame is turned into black and white for the panel: pure
//   black / white stay as they are, and an even patch of exactly UI_DARK_GREY
//   or UI_LIGHT_GREY becomes a fixed dot pattern. Any other grey (the soft
//   edges of letters) snaps to black or white, so text stays crisp.
// - One panel refresh per tap: nothing is sent while a finger is down, and a
//   refresh waits until the frame has settled, so a key's pressed look and the
//   tap's result go out together.
// - Fast partial refreshes, with a full refresh every 20 to clear ghosting
//   (and whenever ui_display_request_full_refresh() asks).
// - Touch is read every 10 ms on its own task, and a short tap is remembered
//   until LVGL reads it, so no tap is lost while the panel is busy.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    UI_PORTRAIT = 0,         // 480 x 800
    UI_LANDSCAPE,            // 800 x 480
    UI_PORTRAIT_FLIPPED,     // 480 x 800, turned 180
    UI_LANDSCAPE_FLIPPED,    // 800 x 480, turned 180
} ui_orientation_t;

// Start LVGL, the panel refresh task and the touch task. Needs bsp_init()
// and bsp_display_init() first. LVGL runs on its own task from here on:
// other tasks must hold ui_lock() while they touch LVGL objects.
esp_err_t ui_display_start(ui_orientation_t orientation);

// The next refresh is a full one (screen changes, unlock, clearing ghosts).
void ui_display_request_full_refresh(void);

// Stop reading touch (before the touch power is cut for sleep).
void ui_display_suspend_touch(void);

// esp_timer time (microseconds) of the last touch, 0 if none yet.
int64_t ui_display_last_touch_us(void);

void ui_lock(void);
void ui_unlock(void);

#ifdef __cplusplus
}
#endif

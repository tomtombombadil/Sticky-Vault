// Sticky Vault - LVGL on the e-paper screen and GT911 touch.
//
// How the screen is driven (Tom's e-paper lessons from the Classic Games port):
// - LVGL draws 8-bit grey into a full-screen buffer in PSRAM.
// - Each finished frame is turned into black and white for the panel: pure
//   black / white stay as they are, and an even patch of exactly UI_DARK_GREY
//   or UI_LIGHT_GREY becomes a fixed dot pattern. Any other grey (the soft
//   edges of letters) snaps to black or white, so text stays crisp.
// - Taps are queued the moment a finger lands and handed to LVGL as a press
//   + release at once, so keys act immediately and fast typing is never lost.
// - Only the changed area of a frame is converted, and refreshes wait until
//   the taps are handled and the frame has settled (25 ms), so quick changes
//   go out together in one refresh.
// - Fast partial refreshes, with a full refresh every 20 to clear ghosting
//   (and whenever ui_display_request_full_refresh() asks).
// - Touch is read every 10 ms on its own task, whatever the panel is doing.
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
// Right after showing a page (still under ui_lock()): draw it the quick way, as the PIN
// dots are. Slight traces of the page before may stay until the next one.
void ui_display_quick_page(void);

// Stop reading touch (before the touch power is cut for sleep).
void ui_display_suspend_touch(void);

// esp_timer time (microseconds) of the last touch, 0 if none yet.
int64_t ui_display_last_touch_us(void);

// For a key's handler: this tap came within a second of the one before, on the
// same spot. Keys that type do nothing then (Tom, 2027-01-01: no password typed
// twice, or into a chat, by accident).
bool ui_display_double_tap(void);

// The only place with a long press: above `below_y` on the page shown now, a tap counts when
// the finger lifts, or as a hold after half a second. 0 = nowhere (every new page starts so).
void ui_display_hold_above(int below_y);
bool ui_display_held(void);  // For a key's handler: this tap was a hold.

// Build a final screen (the lock screen before sleep) with `build` and show
// it at once with a full refresh. Nothing is drawn over it afterwards.
esp_err_t ui_display_show_final(void (*build)(void));

// After deep sleep, before the first page: `build` draws the screen that was up during
// the sleep. If it is exactly that (a checksum kept through the sleep), the first page
// comes with the quick redraw, a second sooner. Otherwise nothing changes.
void ui_display_after_sleep(void (*build)(void));
// Wait until the first page is on the panel (true), at most `ms`.
bool ui_display_wait_page(int ms);

void ui_lock(void);
void ui_unlock(void);

#ifdef __cplusplus
}
#endif

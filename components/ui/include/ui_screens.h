// Sticky Vault - screens.
// Call these with ui_lock() held (or from an LVGL event callback).
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Called when OK is tapped with enough digits. `pin` is zeroed as soon as
// the callback returns: copy what you need (and wipe your copy later).
typedef void (*ui_pin_submit_cb_t)(const char *pin, size_t length);

// The PIN keypad. `prompt` is the line above the PIN boxes, e.g.
// "Enter your PIN". 4 to 8 digits.
void ui_pin_screen_show(const char *prompt, ui_pin_submit_cb_t on_submit);

// Show a short message under the PIN boxes (e.g. "Wrong PIN").
void ui_pin_screen_set_note(const char *note);

// Zero the typed digits. Registered as a board wipe hook by ui_screens_init().
void ui_pin_wipe(void);

typedef void (*ui_button_cb_t)(void);

// A plain page: title bar, a paragraph, and one full-width button.
void ui_message_screen_show(const char *title, const char *body, const char *button,
                            ui_button_cb_t on_button);

// Register the screens' wipe hook with the board. Call once at start.
void ui_screens_init(void);

#ifdef __cplusplus
}
#endif

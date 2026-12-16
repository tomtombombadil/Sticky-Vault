// Sticky Vault - screens.
// Call these with ui_lock() held (or from an LVGL event callback).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "totp.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ui_button_cb_t)(void);

// Called when OK is tapped with enough digits. `pin` is zeroed as soon as
// the callback returns: copy what you need (and wipe your copy later).
typedef void (*ui_pin_submit_cb_t)(const char *pin, size_t length);

// The PIN keypad. `prompt` is the line above the PIN boxes, e.g.
// "Enter your PIN". 4 to 8 digits. Each key gives a short click.
void ui_pin_screen_show(const char *prompt, ui_pin_submit_cb_t on_submit);

// Show a short message under the PIN boxes (e.g. "Wrong PIN").
void ui_pin_screen_set_note(const char *note);

// Zero the typed digits. Registered as a board wipe hook by ui_screens_init().
void ui_pin_wipe(void);

// A plain page: title bar, a paragraph, and one full-width button.
void ui_message_screen_show(const char *title, const char *body, const char *button,
                            ui_button_cb_t on_button);

// The home page after unlocking: big tiles for each part of Sticky Vault.
typedef struct {
    ui_button_cb_t codes;      // 2FA Codes
    ui_button_cb_t passwords;  // Passwords
    ui_button_cb_t macros;     // Macro Pad
    ui_button_cb_t bluetooth;  // Bluetooth (computers)
    ui_button_cb_t lock;       // Lock
} ui_home_actions_t;

// `status` = one or two lines under the title bar, e.g. "Battery 82%".
void ui_home_screen_show(const char *status, const ui_home_actions_t *actions);

// The 2FA page: each entry's name, its code in big digits and a bar for the
// time left. Codes change when due; the bar moves in 5-second steps, so the
// screen refreshes only every 5 seconds.
typedef struct {
    const char *name;
    totp_params_t params;
} ui_totp_entry_t;

// Fills *now (UTC seconds) and returns true if the clock is set.
typedef bool (*ui_clock_cb_t)(int64_t *now);

void ui_totp_screen_show(const ui_totp_entry_t *entries, size_t count, ui_clock_cb_t clock,
                         ui_button_cb_t on_back);

// ---- Vault screens (ui_vault_screens.c) ----

// Called with the typed text when the keyboard's OK key is tapped. `text`
// is wiped as soon as the callback returns: copy what you need.
typedef void (*ui_text_submit_cb_t)(const char *text);

// A text box and an on-screen keyboard (letters, digits, symbols).
// `secret` = shown as dots, with a Show / Hide key. `on_cancel` NULL = no
// Back key.
void ui_text_entry_show(const char *title, const char *prompt, bool secret, ui_text_submit_cb_t on_submit,
                        ui_button_cb_t on_cancel);
void ui_text_entry_set_note(const char *note);

// A page with no keys while something slow runs.
void ui_busy_screen_show(const char *title, const char *body);

// A paged list of big rows (title + a smaller second line).
typedef void (*ui_list_item_cb_t)(size_t index, const char **title, const char **detail);
typedef void (*ui_list_select_cb_t)(size_t index);
// Opens on the page holding `show_index`.
void ui_list_screen_show(const char *title, size_t count, size_t show_index, ui_list_item_cb_t item,
                         ui_list_select_cb_t on_select, ui_button_cb_t on_back, const char *empty_text);

// One password entry: the password stays hidden until "Show Password".
typedef struct {
    const char *title;
    const char *username;
    const char *password;
    const char *url;
    const char *group;
} ui_entry_view_t;
void ui_entry_screen_show(const ui_entry_view_t *entry, ui_button_cb_t on_back);

// Register the wipe hook and the lock screen with the board. Call once.
void ui_screens_init(void);

// "Restarting..." with a full refresh, drawn before bsp_restart(). It
// replaces whatever was on screen; nothing is drawn over it afterwards.
esp_err_t ui_restart_screen_show(void);

#ifdef __cplusplus
}
#endif

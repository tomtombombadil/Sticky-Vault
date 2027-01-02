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

// The lock screen of a Sticky that is on: the keypad, with a padlock and the owner's
// details beside it. ui_pin_screen_set_note() works here too.
// on_start: the first digit was typed. The PIN stays on the screen after OK, until you show
// another page.
void ui_unlock_screen_show(ui_pin_submit_cb_t on_submit, ui_button_cb_t on_start);

// Show a short message under the PIN boxes (e.g. "Wrong PIN").
void ui_pin_screen_set_note(const char *note);

// Zero the typed digits. Registered as a board wipe hook by ui_screens_init().
void ui_pin_wipe(void);

// A plain page: title bar, a paragraph, and one full-width button.
void ui_message_screen_show(const char *title, const char *body, const char *button,
                            ui_button_cb_t on_button);

// The same with a second, outlined button to the left of the black one.
void ui_message_screen_show2(const char *title, const char *body, const char *button, ui_button_cb_t on_button,
                             const char *other, ui_button_cb_t on_other);

// The home page after unlocking: big tiles for each part of Sticky Vault.
typedef struct {
    ui_button_cb_t codes;      // 2FA Codes
    ui_button_cb_t passwords;  // Passwords
    ui_button_cb_t macros;     // Macro Pad
    ui_button_cb_t bluetooth;  // Connections (Bluetooth)
    ui_button_cb_t generator;  // New Password
    ui_button_cb_t lock;       // Lock
    ui_button_cb_t dev_mode;   // Dev Mode
    ui_button_cb_t auto_lock;  // Lock Settings
} ui_home_actions_t;

// `status` = one or two lines under the title bar, e.g. "Battery 82%".
// `dev_mode` = it is on (its key turns black).
void ui_home_screen_show(const char *status, bool dev_mode, const ui_home_actions_t *actions);

// The 2FA page: each entry's name, its code in big digits and a bar for the
// time left. Codes change when due; the bar moves in 5-second steps, so the
// screen refreshes only every 5 seconds.
typedef struct {
    const char *name;     // the site, big
    totp_params_t params;
    const char *who;      // small: which account, when a site is there twice (or NULL)
    bool favorite;
    size_t waiting;       // 1 + its vault_code() index; 0 = it is in the KeePass file
} ui_totp_entry_t;

// Fills *now (UTC seconds) and returns true if the clock is set.
typedef bool (*ui_clock_cb_t)(int64_t *now);
typedef void (*ui_index_cb_t)(size_t index);

typedef struct {
    ui_clock_cb_t clock;
    ui_index_cb_t on_type;     // a tap on a code
    ui_index_cb_t on_options;  // a long press, or Options and then a tap
    ui_button_cb_t on_add, on_back;
} ui_totp_actions_t;

// 2FA codes (Tom, 2027-01-01): no title bar; the device typed to (ui_set_target_key) in the
// top left corner of every page, then 11 codes; one time bar; the keys at the bottom. Entries
// are shown in the order given; `start`: first the page with this one.
void ui_totp_screen_show(const ui_totp_entry_t *entries, size_t count, size_t start, const ui_totp_actions_t *actions);
size_t ui_totp_screen_at(void);  // the first entry on the page shown last
// A short line under the device's name, e.g. "Typed" ("" clears it).
void ui_totp_screen_set_note(const char *note);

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
void ui_text_entry_set_text(const char *text);  // to start from, right after showing it

// A page with no keys while something slow runs.
void ui_busy_screen_show(const char *title, const char *body);

// Passwords (Tom, 2027-01-01): no title bar, 3 rows of 2 in big type, favorites with a star first.
// A tap opens one; a long press, or Favorite and then a tap, makes it a favorite or not.
typedef struct {
    size_t count;
    void (*item)(size_t at, const char **title, const char **user, bool *favorite);
    ui_index_cb_t on_open, on_favorite;
    ui_button_cb_t on_back;
} ui_passwords_t;
void ui_passwords_screen_show(const ui_passwords_t *list, size_t start);  // the page with `start`
void ui_passwords_screen_set_note(const char *note);

// One password entry: the password stays hidden until "Show Password".
typedef struct {
    const char *title;
    const char *username;
    const char *password;
    const char *url;
    const char *group;
} ui_entry_view_t;
// The Type keys send the entry to the paired computer (the app does the
// typing; NULL hides a key). on_back is the black Back key.
typedef struct {
    ui_button_cb_t type_login;     // user name, Tab, password, Enter
    ui_button_cb_t type_username;
    ui_button_cb_t type_password;
    ui_button_cb_t show_qr;        // the Emergency QR page (NULL hides it)
    ui_button_cb_t on_back;
} ui_entry_actions_t;
void ui_entry_screen_show(const ui_entry_view_t *entry, const ui_entry_actions_t *actions);
// A short line in the title bar, e.g. "Typed" ("" clears it).
void ui_entry_screen_set_note(const char *note);

// ---- Emergency QR (ui_vault_screens.c) ----
// A big QR code of `payload` (a password, or a Wi-Fi join string) with
// `title` and `caption` beside it. The page closes by itself after
// UI_QR_SECONDS (calls on_close), or on its Close key. Only the QR's pixels
// are kept, zeroed when the page goes; wipe your own copy of `payload`.
// Returns false (nothing shown) when the payload doesn't fit a QR code.
#define UI_QR_SECONDS 15
bool ui_qr_screen_show(const char *title, const char *caption, const char *payload, ui_button_cb_t on_close);

// ---- A menu: up to 12 choices as big keys (ui_vault_screens.c) ----

// `labels` are copied; the one at `selected` is black (SIZE_MAX: none). Up to
// four are full-width keys. A tap calls
// on_pick(index), Back calls on_back.
void ui_choice_screen_show(const char *title, const char *const *labels, size_t count, size_t selected,
                           ui_index_cb_t on_pick, ui_button_cb_t on_back);

// ---- New password generator (ui_vault_screens.c) ----

typedef struct {
    ui_button_cb_t regenerate;   // New One
    ui_button_cb_t choose_length;  // Length N: opens the menu
    ui_button_cb_t type;         // Type It
    ui_button_cb_t on_back;      // Home
} ui_generator_actions_t;
// `password` is copied into the page (and wiped from it when it changes or
// the page goes); wipe your own copy.
void ui_generator_screen_show(const char *password, const char *length_label, const ui_generator_actions_t *actions);
void ui_generator_screen_update(const char *password, const char *length_label);
void ui_generator_screen_set_note(const char *note);

// ---- Macro Pad (ui_macro_screen.c) ----

// A grid of keys labelled `labels` (kept by the caller while shown); a tap
// calls on_press(index). `note` (may be NULL) shows in the title bar first,
// e.g. "Default macros".
void ui_macro_screen_show(const char *const *labels, size_t count, ui_index_cb_t on_press, ui_button_cb_t on_back,
                          const char *note);
void ui_macro_screen_set_note(const char *note);

// ---- Pairing pages (ui_pair_screen.c) ----
// Each step of a pairing is its own page with fixed keys; `poll` runs twice
// a second while the page is up and may switch to another page.
typedef void (*ui_poll_cb_t)(void);

// A big heading, a paragraph, and one black key at the bottom right (or a
// second, outlined, at the bottom left when key2 is not NULL).
void ui_pair_wait_show(const char *title, const char *heading, const char *body, const char *key,
                       ui_button_cb_t on_key, const char *key2, ui_button_cb_t on_key2, ui_poll_cb_t poll);
// The pairing code page: the 6 digits the computer shows, typed on the PIN
// page's keypad. on_submit gets the code once OK is tapped with all 6.
typedef void (*ui_code_submit_cb_t)(uint32_t code);
void ui_pair_pin_show(const char *title, const char *prompt, ui_code_submit_cb_t on_submit,
                      ui_button_cb_t on_cancel, ui_poll_cb_t poll);
// Changes the waiting page's heading / paragraph (NULL = keep; only redrawn if different).
void ui_pair_wait_set(const char *heading, const char *body);

// ---- Connections page (ui_bluetooth_screen.c) ----
// A status line, up to UI_BT_MAX_HOSTS saved devices (a tap on one makes it the
// keyboard's, shown black; Edit beside it renames or forgets it), three keys
// and Home along the bottom.

#define UI_BT_MAX_HOSTS 8
#define UI_BT_KEYS      3

// What the page shows. Strings must stay valid until the next view call.
typedef struct {
    const char *status;   // a sentence or two
    size_t host_count;
    const char *host[UI_BT_MAX_HOSTS];  // the names
    int chosen;                         // the one typed to, -1 = none
    const char *chosen_state;           // a few words under its name
    const char *key[UI_BT_KEYS];        // the keys' labels
} ui_bluetooth_view_t;

typedef struct {
    const char *title;                       // "Connections"
    void (*view)(ui_bluetooth_view_t *out);  // polled twice a second
    ui_button_cb_t key[UI_BT_KEYS];
    ui_index_cb_t choose;                    // type to device i (a tap on its name)
    ui_index_cb_t edit;                      // rename or forget device i
    ui_button_cb_t on_back;                  // home (ui_set_home) shows the house, else "Back"
} ui_bluetooth_actions_t;

void ui_bluetooth_screen_show(const ui_bluetooth_actions_t *actions);

// The device typed to, as a key at the left of the title bar of every page that
// types (landscape): `name` is asked when such a page is built, a tap calls `on_tap`.
void ui_set_target_key(const char *(*name)(void), ui_button_cb_t on_tap);

// What goes to the home page: a key that calls it shows the house.
void ui_set_home(ui_button_cb_t home);
bool ui_is_home(ui_button_cb_t cb);

// The owner's name and contact for the lock screen ("Property of <name>.
// Please contact if found: <contact>"); an empty one leaves its line out.
// Copied (up to 63 characters each).
void ui_set_owner(const char *name, const char *contact);

// Says "Dev Mode is on" on the lock screen, from the next one shown.
void ui_set_dev_mode(bool on);
// Once at the start, when the owner's details and Dev Mode are known: after deep sleep the
// first page then comes with the quick redraw (ui_display_after_sleep).
void ui_after_sleep(void);

// The side buttons: step < (-1) or > (+1) on a paged screen, as if that key
// was tapped. Returns false if the screen has no page keys.
bool ui_page_step(int step);

// Register the wipe hook and the lock screen with the board. Call once.
void ui_screens_init(void);

// "Restarting..." with a full refresh, drawn before bsp_restart(). It
// replaces whatever was on screen; nothing is drawn over it afterwards.
esp_err_t ui_restart_screen_show(void);

#ifdef __cplusplus
}
#endif

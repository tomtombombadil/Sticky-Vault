// Sticky Vault - the Connections page and typing (app_bluetooth.c).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "ui_screens.h"

// The Connections page; on_back leaves it (an open pairing window closes).
void app_bluetooth_show(ui_button_cb_t on_back);

// A saved device's name ("Device N" without one); addr as in ble_keyboard_hosts().
void app_device_name(const uint8_t addr[6], char *out, size_t len);

// A page that types is about to be shown; `show` shows it again, after a look at
// Connections (a tap on the device's name in its title bar).
void app_typing_page(ui_button_cb_t show);
// What to tell the user after ble_keyboard_send() and the like.
const char *app_type_note(esp_err_t err);

// The New Password page (app_generator.c).
void app_generator_show(ui_button_cb_t on_back);

// The Macro Pad page (app_macros.c).
void app_macros_show(ui_button_cb_t on_back);

// The note when a typing key ignored a double tap (ui_display_double_tap).
#define APP_DOUBLE_TAP "Double tap ignored"

// Types a, b, c, d one after the other (any may be NULL) on the paired
// computer, e.g. user name, "\t", password, "\n". Returns a short note for
// the title bar ("Typed", "No computer connected"...).
const char *app_type(const char *a, const char *b, const char *c, const char *d);
// The same for an entry's keys, followed by what the typing settings say (Tab /
// Enter / nothing). A login is the one and then the other.
const char *app_type_username(const char *username);
const char *app_type_password(const char *password);
const char *app_type_code(const char *code);
const char *app_type_only(const char *text);  // no key after it, whatever is set
const char *app_type_login(const char *username, const char *password);
// Shows how a typing job ended on the typing screen (ble_keyboard_on_done).
void app_type_done(const char *note);

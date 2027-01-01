// Sticky Vault - the Bluetooth page and typing (app_bluetooth.c).
#pragma once

#include "ui_screens.h"

// The Bluetooth page; on_back leaves it (an open pairing window closes).
void app_bluetooth_show(ui_button_cb_t on_back);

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
const char *app_type_login(const char *username, const char *password);
// Shows how a typing job ended on the typing screen (ble_keyboard_on_done).
void app_type_done(const char *note);

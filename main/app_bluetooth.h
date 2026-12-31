// Sticky Vault - the Bluetooth page and typing (app_bluetooth.c).
#pragma once

#include "ui_screens.h"

// The Bluetooth page; on_back leaves it (an open pairing window closes).
void app_bluetooth_show(ui_button_cb_t on_back);

// The New Password page (app_generator.c).
void app_generator_show(ui_button_cb_t on_back);

// The Macro Pad page (app_macros.c).
void app_macros_show(ui_button_cb_t on_back);

// Types a, b, c, d one after the other (any may be NULL) on the paired
// computer, e.g. user name, "\t", password, "\n". Returns a short note for
// the title bar ("Typed", "No computer connected"...).
const char *app_type(const char *a, const char *b, const char *c, const char *d);
// Shows how a typing job ended on the typing screen (ble_keyboard_on_done).
void app_type_done(const char *note);

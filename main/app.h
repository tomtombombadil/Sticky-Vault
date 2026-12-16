// Sticky Vault - the app's pages (unlock, home, 2FA codes, passwords).
#pragma once

#include <stdbool.h>
#include <stdint.h>

// Shows the first page (call with ui_lock() held).
void app_start(void);

// Board wipe hook: frees the 2FA secrets and anything typed.
void app_wipe(void);

// UTC now from the RTC; false if the clock was never set.
bool app_clock_now(int64_t *now);

// True while the vault is being opened (the file must not change then).
// Call with ui_lock() held.
bool app_busy(void);

// The vault file was replaced or deleted over USB: lock, wipe the codes and
// go back to the unlock page. Call with ui_lock() held.
void app_vault_file_changed(void);

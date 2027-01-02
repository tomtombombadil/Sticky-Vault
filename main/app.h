// Sticky Vault - the app's pages (unlock, home, 2FA codes, passwords).
#pragma once

#include "vault.h"
#include <stdbool.h>
#include <stdint.h>

// Shows the first page (call with ui_lock() held).
void app_start(void);

// Board wipe hook: frees the 2FA secrets and anything typed.
void app_wipe(void);

// Locks now and stays on: everything decrypted is wiped and the keypad is up again.
// While the vault is being opened: right after that. Call with ui_lock() held.
void app_lock(void);

// The Auto-Lock setting (on USB power): this long without a tap, 0 = never.
int64_t app_auto_lock_us(void);

// Once a second from the main loop: true = the phone has left, lock (phone_away.h).
bool app_phone_left(void);

// UTC now from the RTC; false if the clock was never set.
bool app_clock_now(int64_t *now);

// True while the vault is being opened (the file must not change then).
// Call with ui_lock() held.
bool app_busy(void);

// The vault file was replaced or deleted over USB: lock, wipe the codes and
// go back to the unlock page. Call with ui_lock() held.
void app_vault_file_changed(void);
// For vault_on_key_ask(): shows a page with Cancel and waits for a security key held to the phone.
size_t app_key_ask(const uint8_t *msg, size_t len, bool add, uint8_t *answer, size_t max);
// For vault_on_phone_ask(): asks the phone over Bluetooth.
vault_phone_result_t app_phone_ask(const vault_phone_question_t *q, size_t n, bool make, uint32_t ms, size_t *which,
                                   uint8_t answer[16]);
// A restart is needed, which wipes an old key for good; the page already says so.
bool app_restart_wanted(void);

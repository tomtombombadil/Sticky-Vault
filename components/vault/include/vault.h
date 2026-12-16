// Sticky Vault - the password vault (Tom, 2026-12-16: a KeePass file + PIN
// quick unlock).
//
// The vault is a KeePass KDBX 4 file on the microSD card, in the card's
// VAULT_DIR folder (Tom: every Sticky Vault file lives there, never in the
// card's root): VAULT_FILE, or else the first *.kdbx in that folder. It is
// kept and edited in KeePassXC on a
// computer. The master password is typed on the Sticky once; then the
// stretched key is stored on the Sticky (internal flash, NVS) encrypted with
// a key made from the PIN and a random device key, so later unlocks take
// only the PIN. VAULT_PIN_TRIES wrong PINs in a row erase that record and the
// master password is needed again.
//
// Decrypted data lives only in RAM (PSRAM) while unlocked. vault_lock() is a
// board wipe hook, so sleep, power off and auto-lock always clear it.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "kdbx.h"
#include "kp_db.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VAULT_DIR  "vault"       // On the SD card: every Sticky Vault file goes here.
#define VAULT_FILE "vault.kdbx"
#define VAULT_PIN_TRIES 5

typedef enum {
    VAULT_NO_CARD,        // No microSD card.
    VAULT_NO_FILE,        // Card, but no .kdbx file on it.
    VAULT_NEEDS_PASSWORD, // File found, no PIN set up yet (or it was erased).
    VAULT_HAS_PIN,        // PIN quick unlock is set up.
} vault_state_t;

typedef enum {
    VAULT_PIN_OK,
    VAULT_PIN_WRONG,      // *tries_left more tries.
    VAULT_PIN_ERASED,     // Out of tries: the master password is needed.
    VAULT_PIN_FILE_ERROR, // PIN right, but the file couldn't be opened (see status).
} vault_pin_result_t;

// Once at start (after bsp_init): NVS, the wipe hook.
esp_err_t vault_init(void);

vault_state_t vault_probe(void);

// Card in and mounted (mounts it if needed). For the USB file manager.
bool vault_card_ready(void);

// A small plain file from the vault folder (e.g. "macros.txt"), whole, with
// a 0 at the end; NULL if missing or over `max` bytes. free() it.
char *vault_read_text(const char *name, size_t max);

// Opens the file with the master password (slow: the file's key derivation
// runs). On success the vault is unlocked and vault_set_pin() may follow.
kdbx_status_t vault_unlock_password(const char *password);

// Stores PIN quick unlock for the master password just used. Only right
// after vault_unlock_password() succeeded.
esp_err_t vault_set_pin(const char *pin);

// Unlocks with the PIN. *status = why the file failed (VAULT_PIN_FILE_ERROR).
vault_pin_result_t vault_unlock_pin(const char *pin, int *tries_left, kdbx_status_t *status);

// Erases the PIN record: the next unlock needs the master password.
void vault_forget_pin(void);

// How long the last unlock's key derivation took, in ms; 0 if it was
// skipped (the file's settings unchanged since the PIN was set).
uint32_t vault_last_kdf_ms(void);

// The last time the key derivation ran (kept across restarts), in ms; 0 if
// never. Shown on the home page so the KeePass rounds can be tuned.
uint32_t vault_full_unlock_ms(void);

void vault_lock(void);  // Zeroes and frees everything that was decrypted.
bool vault_is_unlocked(void);

// Valid while unlocked. Entries are in file order.
size_t vault_entry_count(void);
const kp_entry_t *vault_entry(size_t index);
const char *vault_name(void);

#ifdef __cplusplus
}
#endif

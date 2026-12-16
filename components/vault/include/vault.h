// Sticky Vault - the password vault.
// Planned interface; implementation comes in a later step.
//
// The vault file lives on the microSD card (KeePass .kdbx 4, or an AES-256-GCM
// JSON file). It is only decrypted after the PIN is entered, only into PSRAM,
// and vault_lock() zeroes every decrypted byte. vault_lock() is registered as
// a board wipe hook, so sleep, power off and auto-lock always clear it.
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *title;
    const char *username;
    const char *password;
    const char *url;
    bool has_totp;
} vault_entry_t;

esp_err_t vault_unlock(const char *path, const char *pin_or_password);
void vault_lock(void);  // Zeroes and frees everything that was decrypted.
bool vault_is_unlocked(void);
size_t vault_entry_count(void);
esp_err_t vault_entry(size_t index, vault_entry_t *out);

#ifdef __cplusplus
}
#endif

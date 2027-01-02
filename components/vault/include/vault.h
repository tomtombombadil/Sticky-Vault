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
    // Phone Key: the PIN was not checked and no try counted.
    VAULT_PIN_NO_PHONE,   // No answer from the phone.
    VAULT_PIN_PHONE_NEW,  // The phone lost its key (the app was installed again).
    VAULT_PIN_PHONE_APP,  // The app on the phone is too old.
    VAULT_PIN_NO_KEY,     // No security key answered (nor a phone, if one is a key too).
    VAULT_PIN_KEY_WRONG,  // Something answered, but not a key that was added.
    VAULT_PIN_FAILED,     // vault_phone_*, vault_key_add: not done, nothing changed.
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

// The owner starts typing the PIN: reads the file and asks the phone (Phone Key) in the
// background, so that both are there when the PIN is. Returns at once.
void vault_prepare(void);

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

// ---- Phone Key: a phone (or tablet) with the app is half of the key (pin_record.h) ----
// Any one of up to VAULT_PHONES_MAX opens it, together with the PIN. The master password
// always works without. After adding one or turning it off, restart: the start wipes the
// old record, which would open with the PIN alone.

#define VAULT_PHONES_MAX 4

typedef enum { VAULT_PHONE_OK, VAULT_PHONE_ABSENT, VAULT_PHONE_NO_KEY, VAULT_PHONE_OLD_APP } vault_phone_result_t;
typedef struct {
    uint8_t id[7];  // whom to ask: ble_keyboard_apps()
    uint8_t question[16];
} vault_phone_question_t;
// Asks all of them at once; the first answer counts (*which). make: the phone may make
// its key now. Blocks until answered, `ms` at most.
typedef vault_phone_result_t (*vault_phone_ask_t)(const vault_phone_question_t *q, size_t n, bool make, uint32_t ms,
                                                  size_t *which, uint8_t answer[16]);
void vault_on_phone_ask(vault_phone_ask_t ask);

int vault_phones(uint8_t id[VAULT_PHONES_MAX][7]);  // How many are a key (id may be NULL).
// Both need the PIN and, when it is on already, a phone that is a key.
vault_pin_result_t vault_phone_add(const char *pin, const uint8_t id[7], int *tries_left);
vault_pin_result_t vault_phone_off(const char *pin, int *tries_left);

// Security keys (YubiKey...), held to any phone that runs the app: the other way to the same
// half. Asked for only once the PIN is typed, and when no phone answered that is a key.
// Passes `msg` (key_msg.h) on and waits; returns the answer's length, 0 = none. `add`: to add a key.
typedef size_t (*vault_key_ask_t)(const uint8_t *msg, size_t len, bool add, uint8_t *answer, size_t max);
void vault_on_key_ask(vault_key_ask_t ask);
#define VAULT_KEYS_MAX 4
int vault_keys(void);  // How many were added.
// As vault_phone_add(): restart after it. vault_phone_off() drops phones and keys.
vault_pin_result_t vault_key_add(const char *pin, int *tries_left);

// Opened with the master password, but the PIN and phones stay as they are.
void vault_keep_pin(void);
// True once after it went off by itself (wrong PINs, a changed master password).
bool vault_phone_went_off(void);

void vault_lock(void);  // Zeroes and frees everything that was decrypted.
bool vault_is_unlocked(void);

// Valid while unlocked. Entries are in file order.
size_t vault_entry_count(void);
const kp_entry_t *vault_entry(size_t index);
const char *vault_name(void);

// ---- Scanned 2FA codes that are not in the KeePass file yet (code_box.h) ----
// otpauth://totp/ texts, encrypted in VAULT_CODES beside the KeePass file. One that
// turns up in the KeePass file is deleted here at the next unlock.

#define VAULT_CODES "codes.bin"
#define VAULT_CODE_TEXT_MAX 512

size_t vault_code_count(void);
const char *vault_code(size_t index);  // Until the next add, remove or lock.
// ESP_ERR_NOT_SUPPORTED: not a code the Sticky can show. ESP_ERR_INVALID_STATE: locked, or
// the file on the card belongs to another master password. ESP_ERR_NOT_ALLOWED: already here.
esp_err_t vault_code_add(const char *otpauth);
esp_err_t vault_code_remove(size_t index);
// The owner's own names for codes, in the same encrypted file. id: made from the code's
// secret, so a name stays when the code moves to KeePass. NULL: none. "" takes one away.
#define VAULT_NAME_ID 8
const char *vault_own_name(const uint8_t id[VAULT_NAME_ID]);  // Until the next change or lock.
esp_err_t vault_own_name_set(const uint8_t id[VAULT_NAME_ID], const char *name);
// The card has codes that another master password locked; discard deletes them for good.
bool vault_codes_foreign(void);
esp_err_t vault_codes_discard(void);

#ifdef __cplusplus
}
#endif

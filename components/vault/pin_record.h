// The PIN record: the vault's keys, encrypted with the PIN and, if the owner wants,
// a phone. No hardware calls: tools/host_tests/test_pin_record.c runs it on a PC.
//
// Version 1, PIN only:    key = HMAC(device key, PBKDF2(PIN)).
// Version 3, PIN + phone: key = HMAC(device key, PBKDF2(PIN) + half). `half` is
// random and kept nowhere in the clear: each phone's slot holds it encrypted with that
// phone's answer to a question. The answer is an HMAC made inside the phone with a key
// that never leaves it. So a copy of the Sticky's memory has nothing to try PINs on.
// Version 4, also security keys (YubiKey...): the same half, in one more kind of slot. A
// key's answer is its FIDO2 hmac-secret for that slot's salt. Any phone or key will do. What
// passes the answer on (phone app, PC program) sees it, so each answer opens the slot once:
// one touch answers two salts, and key_slot_next() moves the slot on to the second.
// (Version 2 is the draft with the chip's own key, never released.)
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PIN_SECRET   96  // composite key, KDF fingerprint, transformed key
#define PIN_PHONES   4
#define PHONE_ID     7   // Bluetooth identity address: its type, then 6 bytes
#define PHONE_ASK    16
#define PHONE_ANSWER 16
#define PHONE_HALF   32
#define PIN_KEYS     4
#define KEY_CRED_MAX 192  // the key's name for its entry: 48 to 96 bytes on those tried
#define KEY_SALT     32
#define KEY_ANSWER   32

typedef struct {
    uint8_t used;
    uint8_t id[PHONE_ID];  // only says whom to ask; the answer is what counts
    uint8_t question[PHONE_ASK];
    uint8_t iv[12];
    uint8_t half[PHONE_HALF];
    uint8_t tag[16];
} phone_slot_t;

typedef struct {
    uint8_t used;
    uint8_t cred_len;
    uint8_t cred[KEY_CRED_MAX];  // not secret; zero after cred_len
    uint8_t salt[KEY_SALT];
    uint8_t iv[12];
    uint8_t half[PHONE_HALF];
    uint8_t tag[16];
} key_slot_t;

typedef struct {
    uint8_t version;
    uint8_t salt[16];
    uint8_t iv[12];
    uint8_t secret[PIN_SECRET];
    uint8_t tag[16];
    phone_slot_t phone[PIN_PHONES];  // versions 3 and 4
    key_slot_t key[PIN_KEYS];        // version 4 only
} pin_record_t;

#define PIN_ONLY      1
#define PIN_AND_PHONE 3
#define PIN_AND_KEY   4
#define PIN_ONLY_SIZE  offsetof(pin_record_t, phone)
#define PIN_PHONE_SIZE offsetof(pin_record_t, key)

typedef void (*fill_random_t)(void *buf, size_t n);

size_t pin_record_size(const pin_record_t *r);
bool pin_record_split(const pin_record_t *r);  // needs a half: a phone or a key besides the PIN
bool pin_record_valid(const pin_record_t *r, size_t len);

// Encrypts `secret` with a new salt. half NULL: PIN only, phones and keys are dropped. Else
// version 4 if a key slot is used, 3 if not (so an older Sticky Vault can still read it).
bool pin_record_seal(pin_record_t *r, const uint8_t device[32], const char *pin, const uint8_t *half,
                     const uint8_t secret[PIN_SECRET], fill_random_t fill);
// False = wrong PIN (or wrong half); `secret` is zero then.
bool pin_record_open(const pin_record_t *r, const uint8_t device[32], const char *pin, const uint8_t *half,
                     uint8_t secret[PIN_SECRET]);

// A phone's slot; id and question are filled in by the caller before.
bool phone_slot_seal(phone_slot_t *s, const uint8_t answer[PHONE_ANSWER], const uint8_t half[PHONE_HALF],
                     fill_random_t fill);
bool phone_slot_open(const phone_slot_t *s, const uint8_t answer[PHONE_ANSWER], uint8_t half[PHONE_HALF]);

// A security key's slot. False also if cred is empty or too long.
bool key_slot_seal(key_slot_t *s, const uint8_t *cred, size_t cred_len, const uint8_t salt[KEY_SALT],
                   const uint8_t answer[KEY_ANSWER], const uint8_t half[PHONE_HALF], fill_random_t fill);
bool key_slot_open(const key_slot_t *s, const uint8_t answer[KEY_ANSWER], uint8_t half[PHONE_HALF]);
// After an unlock: from now on only the answer to `salt` opens it. On failure s is unchanged.
bool key_slot_next(key_slot_t *s, const uint8_t salt[KEY_SALT], const uint8_t answer[KEY_ANSWER],
                   const uint8_t half[PHONE_HALF], fill_random_t fill);

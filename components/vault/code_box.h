// Scanned 2FA codes that are not in the KeePass file yet: an encrypted file beside it.
// No hardware calls: tools/host_tests/test_code_box.c runs it on a PC.
//
// The key comes from the vault's stretched key (after Argon2), never from the password's
// plain hash: that would let a thief with the card try passwords without the slow step.
// The file keeps the stretching settings it was made with (they are not secret), so that the
// master password alone still opens it after the KeePass file has changed.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kdbx.h"

#define CODE_BOX_KEY     32
#define CODE_BOX_HEADER  92            // bytes before the encrypted part
#define CODE_BOX_MAX     (32u * 1024)  // plain text: otpauth:// lines and names

// The text is lines, each ended by a 0: a scanned code (otpauth://...), or the owner's own
// name for a code, in KeePass or not ("name:<id as 16 hex digits>:<name>").
#define CODE_BOX_ID 8
bool code_box_is_name(const char *line);
const char *code_box_name(const char *text, size_t len, const uint8_t id[CODE_BOX_ID]);  // NULL: none
// The text with this name set ("" takes it away) goes to out. Returns its length, SIZE_MAX if
// it doesn't fit in cap.
size_t code_box_set_name(char *out, size_t cap, const char *text, size_t len, const uint8_t id[CODE_BOX_ID],
                         const char *name);

typedef void (*code_box_random_t)(void *buf, size_t n);

// The box's key from the vault's transformed key. That one needn't stay in memory.
bool code_box_key(const uint8_t transformed[32], uint8_t key[CODE_BOX_KEY]);

// out: CODE_BOX_HEADER + n bytes. kdf: the settings `key` was stretched with.
bool code_box_seal(uint8_t *out, const kdbx_header_t *kdf, const uint8_t key[CODE_BOX_KEY], const char *text, size_t n,
                   code_box_random_t fill);

// The stretching settings of a box, for kdbx_transform_key(). False: not a box, or
// settings the Sticky can't run.
bool code_box_kdf(const uint8_t *box, size_t len, kdbx_header_t *kdf);
bool code_box_same_kdf(const kdbx_header_t *a, const kdbx_header_t *b);

// text: len - CODE_BOX_HEADER + 1 bytes (a 0 is added). False: wrong key or damaged;
// text is wiped then.
bool code_box_open(const uint8_t *box, size_t len, const uint8_t key[CODE_BOX_KEY], char *text);

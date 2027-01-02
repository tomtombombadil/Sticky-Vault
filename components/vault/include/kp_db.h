// Sticky Vault - the entries of a decrypted KeePass database (its XML).
// Plain C, host-tested. Every string points into the XML buffer, which the
// db owns and wipes in kp_db_free().
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "kdbx.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *title;
    const char *username;
    const char *password;
    const char *url;
    const char *group;        // Name of the group it is in.
    const char *uuid;         // KeePass's own random ID of the entry, base64 ("" if none).
    const char *otp;          // KeePassXC "otp" (otpauth:// URI), or NULL.
    const char *totp_seed;    // Older "TOTP Seed" / "TOTP Settings", or NULL.
    const char *totp_settings;
    const char *timeotp_secret;     // KeePass 2.47+ "TimeOtp-Secret...", or NULL (kp_totp.h).
    enum { KP_BASE32, KP_UTF8, KP_HEX, KP_BASE64 } timeotp_kind;
    const char *timeotp_length, *timeotp_period, *timeotp_algorithm;
} kp_entry_t;

typedef struct {
    char *xml;                // Owned; every string below points into it.
    size_t xml_len;
    const char *name;         // Database name ("" if none).
    kp_entry_t *entries;      // Recycle bin and history left out.
    size_t count;
} kp_db_t;

// Takes ownership of payload->xml (payload is wiped either way), decodes the
// protected values with the inner ChaCha20 stream and collects the entries.
kdbx_status_t kp_db_parse(kdbx_payload_t *payload, kp_db_t *db);

void kp_db_free(kp_db_t *db);

#ifdef __cplusplus
}
#endif

// Sticky Vault - TOTP authenticator codes (RFC 6238 / RFC 4226).
// Plain C on mbedTLS, no ESP hardware: host-tested in tools/host_tests.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TOTP_SHA1 = 0,
    TOTP_SHA256,
    TOTP_SHA512,
} totp_algorithm_t;

typedef struct {
    const uint8_t *secret;   // Raw key (base32-decoded), in RAM only while unlocked.
    size_t secret_len;
    totp_algorithm_t algorithm;
    uint8_t digits;          // 6, 7 or 8.
    uint16_t period_s;       // Usually 30.
} totp_params_t;

// HOTP code for one counter value (RFC 4226).
esp_err_t totp_hotp(const totp_params_t *params, uint64_t counter, uint32_t *code);

// TOTP code for UTC time `now` (seconds); *seconds_left = time until it
// changes (may be NULL).
esp_err_t totp_generate(const totp_params_t *params, int64_t now, uint32_t *code,
                        uint16_t *seconds_left);

// The code as text with leading zeros ("012345"). out_size >= digits + 1.
void totp_format(uint32_t code, uint8_t digits, char *out, size_t out_size);

// Decode a base32 secret as websites show it (any case; spaces, dashes and
// '=' ignored). On error the output is zeroed.
esp_err_t totp_base32_decode(const char *text, uint8_t *out, size_t out_size, size_t *out_len);

// Reads a KeePassXC "otp" field: an otpauth://totp/ URI, or the older
// "key=...&step=30&size=6" form. The secret is decoded into `secret`, which
// `out` then points at. Steam codes and HOTP are ESP_ERR_NOT_SUPPORTED.
esp_err_t totp_from_otp_field(const char *field, uint8_t *secret, size_t secret_size, totp_params_t *out);

// A name for an otpauth:// URI: "GitHub: tom", from its label and issuer ("" if none).
void totp_label(const char *uri, char *out, size_t out_size);

// The secret as base32 text, to type into KeePass. out_size >= len * 8 / 5 + 2.
void totp_base32_encode(const uint8_t *secret, size_t len, char *out, size_t out_size);

// Older KeePass plugins: "TOTP Seed" (base32) + "TOTP Settings"
// ("30;6"; may be NULL for the defaults).
esp_err_t totp_from_seed(const char *seed, const char *settings, uint8_t *secret, size_t secret_size,
                         totp_params_t *out);

#ifdef __cplusplus
}
#endif

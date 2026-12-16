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

#ifdef __cplusplus
}
#endif

// Sticky Vault - TOTP authenticator codes (RFC 6238 / RFC 4226).
// Planned interface; implementation comes in a later step.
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
    const uint8_t *secret;   // Raw key (already base32-decoded), in RAM only while unlocked.
    size_t secret_len;
    totp_algorithm_t algorithm;
    uint8_t digits;          // 6 or 8.
    uint16_t period_s;       // Usually 30.
} totp_params_t;

// Code for UTC time `now`; *seconds_left = time until it changes.
esp_err_t totp_generate(const totp_params_t *params, int64_t now, uint32_t *code,
                        uint16_t *seconds_left);

// Decode a base32 secret as shown by websites (spaces and '=' ignored).
esp_err_t totp_base32_decode(const char *text, uint8_t *out, size_t out_size, size_t *out_len);

#ifdef __cplusplus
}
#endif

// Sticky Vault - TOTP authenticator codes (RFC 6238 on top of RFC 4226 HOTP).
#include "totp.h"

#include <string.h>

#include "mbedtls/md.h"
#include "mbedtls/platform_util.h"

static const uint32_t k_pow10[] = {1, 10, 100, 1000, 10000, 100000, 1000000, 10000000,
                                   100000000};

static mbedtls_md_type_t md_type(totp_algorithm_t algorithm)
{
    switch (algorithm) {
    case TOTP_SHA1: return MBEDTLS_MD_SHA1;
    case TOTP_SHA256: return MBEDTLS_MD_SHA256;
    case TOTP_SHA512: return MBEDTLS_MD_SHA512;
    }
    return MBEDTLS_MD_NONE;
}

esp_err_t totp_hotp(const totp_params_t *params, uint64_t counter, uint32_t *code)
{
    if (params == NULL || code == NULL || params->secret == NULL || params->secret_len == 0 ||
        params->digits < 6 || params->digits > 8) {
        return ESP_ERR_INVALID_ARG;
    }
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(md_type(params->algorithm));
    if (info == NULL) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    uint8_t msg[8];
    for (int i = 7; i >= 0; i--) {
        msg[i] = (uint8_t)(counter & 0xFF);
        counter >>= 8;
    }
    uint8_t mac[64];
    if (mbedtls_md_hmac(info, params->secret, params->secret_len, msg, sizeof(msg), mac) != 0) {
        mbedtls_platform_zeroize(mac, sizeof(mac));
        return ESP_FAIL;
    }
    // Dynamic truncation (RFC 4226 section 5.3).
    const size_t mac_len = mbedtls_md_get_size(info);
    const unsigned offset = mac[mac_len - 1] & 0x0F;
    const uint32_t binary = ((uint32_t)(mac[offset] & 0x7F) << 24) |
                            ((uint32_t)mac[offset + 1] << 16) |
                            ((uint32_t)mac[offset + 2] << 8) | (uint32_t)mac[offset + 3];
    mbedtls_platform_zeroize(mac, sizeof(mac));
    *code = binary % k_pow10[params->digits];
    return ESP_OK;
}

esp_err_t totp_generate(const totp_params_t *params, int64_t now, uint32_t *code,
                        uint16_t *seconds_left)
{
    if (params == NULL || params->period_s == 0 || now < 0) {
        return ESP_ERR_INVALID_ARG;
    }
    const uint64_t counter = (uint64_t)now / params->period_s;
    if (seconds_left != NULL) {
        *seconds_left = (uint16_t)(params->period_s - (uint64_t)now % params->period_s);
    }
    return totp_hotp(params, counter, code);
}

void totp_format(uint32_t code, uint8_t digits, char *out, size_t out_size)
{
    if (out == NULL || out_size == 0) {
        return;
    }
    if (digits < 6 || digits > 8 || out_size < (size_t)digits + 1) {
        out[0] = 0;
        return;
    }
    for (int i = digits - 1; i >= 0; i--) {
        out[i] = (char)('0' + code % 10);
        code /= 10;
    }
    out[digits] = 0;
}

static int base32_value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a';
    if (c >= '2' && c <= '7') return c - '2' + 26;
    return -1;
}

esp_err_t totp_base32_decode(const char *text, uint8_t *out, size_t out_size, size_t *out_len)
{
    if (text == NULL || out == NULL || out_len == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    uint32_t buffer = 0;
    int bits = 0;
    size_t n = 0;
    for (const char *p = text; *p != 0; p++) {
        const char c = *p;
        if (c == ' ' || c == '-' || c == '=' || c == '\t') {
            continue;  // spacing and padding as websites show it
        }
        const int v = base32_value(c);
        if (v < 0) {
            mbedtls_platform_zeroize(out, out_size);
            return ESP_ERR_INVALID_ARG;
        }
        buffer = (buffer << 5) | (uint32_t)v;
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            if (n >= out_size) {
                mbedtls_platform_zeroize(out, out_size);
                return ESP_ERR_INVALID_SIZE;
            }
            out[n++] = (uint8_t)(buffer >> bits);
        }
    }
    buffer = 0;
    *out_len = n;
    return n > 0 ? ESP_OK : ESP_ERR_INVALID_ARG;
}

#include "kp_totp.h"

#include <stdlib.h>
#include <string.h>

#include "mbedtls/base64.h"

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c |= 0x20;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static esp_err_t decode(const kp_entry_t *e, uint8_t *out, size_t size, size_t *len)
{
    const char *s = e->timeotp_secret;
    const size_t n = strlen(s);
    *len = 0;
    switch (e->timeotp_kind) {
    case KP_BASE32:
        return totp_base32_decode(s, out, size, len);
    case KP_UTF8:
        if (n == 0 || n > size) return ESP_ERR_INVALID_SIZE;
        memcpy(out, s, n);
        *len = n;
        return ESP_OK;
    case KP_BASE64:
        return mbedtls_base64_decode(out, size, len, (const uint8_t *)s, n) == 0 && *len > 0 ? ESP_OK : ESP_ERR_INVALID_ARG;
    case KP_HEX:
        for (const char *p = s; *p != 0;) {
            if (*p == ' ') {
                p++;
                continue;
            }
            const int hi = hex_digit(p[0]), lo = hi < 0 ? -1 : hex_digit(p[1]);
            if (lo < 0 || *len >= size) return ESP_ERR_INVALID_ARG;
            out[(*len)++] = (uint8_t)(hi << 4 | lo);
            p += 2;
        }
        return *len > 0 ? ESP_OK : ESP_ERR_INVALID_ARG;
    }
    return ESP_ERR_INVALID_ARG;
}

static bool number(const char *s, long lo, long hi, long *out)
{
    char *end;
    const long v = strtol(s, &end, 10);
    if (end == s || *end != 0 || v < lo || v > hi) return false;
    *out = v;
    return true;
}

static esp_err_t from_keepass(const kp_entry_t *e, uint8_t *secret, size_t size, totp_params_t *out)
{
    *out = (totp_params_t){.algorithm = TOTP_SHA1, .digits = 6, .period_s = 30};
    long n;
    const char *v = e->timeotp_length;
    if (v != NULL && *v != 0) {
        if (!number(v, 6, 8, &n)) return ESP_ERR_NOT_SUPPORTED;
        out->digits = (uint8_t)n;
    }
    v = e->timeotp_period;
    if (v != NULL && *v != 0) {
        if (!number(v, 1, 3600, &n)) return ESP_ERR_NOT_SUPPORTED;
        out->period_s = (uint16_t)n;
    }
    v = e->timeotp_algorithm;
    if (v != NULL && *v != 0) {
        if (strcmp(v, "HMAC-SHA-1") == 0) out->algorithm = TOTP_SHA1;
        else if (strcmp(v, "HMAC-SHA-256") == 0) out->algorithm = TOTP_SHA256;
        else if (strcmp(v, "HMAC-SHA-512") == 0) out->algorithm = TOTP_SHA512;
        else return ESP_ERR_NOT_SUPPORTED;
    }
    size_t len = 0;
    const esp_err_t err = decode(e, secret, size, &len);
    if (err != ESP_OK) {
        kdbx_wipe(secret, size);
        return err;
    }
    out->secret = secret;
    out->secret_len = len;
    return ESP_OK;
}

static bool filled(const char *s) { return s != NULL && *s != 0; }

bool kp_entry_has_totp(const kp_entry_t *e)
{
    return filled(e->otp) || filled(e->totp_seed) || filled(e->timeotp_secret);
}

esp_err_t kp_entry_totp(const kp_entry_t *e, uint8_t *secret, size_t secret_size, totp_params_t *out)
{
    esp_err_t err = ESP_ERR_INVALID_ARG;
    if (filled(e->otp)) err = totp_from_otp_field(e->otp, secret, secret_size, out);
    if (err != ESP_OK && filled(e->timeotp_secret)) err = from_keepass(e, secret, secret_size, out);
    if (err != ESP_OK && filled(e->totp_seed)) err = totp_from_seed(e->totp_seed, e->totp_settings, secret, secret_size, out);
    return err;
}

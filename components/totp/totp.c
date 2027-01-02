// Sticky Vault - TOTP authenticator codes (RFC 6238 on top of RFC 4226 HOTP).
#include "totp.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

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

// ---- KeePass otp fields --------------------------------------------------

// Value of query parameter `name` in `query` (a=b&c=d), percent-decoded into
// out. Returns false if absent or too long.
static bool query_value(const char *query, const char *name, char *out, size_t out_size)
{
    const size_t name_len = strlen(name);
    const char *p = query;
    while (p != NULL && *p != 0) {
        const char *amp = strchr(p, '&');
        const size_t len = amp != NULL ? (size_t)(amp - p) : strlen(p);
        if (len > name_len && p[name_len] == '=' && strncasecmp(p, name, name_len) == 0) {
            size_t n = 0;
            for (size_t i = name_len + 1; i < len; i++) {
                char c = p[i];
                if (c == '%' && i + 2 < len && isxdigit((unsigned char)p[i + 1]) &&
                    isxdigit((unsigned char)p[i + 2])) {
                    const char hex[3] = {p[i + 1], p[i + 2], 0};
                    c = (char)strtol(hex, NULL, 16);
                    i += 2;
                } else if (c == '+') {
                    c = ' ';
                }
                if (n + 1 >= out_size) {
                    mbedtls_platform_zeroize(out, out_size);
                    return false;
                }
                out[n++] = c;
            }
            out[n] = 0;
            return true;
        }
        p = amp != NULL ? amp + 1 : NULL;
    }
    return false;
}

static bool parse_number(const char *s, long lo, long hi, long *out)
{
    char *end = NULL;
    const long v = strtol(s, &end, 10);
    if (end == s || *end != 0 || v < lo || v > hi) {
        return false;
    }
    *out = v;
    return true;
}

static esp_err_t finish(const char *secret_text, uint8_t *secret, size_t secret_size, totp_params_t *out)
{
    size_t len = 0;
    const esp_err_t err = totp_base32_decode(secret_text, secret, secret_size, &len);
    if (err != ESP_OK) {
        return err;
    }
    out->secret = secret;
    out->secret_len = len;
    return ESP_OK;
}

esp_err_t totp_from_otp_field(const char *field, uint8_t *secret, size_t secret_size, totp_params_t *out)
{
    if (field == NULL || secret == NULL || out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *out = (totp_params_t){.algorithm = TOTP_SHA1, .digits = 6, .period_s = 30};
    const char *query = field;
    if (strncasecmp(field, "otpauth://", 10) == 0) {
        if (strncasecmp(field + 10, "totp/", 5) != 0) {
            return ESP_ERR_NOT_SUPPORTED;  // hotp: counters can't be kept in a read-only file
        }
        query = strchr(field, '?');
        if (query == NULL) {
            return ESP_ERR_INVALID_ARG;
        }
        query++;
    }
    char value[160];
    long n = 0;
    if (query_value(query, "encoder", value, sizeof value) && strcasecmp(value, "steam") == 0) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (query_value(query, "digits", value, sizeof value) || query_value(query, "size", value, sizeof value)) {
        if (!parse_number(value, 6, 8, &n)) return ESP_ERR_NOT_SUPPORTED;
        out->digits = (uint8_t)n;
    }
    if (query_value(query, "period", value, sizeof value) || query_value(query, "step", value, sizeof value)) {
        if (!parse_number(value, 1, 3600, &n)) return ESP_ERR_NOT_SUPPORTED;
        out->period_s = (uint16_t)n;
    }
    if (query_value(query, "algorithm", value, sizeof value) ||
        query_value(query, "otpHashMode", value, sizeof value)) {
        if (strcasecmp(value, "SHA1") == 0) out->algorithm = TOTP_SHA1;
        else if (strcasecmp(value, "SHA256") == 0) out->algorithm = TOTP_SHA256;
        else if (strcasecmp(value, "SHA512") == 0) out->algorithm = TOTP_SHA512;
        else return ESP_ERR_NOT_SUPPORTED;
    }
    esp_err_t err = ESP_ERR_INVALID_ARG;
    if (query_value(query, "secret", value, sizeof value) || query_value(query, "key", value, sizeof value)) {
        err = finish(value, secret, secret_size, out);
    }
    mbedtls_platform_zeroize(value, sizeof value);
    return err;
}

void totp_label(const char *uri, char *out, size_t out_size)
{
    char issuer[48] = "";
    out[0] = 0;
    if (strncasecmp(uri, "otpauth://totp/", 15) != 0) return;
    const char *p = uri + 15, *q = strchr(p, '?');
    if (q != NULL) query_value(q + 1, "issuer", issuer, sizeof issuer);
    size_t n = 0;
    for (; *p != 0 && p != q && n + 1 < out_size; p++) {
        char c = *p;
        if (c == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
            const char hex[3] = {p[1], p[2], 0};
            c = (char)strtol(hex, NULL, 16);
            p += 2;
        }
        out[n++] = (unsigned char)c < ' ' ? ' ' : c;
    }
    out[n] = 0;
    if (issuer[0] != 0 && strchr(out, ':') == NULL) {
        const size_t k = strlen(issuer), gap = n > 0 ? 2 : 0;
        if (k + gap + n + 1 <= out_size) {
            memmove(out + k + gap, out, n + 1);
            memcpy(out, issuer, k);
            if (gap) memcpy(out + k, ": ", 2);
        }
    }
}

void totp_base32_encode(const uint8_t *secret, size_t len, char *out, size_t out_size)
{
    static const char k[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
    uint32_t buffer = 0;
    int bits = 0;
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {
        buffer = buffer << 8 | secret[i];
        for (bits += 8; bits >= 5 && n + 1 < out_size; bits -= 5) out[n++] = k[buffer >> (bits - 5) & 31];
    }
    if (bits > 0 && n + 1 < out_size) out[n++] = k[buffer << (5 - bits) & 31];
    out[n] = 0;
}

esp_err_t totp_from_seed(const char *seed, const char *settings, uint8_t *secret, size_t secret_size,
                         totp_params_t *out)
{
    if (seed == NULL || secret == NULL || out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *out = (totp_params_t){.algorithm = TOTP_SHA1, .digits = 6, .period_s = 30};
    if (settings != NULL && *settings != 0) {
        // "period;digits", digits may be "S" (Steam: not supported).
        char buf[16];
        if (strlen(settings) >= sizeof buf) return ESP_ERR_NOT_SUPPORTED;
        strcpy(buf, settings);
        char *semi = strchr(buf, ';');
        if (semi == NULL) return ESP_ERR_NOT_SUPPORTED;
        *semi = 0;
        long period = 0, digits = 0;
        if (!parse_number(buf, 1, 3600, &period) || !parse_number(semi + 1, 6, 8, &digits)) {
            return ESP_ERR_NOT_SUPPORTED;
        }
        out->period_s = (uint16_t)period;
        out->digits = (uint8_t)digits;
    }
    return finish(seed, secret, secret_size, out);
}

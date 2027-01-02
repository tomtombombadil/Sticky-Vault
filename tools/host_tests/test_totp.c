// Host test for components/totp against the RFC 6238 appendix B and
// RFC 4226 appendix D test values. Build: tools/host_tests/run.sh
#include <stdio.h>
#include <string.h>

#include "totp.h"

static int s_failures;

#define CHECK(cond, ...)                         \
    do {                                         \
        if (!(cond)) {                           \
            printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                 \
            printf("\n");                        \
            s_failures++;                        \
        }                                        \
    } while (0)

// Names and keys of scanned QR codes.
static int check_scanned(void)
{
    static const struct { const char *uri, *label; } k[] = {
        {"otpauth://totp/GitHub:tom?secret=AAAA&issuer=GitHub", "GitHub:tom"},
        {"otpauth://totp/tom%40example.com?secret=AAAA&issuer=Big%20Bank", "Big Bank: tom@example.com"},
        {"otpauth://totp/a+b?secret=AAAA", "a+b"},
        {"otpauth://totp/?secret=AAAA&issuer=Shop", "Shop"},
        {"otpauth://totp/x%0Ay%", "x y%"},
        {"otpauth://hotp/x?secret=AAAA", ""},
    };
    int bad = 0;
    char out[80], tiny[6];
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        totp_label(k[i].uri, out, sizeof out);
        if (strcmp(out, k[i].label) != 0) { printf("label %u: '%s'\n", (unsigned)i, out); bad++; }
    }
    totp_label(k[1].uri, tiny, sizeof tiny);
    if (strcmp(tiny, "tom@e") != 0) { printf("short label: '%s'\n", tiny); bad++; }
    for (size_t n = 1; n <= 64; n++) {  // there and back, every length
        uint8_t key[64], back[64];
        char text[64 * 8 / 5 + 2];
        size_t len = 0;
        for (size_t i = 0; i < n; i++) key[i] = (uint8_t)(i * 73 + n * 31);
        totp_base32_encode(key, n, text, sizeof text);
        if (totp_base32_decode(text, back, sizeof back, &len) != ESP_OK || len != n || memcmp(key, back, n) != 0) {
            printf("base32 %u bytes: '%s'\n", (unsigned)n, text);
            bad++;
        }
    }
    return bad;
}

int main(void)
{
    if (check_scanned() != 0) return 1;
    // RFC 4226 appendix D: secret "12345678901234567890", 6 digits.
    static const uint32_t hotp[] = {755224, 287082, 359152, 969429, 338314,
                                    254676, 287922, 162583, 399871, 520489};
    const uint8_t *s20 = (const uint8_t *)"12345678901234567890";
    totp_params_t p = {s20, 20, TOTP_SHA1, 6, 30};
    for (uint64_t c = 0; c < 10; c++) {
        uint32_t code = 0;
        CHECK(totp_hotp(&p, c, &code) == ESP_OK && code == hotp[c], "HOTP %u -> %u",
              (unsigned)c, (unsigned)code);
    }

    // RFC 6238 appendix B: 8 digits, 30 s; seeds of 20 / 32 / 64 bytes.
    const uint8_t *s32 = (const uint8_t *)"12345678901234567890123456789012";
    const uint8_t *s64 = (const uint8_t *)"1234567890123456789012345678901234567890123456789012345678901234";
    static const struct {
        int64_t t;
        uint32_t sha1, sha256, sha512;
    } v[] = {
        {59, 94287082, 46119246, 90693936},
        {1111111109, 7081804, 68084774, 25091201},
        {1111111111, 14050471, 67062674, 99943326},
        {1234567890, 89005924, 91819424, 93441116},
        {2000000000, 69279037, 90698825, 38618901},
        {20000000000LL, 65353130, 77737706, 47863826},
    };
    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
        uint32_t code = 0;
        totp_params_t a = {s20, 20, TOTP_SHA1, 8, 30};
        totp_params_t b = {s32, 32, TOTP_SHA256, 8, 30};
        totp_params_t c = {s64, 64, TOTP_SHA512, 8, 30};
        CHECK(totp_generate(&a, v[i].t, &code, NULL) == ESP_OK && code == v[i].sha1,
              "SHA1 t=%lld -> %u", (long long)v[i].t, (unsigned)code);
        CHECK(totp_generate(&b, v[i].t, &code, NULL) == ESP_OK && code == v[i].sha256,
              "SHA256 t=%lld -> %u", (long long)v[i].t, (unsigned)code);
        CHECK(totp_generate(&c, v[i].t, &code, NULL) == ESP_OK && code == v[i].sha512,
              "SHA512 t=%lld -> %u", (long long)v[i].t, (unsigned)code);
    }

    // Seconds left and leading zeros.
    uint32_t code = 0;
    uint16_t left = 0;
    totp_params_t six = {s20, 20, TOTP_SHA1, 8, 30};
    totp_generate(&six, 1111111109, &code, &left);
    CHECK(left == 1, "seconds left %u", left);
    char text[12];
    totp_format(code, 8, text, sizeof(text));
    CHECK(strcmp(text, "07081804") == 0, "format %s", text);

    // Base32: "12345678901234567890" = GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ.
    uint8_t key[64];
    size_t len = 0;
    CHECK(totp_base32_decode("gezd gnbv gy3t qojq-GEZDGNBVGY3TQOJQ====", key, sizeof(key), &len) ==
                  ESP_OK && len == 20 && memcmp(key, s20, 20) == 0,
          "base32 decode len %u", (unsigned)len);
    CHECK(totp_base32_decode("GEZD1", key, sizeof(key), &len) != ESP_OK, "bad base32 accepted");
    CHECK(totp_base32_decode("GEZDGNBVGY3TQOJQ", key, 4, &len) != ESP_OK, "overflow accepted");

    // Bad parameters.
    totp_params_t bad = {s20, 20, TOTP_SHA1, 5, 30};
    CHECK(totp_hotp(&bad, 0, &code) != ESP_OK, "5 digits accepted");

    printf(s_failures ? "totp: %d FAILED\n" : "totp: all passed\n", s_failures);
    return s_failures ? 1 : 0;
}

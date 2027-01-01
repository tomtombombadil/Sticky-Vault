// Host test for components/vault/pin_stretch.c, with a software HMAC as the chip.
#include <stdio.h>
#include <string.h>

#include "mbedtls/md.h"
#include "pin_stretch.h"

static int s_failures;
#define CHECK(cond, what) do { if (!(cond)) { printf("FAIL line %d: %s\n", __LINE__, what); s_failures++; } } while (0)

typedef struct { uint8_t key[32]; uint32_t calls, fail_at; } chip_t;

static bool soft(void *ctx, const uint8_t in[32], uint8_t out[32])
{
    chip_t *c = ctx;
    if (++c->calls == c->fail_at) return false;
    return mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), c->key, 32, in, 32, out) == 0;
}

int main(void)
{
    chip_t chip = {0}, other = {0};
    memset(chip.key, 0xA5, 32);
    memset(other.key, 0xA6, 32);
    uint8_t in[32], out[32], out2[32];
    static const uint8_t zero[32];
    for (int i = 0; i < 32; i++) in[i] = (uint8_t)i;
    // Worked out separately with Python's hmac module.
    static const uint8_t want[32] = {0x12, 0x7f, 0x5f, 0x60, 0x97, 0xac, 0x99, 0x54, 0xb5, 0xbd, 0x6d, 0x54, 0xaf, 0x37, 0xda, 0xf9, 0xa9, 0x41, 0x9d, 0xd8, 0xc9, 0xc1, 0x32, 0x04, 0x66, 0x5f, 0xa7, 0x3f, 0xb5, 0x57, 0x16, 0x22};
    CHECK(pin_stretch(soft, &chip, in, 2000, out) && memcmp(out, want, 32) == 0, "known answer");
    CHECK(chip.calls == 2000, "every round asks the chip");
    CHECK(pin_stretch(soft, &other, in, 2000, out2) && memcmp(out, out2, 32) != 0, "another chip, another key");
    CHECK(pin_stretch(soft, &chip, in, 2001, out2) && memcmp(out, out2, 32) != 0, "other rounds, another key");
    in[0] ^= 1;
    CHECK(pin_stretch(soft, &chip, in, 2000, out2) && memcmp(out, out2, 32) != 0, "another PIN, another key");
    chip.calls = 0;
    chip.fail_at = 1500;
    CHECK(!pin_stretch(soft, &chip, in, 2000, out2) && memcmp(out2, zero, 32) == 0, "a chip error gives no key");
    CHECK(!pin_stretch(soft, &other, in, PIN_ROUNDS_MIN - 1, out2), "too few rounds refused");
    CHECK(!pin_stretch(soft, &other, in, PIN_ROUNDS_MAX + 1, out2), "too many rounds refused");
    CHECK(pin_rounds_for(200, 10000, 500) == 10000, "rounds for half a second");
    CHECK(pin_rounds_for(200, 10000000, 500) == PIN_ROUNDS_MIN, "never below the minimum");
    CHECK(pin_rounds_for(200, 0, 500) == PIN_ROUNDS_MAX, "no time measured");
    printf(s_failures ? "PIN stretch: %d FAILED\n" : "PIN stretch: all passed\n", s_failures);
    return s_failures != 0;
}

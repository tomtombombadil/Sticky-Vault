#include "pin_stretch.h"

#include <string.h>

#include "mbedtls/platform_util.h"

bool pin_stretch(chip_hmac_t chip, void *ctx, const uint8_t in[32], uint32_t rounds, uint8_t out[32])
{
    uint8_t x[32], y[32];
    memcpy(x, in, 32);
    bool ok = rounds >= PIN_ROUNDS_MIN && rounds <= PIN_ROUNDS_MAX;
    for (uint32_t i = 0; ok && i < rounds; i++) {
        ok = chip(ctx, x, y);
        memcpy(x, y, 32);
    }
    if (ok) memcpy(out, x, 32);
    else memset(out, 0, 32);
    mbedtls_platform_zeroize(x, sizeof x);
    mbedtls_platform_zeroize(y, sizeof y);
    return ok;
}

uint32_t pin_rounds_for(uint32_t tried, uint64_t took_us, uint32_t want_ms)
{
    if (took_us == 0) return PIN_ROUNDS_MAX;
    const uint64_t n = (uint64_t)tried * want_ms * 1000u / took_us;
    return n < PIN_ROUNDS_MIN ? PIN_ROUNDS_MIN : n > PIN_ROUNDS_MAX ? PIN_ROUNDS_MAX : (uint32_t)n;
}

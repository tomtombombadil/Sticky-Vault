// Sticky Vault - resolving Bluetooth private addresses (see ble_rpa.h).
#include "ble_rpa.h"

#include <string.h>

#include "mbedtls/aes.h"

bool ble_rpa_is_resolvable(const uint8_t addr[6])
{
    return (addr[5] & 0xC0) == 0x40;
}

bool ble_rpa_matches(const uint8_t irk[16], const uint8_t addr[6])
{
    if (!ble_rpa_is_resolvable(addr)) return false;
    // ah(k, r) = e(k, 0^104 || r) mod 2^24. The spec's e() takes the key and
    // block most significant byte first; NimBLE keeps both least first.
    uint8_t key[16], block[16] = {0}, out[16];
    for (int i = 0; i < 16; i++) key[i] = irk[15 - i];
    block[13] = addr[5];  // prand, most significant first
    block[14] = addr[4];
    block[15] = addr[3];
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    bool ok = mbedtls_aes_setkey_enc(&aes, key, 128) == 0 &&
              mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_ENCRYPT, block, out) == 0;
    mbedtls_aes_free(&aes);
    ok = ok && out[13] == addr[2] && out[14] == addr[1] && out[15] == addr[0];
    memset(key, 0, sizeof key);
    return ok;
}

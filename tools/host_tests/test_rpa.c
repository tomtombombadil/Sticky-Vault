// Host test: resolving Bluetooth private addresses (components/ble/ble_rpa.c)
// against the Core specification's sample data (Vol 3 Part H, D.7).
#include <stdio.h>
#include <string.h>

#include "ble_rpa.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main(void)
{
    // IRK ec0234a3 57c8ad05 341010a6 0a397d9b, prand 708194 -> hash 0dfbaa.
    static const uint8_t irk_be[16] = {0xec, 0x02, 0x34, 0xa3, 0x57, 0xc8, 0xad, 0x05,
                                       0x34, 0x10, 0x10, 0xa6, 0x0a, 0x39, 0x7d, 0x9b};
    uint8_t irk[16];
    for (int i = 0; i < 16; i++) irk[i] = irk_be[15 - i];  // NimBLE keeps keys least significant first
    uint8_t addr[6] = {0xaa, 0xfb, 0x0d, 0x94, 0x81, 0x70};
    CHECK(ble_rpa_is_resolvable(addr));
    CHECK(ble_rpa_matches(irk, addr));

    uint8_t other[6];
    memcpy(other, addr, 6);
    other[0] ^= 1;  // wrong hash
    CHECK(!ble_rpa_matches(irk, other));
    memcpy(other, addr, 6);
    other[3] ^= 1;  // other prand
    CHECK(!ble_rpa_matches(irk, other));
    uint8_t irk2[16];
    memcpy(irk2, irk, 16);
    irk2[7] ^= 0x10;  // another phone's key
    CHECK(!ble_rpa_matches(irk2, addr));
    // Static random (11) and non-resolvable (00) addresses are never matched.
    memcpy(other, addr, 6);
    other[5] = 0xF0;
    CHECK(!ble_rpa_is_resolvable(other) && !ble_rpa_matches(irk, other));
    other[5] = 0x30;
    CHECK(!ble_rpa_is_resolvable(other) && !ble_rpa_matches(irk, other));

    printf(fails ? "rpa: %d failed\n" : "rpa: all passed\n", fails);
    return fails != 0;
}

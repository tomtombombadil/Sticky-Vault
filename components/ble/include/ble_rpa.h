// Sticky Vault - Bluetooth resolvable private addresses. Phones change
// their Bluetooth address every few minutes; the address still carries a
// hash made with the phone's Identity Resolving Key (IRK, shared once when
// it pairs), so a device that knows the IRK can tell it is that phone.
// Plain C + mbedTLS: host-tested (tools/host_tests/test_rpa.c).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// `addr` is a random address as NimBLE keeps it (least significant byte
// first). True if it is resolvable private (top bits 01).
bool ble_rpa_is_resolvable(const uint8_t addr[6]);

// True if the resolvable private address `addr` was made with `irk`
// (16 bytes, least significant first, as NimBLE stores it): the Core
// spec's ah() function, Vol 3 Part H 2.2.2.
bool ble_rpa_matches(const uint8_t irk[16], const uint8_t addr[6]);

#ifdef __cplusplus
}
#endif

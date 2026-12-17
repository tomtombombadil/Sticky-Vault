// Sticky Vault - trusted nearby devices: a second factor for the PIN.
//
// The Sticky listens (passive Bluetooth scan) for up to BLE_NEARBY_MAX
// trusted devices - typically the owner's phone in a pocket. They don't
// connect and aren't keyboard computers. A phone changes its address every
// few minutes, so it is added by pairing once (the Sticky keeps only the
// phone's Identity Resolving Key and forgets the pairing at once); a watch,
// tag or other device with a fixed address can be picked from a scan.
// Not secret: kept in NVS (namespace "nearby").
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_NEARBY_MAX      3
#define BLE_NEARBY_NAME_MAX 20
#define BLE_NEARBY_FOUND_MAX 12

typedef struct {
    char name[BLE_NEARBY_NAME_MAX + 1];
    int32_t seen_ago_s;  // seconds since last heard, -1 = not heard since start
    int8_t rssi;         // signal strength then (dBm)
} ble_nearby_info_t;

// A device with a fixed address heard in the scan (for "Add From Scan").
typedef struct {
    uint8_t addr[6];     // least significant byte first
    uint8_t addr_type;   // 0 public, 1 random static
    char name[BLE_NEARBY_NAME_MAX + 1];  // its advertised name, or ""
    int8_t rssi;
} ble_nearby_found_t;

// Loads the list (after NVS is up).
void ble_nearby_init(void);

int ble_nearby_count(void);
bool ble_nearby_get(int index, ble_nearby_info_t *out);
esp_err_t ble_nearby_forget(int index);
esp_err_t ble_nearby_rename(int index, const char *name);

// Adds a device. `irk` (16 bytes, NimBLE order) for a phone that pairs,
// NULL for a fixed address. A device already in the list is updated; a
// full list refuses (ESP_ERR_NO_MEM).
esp_err_t ble_nearby_add(const uint8_t addr[6], uint8_t addr_type, const uint8_t *irk, const char *name);

// True if a trusted device was heard within `seconds`.
bool ble_nearby_any_seen(uint32_t seconds);

// The scan runs while wanted (unlock needs it, or a page shows it).
void ble_nearby_want_scan(bool on);
// Fixed-address devices heard in the last 30 s, strongest first.
int ble_nearby_found(ble_nearby_found_t *out, int max);

// For ble_keyboard.c: start / stop the scan once the host runs, and feed
// each advertising report.
void ble_nearby_host_ready(void);
void ble_nearby_tick(void);

#ifdef __cplusplus
}
#endif

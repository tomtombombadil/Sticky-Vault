// Sticky Vault - trusted nearby devices: a second factor for the PIN.
//
// Up to BLE_NEARBY_MAX trusted devices - typically the owner's phone in a
// pocket - in three kinds (Tom, 2026-12-17: offer all three):
// - Connected phone: pairs like a keyboard and stays connected; the Sticky
//   never types to it, and knows within seconds when the link drops.
// - Listened-for phone: pairs once so the Sticky gets its Identity
//   Resolving Key (its addresses change), then the pairing is forgotten and
//   the Sticky only listens (passive scan).
// - Fixed-address device (tag, watch) picked from a scan.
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
    bool linked;         // a connected phone (stays connected)
    bool connected;      // ...and connected now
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
// NULL for a fixed address; `linked` for a connected phone (its pairing is
// kept). A device already in the list is updated; a full list refuses
// (ESP_ERR_NO_MEM). Forgetting a connected phone also removes its pairing.
esp_err_t ble_nearby_add(const uint8_t addr[6], uint8_t addr_type, const uint8_t *irk, const char *name,
                         bool linked);

// For ble_keyboard.c: is this identity address a connected phone? Its link
// came up / went down / is still up (called every second with the signal).
bool ble_nearby_is_linked(const uint8_t addr[6]);
// v0.20.0 (one Bluetooth link, the computer's): turns every connected phone
// into a listened-for one (its address key is kept). Returns how many.
int ble_nearby_unlink_all(void);
void ble_nearby_link(const uint8_t addr[6], bool connected, int8_t rssi);

// True if a trusted device was heard within `seconds`. A connected phone
// counts only while connected (plus BLE_NEARBY_LINK_GRACE_S).
#define BLE_NEARBY_LINK_GRACE_S 2
bool ble_nearby_any_seen(uint32_t seconds);

// The scan runs while wanted (unlock needs it, or a page shows it).
void ble_nearby_want_scan(bool on);

// A trusted device that must be listened for (not a Connect Phone, whose
// link tells when it is near): only then does unlock need the scan.
bool ble_nearby_needs_scan(void);
// Stops the scan for a while (typing, forgetting a device); the time paused
// doesn't count as unheard.
void ble_nearby_pause_scan(bool pause);
// Fixed-address devices heard in the last 30 s, strongest first.
int ble_nearby_found(ble_nearby_found_t *out, int max);

// For ble_keyboard.c: start / stop the scan once the host runs, and feed
// each advertising report.
void ble_nearby_host_ready(void);
void ble_nearby_tick(void);

#ifdef __cplusplus
}
#endif

// Sticky Vault - Bluetooth LE keyboard and time sync.
// Planned interface; implementation comes in a later step.
//
// The Sticky's USB-C port is a USB-UART bridge (CH343), so it cannot act as a
// USB keyboard; all typing goes over BLE HID. LE Secure Connections with
// passkey (MITM) bonding, up to 3 saved computers.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    KEYMAP_US_ANSI = 0,
    KEYMAP_UK_ISO,
    KEYMAP_DE_QWERTZ,
    KEYMAP_FR_AZERTY,
} keymap_t;

esp_err_t ble_keyboard_start(void);
bool ble_keyboard_connected(void);
esp_err_t ble_keyboard_select_host(uint8_t slot);  // 0..2
esp_err_t ble_keyboard_forget_host(uint8_t slot);

// Type text using the host's keyboard layout, with a pause between keys.
esp_err_t ble_keyboard_type(const char *text, keymap_t map, uint16_t key_delay_ms);
esp_err_t ble_keyboard_key(uint8_t modifiers, uint8_t usage);  // One key press + release.

// Time from the host (Current Time Service 0x1805 or the Epoch Time
// characteristic). Returns ESP_ERR_NOT_FOUND until a host has sent the time.
esp_err_t ble_time_get_utc(int64_t *epoch_s);

#ifdef __cplusplus
}
#endif

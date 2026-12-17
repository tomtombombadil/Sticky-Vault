// Sticky Vault - the Bluetooth LE keyboard.
//
// The Sticky's USB-C port is a USB-UART bridge (CH343), so it cannot act as a
// USB keyboard; all typing goes over BLE HID (HID over GATT, NimBLE + the
// esp_hid component). Pairing uses LE Secure Connections with a code the
// Sticky shows: the other device shows the same code and the owner confirms
// on both (numeric comparison), or a device with only a keyboard types it
// (passkey entry) - MITM protection either way. It is only
// accepted while the owner has opened the pairing window on the Sticky. Up to
// 3 computers are remembered. Text is typed only to a bonded, encrypted and
// authenticated connection.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "keymap.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_KEYBOARD_MAX_HOSTS 3
#define BLE_KEYBOARD_PAIR_SECONDS 120

typedef struct {
    bool started;
    bool connected;      // a computer is connected
    bool secure;         // ...over a bonded, authenticated, encrypted link
    bool pairing;        // the pairing window is open
    uint32_t passkey;    // to type on the computer (valid while pairing)
    bool passkey_shown;  // the computer asked for it
    bool confirm;
    bool refused_no_code;  // a pairing without a code was refused in the last minute        // ...to compare: waiting for ble_keyboard_confirm()
    uint16_t pairing_left_s;
    bool just_paired;    // a new computer was added since the last pair() call
    bool pairing_nearby; // the window is for a trusted nearby device (ble_nearby.h)
    bool pairing_keep;   // ...a connected phone
    bool nearby_added;   // ...one was added since pair_nearby() opened it
    bool nearby_full;    // ...or the trusted list was full
    bool typing;
} ble_keyboard_status_t;

// Starts Bluetooth and advertises to saved computers. Once, after NVS is up.
esp_err_t ble_keyboard_start(void);
void ble_keyboard_status(ble_keyboard_status_t *out);

// Opens (or closes) the pairing window for BLE_KEYBOARD_PAIR_SECONDS.
esp_err_t ble_keyboard_pair(bool open);

// The owner's answer to a code comparison (status.confirm): the codes on
// both screens match (pair) or not (refuse).
void ble_keyboard_confirm(bool match);

// Opens (or closes) the window for adding a trusted NEARBY phone: it pairs
// like a computer. `keep`: a connected phone - the pairing stays, the phone
// stays connected and is never typed to. Else the Sticky keeps only what
// it needs to recognise the phone's signal (ble_nearby.h) and forgets the
// pairing. A connected computer steps aside only if both links are busy.
esp_err_t ble_keyboard_pair_nearby(bool open, bool keep);

// Saved computers: their Bluetooth addresses (6 bytes, most significant
// first) and which one is connected. Returns how many.
// Forgets a bonded device (address least significant byte first, NimBLE
// order) and drops its link if connected.
esp_err_t ble_keyboard_unpair(const uint8_t addr[6], uint8_t addr_type);

int ble_keyboard_hosts(uint8_t addr[BLE_KEYBOARD_MAX_HOSTS][6], bool connected[BLE_KEYBOARD_MAX_HOSTS]);
esp_err_t ble_keyboard_forget(int index);

// Types `text` (UTF-8; \t = Tab, \n = Enter) on the connected computer with
// the saved layout and speed. The text is copied and the copy wiped after
// typing. ESP_ERR_INVALID_STATE: no secure connection; ESP_ERR_NOT_SUPPORTED:
// the layout can't type some character (nothing is typed then);
// ESP_ERR_INVALID_SIZE: still typing the last one.
esp_err_t ble_keyboard_type(const char *text);
// Sends key presses as they are (from macro_compile(); a KEY_WAIT_MOD step
// pauses). Same errors as ble_keyboard_type(). The copy is wiped after.
esp_err_t ble_keyboard_send(const keystroke_t *keys, size_t count);
void ble_keyboard_cancel(void);  // stops typing and wipes the copy (a wipe hook)

keymap_t ble_keyboard_layout(void);
void ble_keyboard_set_layout(keymap_t map);

// Speed: the pause after each key press and release. Normal 15 ms; Slow
// 60 ms for remote desktops and slow computers.
bool ble_keyboard_slow(void);
void ble_keyboard_set_slow(bool slow);

#ifdef __cplusplus
}
#endif

// Sticky Vault - the Bluetooth LE keyboard.
//
// The Sticky's USB-C port is a USB-UART bridge (CH343), so it cannot act as a
// USB keyboard; all typing goes over BLE HID (HID over GATT, NimBLE + the
// esp_hid component). Pairing: the computer (or phone) and the Sticky show
// the same 6-digit code, the owner clicks Connect there and taps Yes, connect
// on the Sticky - no typing (LE Secure Connections, numeric comparison,
// MITM protected; a keyboard-only device types the Sticky's code instead). It is only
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

// How the last pairing window ended.
typedef enum {
    BLE_PAIR_NONE = 0,    // still open (or never opened)
    BLE_PAIR_OK,          // paired
    BLE_PAIR_WRONG_PIN,   // the codes differed (or No was tapped)
    BLE_PAIR_TIMEOUT,     // nobody answered in time
    BLE_PAIR_NO_CODE,     // the device tried to pair without a code (refused)
    BLE_PAIR_STOPPED,     // the device gave up or the link dropped
    BLE_PAIR_NOTHING,     // the window ran out without any device trying
} ble_pair_result_t;

typedef enum {
    BLE_CODE_NONE = 0,
    BLE_CODE_COMPARE,     // both show the code: the owner answers Yes / No on the Sticky
    BLE_CODE_TYPE_THERE,  // the other device has only a keyboard: type the code there
} ble_code_kind_t;

typedef struct {
    bool started;
    bool connected;      // a computer is connected
    bool secure;         // ...over a bonded, authenticated, encrypted link
    bool pairing;        // the pairing window is open
    ble_code_kind_t code_kind;  // a pairing code is up
    uint32_t code;              // ...this one (6 digits)
    bool code_answered;         // ...answered Yes, the devices are finishing
    ble_pair_result_t pair_result;
    uint16_t pairing_left_s;
    bool just_paired;    // a new computer was added since the last pair() call
    bool pairing_nearby; // the window is for a trusted nearby device (ble_nearby.h)
    bool pairing_keep;   // ...a connected phone
    bool nearby_added;   // ...one was added since pair_nearby() opened it
    bool nearby_full;    // ...or the trusted list was full
    bool typing;
    bool pair_refused_recently;  // a device tried to pair outside the window (last 10 s)
} ble_keyboard_status_t;

// Starts Bluetooth and advertises to saved computers. Once, after NVS is up.
esp_err_t ble_keyboard_start(void);
void ble_keyboard_status(ble_keyboard_status_t *out);

// Opens (or closes) the pairing window for BLE_KEYBOARD_PAIR_SECONDS.
esp_err_t ble_keyboard_pair(bool open);

// The owner's answer to "Does your computer show this code?"
// (status.code_kind == BLE_CODE_COMPARE).
esp_err_t ble_keyboard_answer_code(bool yes);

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

// Called from the typing task when a job ends: `note` says how, for the
// screen ("Typed", "Not typed: no computer connected"...). Never the text.
typedef void (*ble_keyboard_done_cb_t)(const char *note);
void ble_keyboard_on_done(ble_keyboard_done_cb_t cb);

keymap_t ble_keyboard_layout(void);
void ble_keyboard_set_layout(keymap_t map);

// Speed: the pause after each key press and release. Normal 15 ms; Slow
// 60 ms for remote desktops and slow computers.
bool ble_keyboard_slow(void);
void ble_keyboard_set_slow(bool slow);

#ifdef __cplusplus
}
#endif

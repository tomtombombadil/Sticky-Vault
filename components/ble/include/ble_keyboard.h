// Sticky Vault - the Bluetooth LE keyboard.
//
// The Sticky's USB-C port is a USB-UART bridge (CH343), so it cannot act as a
// USB keyboard; all typing goes over BLE HID (HID over GATT, NimBLE + the
// esp_hid component). Pairing, like any Bluetooth keyboard: the computer shows
// a 6-digit code and the owner types it on the Sticky, which completes the
// connection (LE Secure Connections passkey entry, MITM protected). It is only
// accepted while the owner has opened the pairing window on the Sticky. Up to
// 8 devices (computers, phones, tablets) are remembered; the owner chooses which
// one the Sticky is a keyboard for, and only that one is connected and typed to.
// Text is typed only to a bonded, encrypted and authenticated connection.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "keymap.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_KEYBOARD_MAX_HOSTS 8
#define BLE_KEYBOARD_PAIR_SECONDS 120

// How the last pairing window ended.
typedef enum {
    BLE_PAIR_NONE = 0,    // still open (or never opened)
    BLE_PAIR_OK,          // paired
    BLE_PAIR_WRONG_PIN,   // the code typed was not the computer's
    BLE_PAIR_TIMEOUT,     // nobody answered in time
    BLE_PAIR_NO_CODE,     // the device tried to pair without a code (refused)
    BLE_PAIR_STOPPED,     // the device gave up or the link dropped
    BLE_PAIR_NOTHING,     // the window ran out without any device trying
} ble_pair_result_t;

typedef struct {
    bool started;
    bool chosen;         // a saved device is chosen as the keyboard's
    bool connected;      // it is connected
    bool secure;         // ...over a bonded, authenticated, encrypted link
    bool pairing;        // the pairing window is open
    bool code_wanted;    // a computer shows a code: type it with ble_keyboard_enter_code()
    bool code_sent;      // ...typed, the devices are finishing
    ble_pair_result_t pair_result;
    uint16_t pairing_left_s;
    bool just_paired;    // a new computer was added since the last pair() call
    bool typing;
    bool pair_refused_recently;  // a device tried to pair outside the window (last 10 s)
} ble_keyboard_status_t;

// Starts Bluetooth and advertises to saved computers. Once, after NVS is up.
esp_err_t ble_keyboard_start(void);

// The battery level (0-100), any time, also before ble_keyboard_start(). A
// computer hears it when it connects, then only when it passes 75, 50, 25, 10
// or 5 %.
void ble_keyboard_set_battery(uint8_t percent);
void ble_keyboard_status(ble_keyboard_status_t *out);

// Opens (or closes) the pairing window for BLE_KEYBOARD_PAIR_SECONDS.
esp_err_t ble_keyboard_pair(bool open);

// The 6-digit code the computer shows (while status.code_wanted).
esp_err_t ble_keyboard_enter_code(uint32_t code);

// Saved devices: their Bluetooth addresses (6 bytes, most significant first).
// *chosen = the one typed to, -1 = none. Returns how many.
int ble_keyboard_hosts(uint8_t addr[BLE_KEYBOARD_MAX_HOSTS][6], int *chosen);
// Makes device `index` the one typed to. Waiting text is dropped, the device
// before is disconnected. Kept until changed; a newly paired device is chosen.
esp_err_t ble_keyboard_choose(int index);
esp_err_t ble_keyboard_forget(int index);

// Types `text` (UTF-8; \t = Tab, \n = Enter) on the connected computer with
// the saved layout and speed. The text is copied and the copy wiped after
// typing. ESP_ERR_INVALID_STATE: no secure connection; ESP_ERR_NOT_SUPPORTED:
// the layout can't type some character (nothing is typed then);
// ESP_ERR_INVALID_SIZE: too many waiting. While one is typed up to 7 more wait
// their turn; they are dropped if the link is lost or on ble_keyboard_cancel().
esp_err_t ble_keyboard_type(const char *text);
// Sends key presses as they are (from macro_compile(); a KEY_WAIT_MOD step
// pauses). Same errors as ble_keyboard_type(). The copy is wiped after.
esp_err_t ble_keyboard_send(const keystroke_t *keys, size_t count);
void ble_keyboard_cancel(void);  // stops typing and wipes the copy (a wipe hook)

// Called from the typing task when a job ends: `note` says how, for the
// screen ("Typed", "Not typed: no computer connected"...). Never the text.
typedef void (*ble_keyboard_done_cb_t)(const char *note);
void ble_keyboard_on_done(ble_keyboard_done_cb_t cb);

// The phone app asks to lock the Sticky (Tom, 2027-01-01). It can only lock, never
// unlock. Called from the Bluetooth task: return at once.
typedef void (*ble_keyboard_lock_cb_t)(void);
void ble_keyboard_on_lock(ble_keyboard_lock_cb_t cb);
// What the app shows: locked or not. Call at every change.
void ble_keyboard_tell_locked(bool locked);
// The phone's signal here in dBm, averaged over a few seconds; 0 = not connected.
int ble_keyboard_phone_signal(void);

// Phone Key (components/vault/pin_record.h). An id is a saved device's identity address:
// its type, then the 6 bytes as in ble_keyboard_hosts().
#define BLE_PHONES_MAX 4
typedef enum { BLE_PHONE_OK, BLE_PHONE_ABSENT, BLE_PHONE_NO_KEY, BLE_PHONE_OLD_APP } ble_phone_result_t;
typedef struct {
    uint8_t id[7];
    uint8_t question[16];
} ble_phone_question_t;
// Which devices are a key now: each app shows whether its phone is one. Call at the start
// and after every change.
void ble_keyboard_tell_keys(const uint8_t id[][7], int n);

// ---- A 2FA code scanned by the phone's camera ----
// While wanted, the app shows its Scan button and may send one text (otpauth://...); at any
// other time it is refused. `cb` runs on the Bluetooth task, with a text it must copy: the
// buffer is wiped when it returns. NULL: the owner left the scan page, no code is coming.
// Call ble_keyboard_end_scan() then, it tells the app. Returns how many devices with the app were told.
#define BLE_SCAN_MAX 512  // with the 0 at the end
typedef void (*ble_scan_cb_t)(const char *text);
int ble_keyboard_want_scan(ble_scan_cb_t cb);
void ble_keyboard_end_scan(void);  // Also: wipes what has arrived so far.
// Tells the app how it ended, after the callback: 0 = added, else why not (docs/BLUETOOTH.md).
void ble_keyboard_scan_result(uint8_t why);
// The connected devices that run the app. Returns how many.
int ble_keyboard_apps(uint8_t id[BLE_PHONES_MAX][7]);
// Asks each its question, as soon as it is connected; the first answer counts (*which).
// make: the phone may make its key now. Blocks up to timeout_ms; wipe the answer.
ble_phone_result_t ble_keyboard_phone_ask(const ble_phone_question_t *q, size_t n, bool make, uint32_t timeout_ms,
                                          size_t *which, uint8_t answer[16]);

// A security key held to the phone: passes `ask` (components/vault/include/key_msg.h, not secret) to every
// connected device with the app, also one that connects meanwhile, and waits for one answer. Returns its
// length; 0 = none in `ms`, *stop became true, or the owner tapped Cancel in the app. Wipe the answer.
#define BLE_RELAY_MAX 320  // the longest answer
size_t ble_keyboard_relay(const uint8_t *ask, size_t len, uint32_t ms, const volatile bool *stop, uint8_t *answer, size_t max);
// Then tell the app how it ended: 0 = nobody waits any more, 1 = it worked, 2 = it didn't.
void ble_keyboard_relay_over(uint8_t how);

// The phone app's test: logs the numbers so far; forgets which devices run it.
void ble_app_test_report(void);
void ble_app_test_reset(void);

keymap_t ble_keyboard_layout(void);
void ble_keyboard_set_layout(keymap_t map);

// Typing speed. A character is two key reports; the computer listens once per
// connection interval (usually 15 ms). Normal (the default) sends one report each
// time, Fast two, Fastest four; Slow one every 60 ms. The slower ones are a
// fallback, should letters ever go missing.
typedef enum {
    BLE_SPEED_SLOW = 0,  // about 8 characters a second
    BLE_SPEED_NORMAL,    // 33
    BLE_SPEED_FAST,      // 65
    BLE_SPEED_FASTEST,   // 130
    BLE_SPEED_COUNT,
} ble_speed_t;
ble_speed_t ble_keyboard_speed(void);
void ble_keyboard_set_speed(ble_speed_t speed);
const char *ble_keyboard_speed_name(ble_speed_t speed);

#ifdef __cplusplus
}
#endif

// Sticky Vault - the Bluetooth page and typing for the other pages.
// The page itself is generic (ui_bluetooth_screen.c); this fills it from
// the keyboard's state. Nothing typed is ever logged.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "bsp_sticky.h"
#include "esp_log.h"
#include "vault.h"
#include "app_bluetooth.h"
#include "ble_keyboard.h"
#include "esp_timer.h"
#include "kdbx.h"
#include "nvs.h"
#include "ui_screens.h"

static ui_button_cb_t s_back;
static char s_status[160];
static char s_passkey[16];
static char s_hosts[BLE_KEYBOARD_MAX_HOSTS][48];

// ------------------------------------------------ presence (2nd factor) ---
// The Bluetooth page's "PIN Unlock" key cycles three modes:
//   0 Anywhere
//   1 Near Device: the PIN opens the vault only while a saved device
//     (computer, tablet or phone paired on this page) is connected over a
//     secure link
//   2 Near Device + Auto Lock: also locks (sleeps) once no saved device has
//     been connected for PRESENCE_GONE_S while unlocked
// The master password always works (the way back in when the device is
// lost). Not secret; kept in NVS.

#define PRESENCE_NS "unlock"
#define PRESENCE_GONE_S 30  // grace for a computer that drops and reconnects
static int8_t s_presence = -1;  // -1 = not read yet
static int64_t s_notice_until;  // a short notice replaces the status until then
static const char *s_notice;
static int64_t s_last_seen;     // last time a saved device was connected

static int presence_mode(void)
{
    if (s_presence < 0) {
        uint8_t v = 0;
        nvs_handle_t nvs;
        if (nvs_open(PRESENCE_NS, NVS_READONLY, &nvs) == ESP_OK) {
            nvs_get_u8(nvs, "presence", &v);
            nvs_close(nvs);
        }
        s_presence = v <= 2 ? (int8_t)v : 0;
    }
    return s_presence;
}

bool app_presence_required(void)
{
    return presence_mode() >= 1;
}

bool app_presence_ok(void)
{
    ble_keyboard_status_t st;
    ble_keyboard_status(&st);
    return st.secure;
}

static void set_presence(int mode)
{
    nvs_handle_t nvs;
    if (nvs_open(PRESENCE_NS, NVS_READWRITE, &nvs) != ESP_OK) return;
    if (nvs_set_u8(nvs, "presence", (uint8_t)mode) == ESP_OK && nvs_commit(nvs) == ESP_OK) s_presence = (int8_t)mode;
    nvs_close(nvs);
    s_last_seen = esp_timer_get_time();
}

void app_presence_tick(void)
{
    const int64_t now = esp_timer_get_time();
    if (presence_mode() != 2 || !vault_is_unlocked() || app_presence_ok()) {
        s_last_seen = now;
        return;
    }
    if (now - s_last_seen >= PRESENCE_GONE_S * 1000000LL) {
        ESP_LOGI("presence", "no saved device for %d s: locking", PRESENCE_GONE_S);
        s_last_seen = now;
        bsp_secure_sleep();
    }
}

static void notice(const char *text)
{
    s_notice = text;
    s_notice_until = esp_timer_get_time() + 6 * 1000000LL;
}

static void toggle_presence(void)
{
    const int next = (presence_mode() + 1) % 3;
    if (next == 0) {
        set_presence(0);
        notice("The PIN now unlocks the Sticky anywhere.");
        return;
    }
    uint8_t addr[BLE_KEYBOARD_MAX_HOSTS][6];
    bool connected[BLE_KEYBOARD_MAX_HOSTS];
    if (ble_keyboard_hosts(addr, connected) == 0) {
        notice("Pair a computer or phone first: the PIN unlock will need it nearby.");
        return;
    }
    set_presence(next);
    notice(next == 1 ? "The PIN now unlocks only while a saved device is connected. The master password always works."
                     : "Also locks itself 30 s after your saved devices are all gone.");
}

static void fill_view(ui_bluetooth_view_t *v)
{
    ble_keyboard_status_t st;
    ble_keyboard_status(&st);
    uint8_t addr[BLE_KEYBOARD_MAX_HOSTS][6];
    bool connected[BLE_KEYBOARD_MAX_HOSTS] = {false};
    const int hosts = ble_keyboard_hosts(addr, connected);
    int connected_index = -1;
    for (int i = 0; i < hosts; i++) {
        snprintf(s_hosts[i], sizeof s_hosts[i], "Device %d\n%02X:%02X:%02X:%02X:%02X:%02X", i + 1, addr[i][0], addr[i][1], addr[i][2], addr[i][3], addr[i][4],
                 addr[i][5]);
        v->host[i] = s_hosts[i];
        v->host_connected[i] = connected[i];
        if (connected[i]) connected_index = i;
    }
    v->host_count = (size_t)hosts;

    v->passkey = NULL;
    if (!st.started) {
        snprintf(s_status, sizeof s_status, "Bluetooth did not start. Hold the AI button 3 seconds to restart.");
    } else if (st.pairing && st.passkey_shown) {
        snprintf(s_status, sizeof s_status, "On the computer, type this code (then Enter if it asks):");
        snprintf(s_passkey, sizeof s_passkey, "%03u %03u", (unsigned)(st.passkey / 1000 % 1000),
                 (unsigned)(st.passkey % 1000));
        v->passkey = s_passkey;
    } else if (st.just_paired && st.secure) {
        snprintf(s_status, sizeof s_status, "Paired. Passwords and codes can now be typed on this computer.");
    } else if (st.pairing && st.connected) {
        snprintf(s_status, sizeof s_status, "Connecting...");
    } else if (st.pairing) {
        snprintf(s_status, sizeof s_status,
                 "On the computer, open Bluetooth settings and add a device: \"Sticky Vault\". "
                 "Open for %u more seconds.",
                 (unsigned)((st.pairing_left_s + 9) / 10 * 10));
    } else if (st.secure) {
        snprintf(s_status, sizeof s_status, "Connected to device %d. Ready to type.", connected_index + 1);
    } else if (st.connected) {
        snprintf(s_status, sizeof s_status, "Connecting...");
    } else if (hosts > 0) {
        snprintf(s_status, sizeof s_status,
                 "Not connected. Turn on Bluetooth on a saved device, or pair a new one.");
    } else {
        snprintf(s_status, sizeof s_status,
                 "Pair a computer, and Sticky Vault can type passwords and 2FA codes into it like a keyboard.");
    }
    if (s_notice != NULL && esp_timer_get_time() < s_notice_until) {
        snprintf(s_status, sizeof s_status, "%s", s_notice);
    }
    v->status = s_status;
    v->presence = (uint8_t)presence_mode();
    v->pairing = st.pairing;
    v->layout = keymap_name(ble_keyboard_layout());
    v->slow = ble_keyboard_slow();
}

static void pair(void)
{
    ble_keyboard_status_t st;
    ble_keyboard_status(&st);
    ble_keyboard_pair(!st.pairing);
}

static void forget(size_t index)
{
    ble_keyboard_forget((int)index);
    uint8_t addr[BLE_KEYBOARD_MAX_HOSTS][6];
    bool connected[BLE_KEYBOARD_MAX_HOSTS];
    if (app_presence_required() && ble_keyboard_hosts(addr, connected) == 0) {
        set_presence(0);  // no saved device left to be near
        notice("No saved devices left, so the PIN now unlocks the Sticky anywhere.");
    }
}

static void next_layout(void)
{
    ble_keyboard_set_layout((keymap_t)((ble_keyboard_layout() + 1) % KEYMAP_COUNT));
}

static void toggle_speed(void)
{
    ble_keyboard_set_slow(!ble_keyboard_slow());
}

static void back(void)
{
    // Leaving the page closes an open pairing window.
    ble_keyboard_status_t st;
    ble_keyboard_status(&st);
    if (st.pairing) ble_keyboard_pair(false);
    if (s_back != NULL) s_back();
}

void app_bluetooth_show(ui_button_cb_t on_back)
{
    s_back = on_back;
    s_notice = NULL;
    static const ui_bluetooth_actions_t actions = {
        .view = fill_view,
        .pair = pair,
        .forget = forget,
        .next_layout = next_layout,
        .toggle_speed = toggle_speed,
        .toggle_presence = toggle_presence,
        .on_back = back,
    };
    ui_bluetooth_screen_show(&actions);
}

const char *app_type(const char *a, const char *b, const char *c, const char *d)
{
    const char *parts[4] = {a, b, c, d};
    size_t len = 0;
    for (int i = 0; i < 4; i++) len += parts[i] ? strlen(parts[i]) : 0;
    char *text = malloc(len + 1);
    if (text == NULL) return "Not enough memory";
    size_t at = 0;
    for (int i = 0; i < 4; i++) {
        const size_t n = parts[i] ? strlen(parts[i]) : 0;
        if (n > 0) memcpy(text + at, parts[i], n);
        at += n;
    }
    text[len] = 0;
    const esp_err_t err = ble_keyboard_type(text);
    kdbx_wipe(text, len);
    free(text);
    switch (err) {
    case ESP_OK:
        return "Typed";
    case ESP_ERR_INVALID_STATE:
        return "No computer connected";
    case ESP_ERR_NOT_SUPPORTED:
        return "Can't type it on this layout";
    case ESP_ERR_INVALID_SIZE:
        return "Still typing...";
    default:
        return "Nothing to type";
    }
}

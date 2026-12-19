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
#include "ble_nearby.h"
#include "ui_display.h"
#include "esp_timer.h"
#include "kdbx.h"
#include "nvs.h"
#include "ui_screens.h"

static ui_button_cb_t s_back;
static char s_status[256];
static char s_hosts[BLE_KEYBOARD_MAX_HOSTS][64];
static char s_layout_key[32];

// ------------------------------------------------------- device names ---
// Names for saved devices ("Work PC", "My Phone"), NVS namespace "btnames",
// keyed by the device's address (12 hex digits). Kept through updates like
// every other setting; removed when the device is forgotten.
#define NAME_NS   "btnames"
#define HOST_NAME_MAX  20

static void name_key(const uint8_t addr[6], char key[13])
{
    snprintf(key, 13, "%02x%02x%02x%02x%02x%02x", addr[0], addr[1], addr[2], addr[3], addr[4], addr[5]);
}

static bool name_get(const uint8_t addr[6], char *out, size_t len)
{
    nvs_handle_t nvs;
    out[0] = 0;
    if (nvs_open(NAME_NS, NVS_READONLY, &nvs) != ESP_OK) return false;
    char key[13];
    name_key(addr, key);
    size_t n = len;
    const bool ok = nvs_get_str(nvs, key, out, &n) == ESP_OK && out[0] != 0;
    nvs_close(nvs);
    if (!ok) out[0] = 0;
    return ok;
}

static void name_set(const uint8_t addr[6], const char *name)
{
    nvs_handle_t nvs;
    if (nvs_open(NAME_NS, NVS_READWRITE, &nvs) != ESP_OK) return;
    char key[13];
    name_key(addr, key);
    if (name != NULL && name[0]) {
        nvs_set_str(nvs, key, name);
    } else {
        nvs_erase_key(nvs, key);
    }
    nvs_commit(nvs);
    nvs_close(nvs);
}

// The device's name, or "Device N".
static void host_name(int index, const uint8_t addr[6], char *out, size_t len)
{
    if (!name_get(addr, out, len)) snprintf(out, len, "Device %d", index + 1);
}

// ------------------------------------------------ presence (2nd factor) ---
// The Nearby Devices page's "PIN Unlock" key cycles three modes:
//   0 Anywhere
//   1 Near Device: the PIN opens the vault only while one of the trusted
//     nearby devices (ble_nearby.h - e.g. the owner's phone in a pocket)
//     was heard in the last NEARBY_SEEN_S
//   2 Near Device + Auto Lock: also locks (sleeps) once none has been heard
//     for PRESENCE_GONE_S while unlocked
// Tom, 2026-12-16: the second factor is a device nearby (his phone), not
// the computer the Sticky types into. The master password always works
// (the way back in when the phone is lost). Not secret; kept in NVS.

#define PRESENCE_NS "unlock"
#define NEARBY_SEEN_S 30     // phones advertise every few seconds; some less in a pocket
#define PRESENCE_GONE_S 15   // auto lock after this long without them (Tom: lock soon after he walks away)
static int8_t s_presence = -1;  // -1 = not read yet
static int64_t s_notice_until;  // a short notice replaces the status until then
static const char *s_notice;
static bool s_nearby_open;      // the Nearby Devices page is shown (scan for it)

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
    // No trusted device = nothing to wait for (never a lock-out).
    return presence_mode() >= 1 && ble_nearby_count() > 0;
}

bool app_presence_ok(void)
{
    return ble_nearby_any_seen(NEARBY_SEEN_S);
}

static void set_presence(int mode)
{
    nvs_handle_t nvs;
    if (nvs_open(PRESENCE_NS, NVS_READWRITE, &nvs) != ESP_OK) return;
    if (nvs_set_u8(nvs, "presence", (uint8_t)mode) == ESP_OK && nvs_commit(nvs) == ESP_OK) s_presence = (int8_t)mode;
    nvs_close(nvs);
}

void app_presence_tick(void)
{
    // Listen only while it matters: unlock needs a listened-for device, or
    // the page shows them.
    ble_nearby_want_scan((app_presence_required() && ble_nearby_needs_scan()) || s_nearby_open);
    if (presence_mode() != 2 || !app_presence_required() || !vault_is_unlocked()) return;
    if (!ble_nearby_any_seen(PRESENCE_GONE_S)) {
        ESP_LOGI("presence", "no trusted device for %d s: locking", PRESENCE_GONE_S);
        bsp_secure_sleep();
    }
}

static void notice(const char *text)
{
    s_notice = text;
    s_notice_until = esp_timer_get_time() + 6 * 1000000LL;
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
        // A name alone, or "Device N" and the end of its address.
        if (!name_get(addr[i], s_hosts[i], sizeof s_hosts[i])) {
            snprintf(s_hosts[i], sizeof s_hosts[i], "Device %d\n(...%02X:%02X)", i + 1, addr[i][4], addr[i][5]);
        }
        v->host[i] = s_hosts[i];
        v->host_connected[i] = connected[i];
        if (connected[i]) connected_index = i;
    }
    v->host_count = (size_t)hosts;

    v->passkey = NULL;
    if (!st.started) {
        snprintf(s_status, sizeof s_status, "Bluetooth did not start. Hold the AI button 3 seconds to restart.");
    } else if (st.secure) {
        char name[HOST_NAME_MAX + 1] = "";
        if (connected_index >= 0) host_name(connected_index, addr[connected_index], name, sizeof name);
        snprintf(s_status, sizeof s_status, "Connected to %s. Ready to type.", name[0] ? name : "a saved computer");
    } else if (st.pair_refused_recently) {
        // Usually a computer that still has an old pairing (the Sticky was
        // erased, or it was forgotten here): it retries every few seconds.
        snprintf(s_status, sizeof s_status,
                 "A computer is trying to pair. To let it, tap Pair with Computer. If it keeps trying, remove "
                 "Sticky Vault from its Bluetooth devices first.");
    } else if (st.connected) {
        snprintf(s_status, sizeof s_status, "Connecting...");
    } else if (hosts > 0) {
        snprintf(s_status, sizeof s_status,
                 "Not connected. A saved computer connects by itself when its Bluetooth is on. To add another, "
                 "tap Pair with Computer.");
    } else {
        snprintf(s_status, sizeof s_status,
                 "Tap Pair with Computer to use the Sticky as a keyboard: it types passwords and 2FA codes for you.");
    }
    if (s_notice != NULL && esp_timer_get_time() < s_notice_until) {
        snprintf(s_status, sizeof s_status, "%s", s_notice);
    }
    v->status = s_status;
    v->list_heading = hosts == 0 ? "No saved computers" : "Saved computers: tap one to name it";
    snprintf(s_layout_key, sizeof s_layout_key, "Keyboard\n%s", keymap_name(ble_keyboard_layout()));
    // Fixed keys: each always does the same thing (Tom, 2026-12-17).
    v->key[0] = "Pair with\nComputer";
    v->key[1] = s_layout_key;
    v->key[2] = ble_keyboard_slow() ? "Typing\nSlow" : "Typing\nNormal";
    v->key[3] = "Nearby\nDevices";
}

// ------------------------------------------------------------ pairing ---
// Each step is its own page with fixed keys (ui_pair_wait_show), driven by
// the keyboard's state twice a second (v0.19.0; Tom, 2026-12-17: pairing
// must work like every other Bluetooth device, no typing, keys that never
// change meaning). Steps: Ready to pair -> the code (Yes, connect / No, don't connect) ->
// Finishing -> Paired / Not paired.

typedef enum { PAIR_COMPUTER, PAIR_PHONE_CONNECT, PAIR_PHONE_LISTEN } pair_kind_t;
typedef enum { STEP_READY, STEP_CODE, STEP_TYPE_THERE, STEP_FINISHING, STEP_RESULT } pair_step_t;
static pair_kind_t s_kind;
static pair_step_t s_step;
static char s_pair_heading[24];
static char s_pair_body[400];
static void pair_poll(void);
static void show_nearby(void);

static const char *other(void)
{
    return s_kind == PAIR_COMPUTER ? "computer" : "phone";
}

static void pair_leave(void)
{
    if (s_kind == PAIR_COMPUTER) {
        app_bluetooth_show(s_back);
    } else {
        show_nearby();
    }
}

static void pair_cancel(void)
{
    ble_keyboard_status_t st;
    ble_keyboard_status(&st);
    if (st.pairing) {
        if (s_kind == PAIR_COMPUTER) {
            ble_keyboard_pair(false);
        } else {
            ble_keyboard_pair_nearby(false, false);
        }
    }
    pair_leave();
}

static void ready_body(unsigned left_s)
{
    if (s_kind == PAIR_COMPUTER) {
        snprintf(s_pair_body, sizeof s_pair_body,
                 "On your computer, open Bluetooth settings, choose Add device, then Bluetooth, and click "
                 "Sticky Vault.\n\nPairing mode ends in %u seconds.", left_s);
    } else {
        snprintf(s_pair_body, sizeof s_pair_body,
                 "On your phone, open Bluetooth settings, tap Pair new device, and tap Sticky Vault.\n\n"
                 "Pairing mode ends in %u seconds.", left_s);
    }
}

static void start_pair(pair_kind_t kind)
{
    s_kind = kind;
    s_step = STEP_READY;
    if (kind != PAIR_COMPUTER && ble_nearby_count() >= BLE_NEARBY_MAX) {
        notice("The list is full: forget a device first.");
        show_nearby();
        return;
    }
    const esp_err_t err = kind == PAIR_COMPUTER ? ble_keyboard_pair(true)
                                                : ble_keyboard_pair_nearby(true, kind == PAIR_PHONE_CONNECT);
    if (err != ESP_OK) {
        ui_pair_wait_show("Pair with Computer", "Bluetooth is off",
                          "Bluetooth did not start. Hold the AI button 3 seconds to restart the Sticky.", "Done",
                          pair_leave, NULL, NULL, NULL);
        return;
    }
    ready_body(BLE_KEYBOARD_PAIR_SECONDS);
    ui_pair_wait_show(kind == PAIR_COMPUTER ? "Pair with Computer" : "Add a Phone", "Ready to pair", s_pair_body,
                      "Cancel", pair_cancel, NULL, NULL, pair_poll);
}

static void pair_computer(void)
{
    start_pair(PAIR_COMPUTER);
}

static void try_again(void)
{
    start_pair(s_kind);
}

static void answer_yes(void)
{
    ble_keyboard_answer_code(true);
    pair_poll();
}

static void answer_no(void)
{
    ble_keyboard_answer_code(false);
    pair_poll();
}

static void show_result(const ble_keyboard_status_t *st)
{
    s_step = STEP_RESULT;
    const char *heading = "Not paired";
    bool ok = false;
    switch (st->pair_result) {
    case BLE_PAIR_OK:
        ok = true;
        if (s_kind == PAIR_COMPUTER) {
            heading = "Paired";  // and nothing more (Tom, 2026-12-17)
            s_pair_body[0] = 0;
        } else if (st->nearby_full) {
            ok = false;
            snprintf(s_pair_body, sizeof s_pair_body, "The trusted list is full: forget a device first.");
        } else if (s_kind == PAIR_PHONE_CONNECT) {
            heading = "Phone added";
            snprintf(s_pair_body, sizeof s_pair_body,
                     "Your phone stays connected and is never typed to. If its own on-screen keyboard went away, "
                     "turn on Settings > System > Keyboard > Physical keyboard > Use on-screen keyboard.");
        } else {
            heading = "Phone added";
            snprintf(s_pair_body, sizeof s_pair_body,
                     "Now on the phone, open Bluetooth settings and tap Forget for Sticky Vault. The Sticky only "
                     "listens for your phone and never connects to it.");
        }
        break;
    case BLE_PAIR_WRONG_PIN:
        snprintf(s_pair_body, sizeof s_pair_body, "The codes were not the same, so nothing was paired.");
        break;
    case BLE_PAIR_TIMEOUT:
        snprintf(s_pair_body, sizeof s_pair_body,
                 "The code was not confirmed on both the %s and the Sticky within 30 seconds.", other());
        break;
    case BLE_PAIR_NO_CODE:
        snprintf(s_pair_body, sizeof s_pair_body,
                 "The %s tried to pair without a code, which isn't safe for passwords. Remove Sticky Vault from "
                 "its Bluetooth devices if it is listed there, then try again.", other());
        break;
    case BLE_PAIR_NOTHING:
        heading = "Pairing mode ended";
        snprintf(s_pair_body, sizeof s_pair_body, "No %s tried to pair in %d seconds.", other(),
                 BLE_KEYBOARD_PAIR_SECONDS);
        break;
    default:
        snprintf(s_pair_body, sizeof s_pair_body,
                 "The %s stopped the pairing. If it already lists Sticky Vault, remove it there, then try again.",
                 other());
        break;
    }
    snprintf(s_pair_heading, sizeof s_pair_heading, "%s", heading);
    if (ok) {
        ui_pair_wait_show(s_kind == PAIR_COMPUTER ? "Pair with Computer" : "Add a Phone", s_pair_heading, s_pair_body,
                          "Done", pair_leave, NULL, NULL, NULL);
    } else {
        ui_pair_wait_show(s_kind == PAIR_COMPUTER ? "Pair with Computer" : "Add a Phone", s_pair_heading, s_pair_body,
                          "Done", pair_leave, "Try Again", try_again, NULL);
    }
}

static void pair_poll(void)
{
    ble_keyboard_status_t st;
    ble_keyboard_status(&st);
    const char *title = s_kind == PAIR_COMPUTER ? "Pair with Computer" : "Add a Phone";
    if (s_step == STEP_RESULT) return;
    if (st.pair_result != BLE_PAIR_NONE || !st.pairing) {
        show_result(&st);
    } else if (st.code_kind == BLE_CODE_COMPARE && !st.code_answered && s_step != STEP_CODE) {
        s_step = STEP_CODE;
        snprintf(s_pair_heading, sizeof s_pair_heading, "%03u %03u", (unsigned)(st.code / 1000),
                 (unsigned)(st.code % 1000));
        // Tom's wording (2026-12-17). The code alone, big and centred.
        snprintf(s_pair_body, sizeof s_pair_body, "Does this code match the one on the %s?", other());
        ui_pair_code_show(title, s_pair_heading, s_pair_body, "Yes, connect", answer_yes, "No, don't connect",
                          answer_no, pair_poll);
    } else if (st.code_kind == BLE_CODE_TYPE_THERE && s_step != STEP_TYPE_THERE) {
        s_step = STEP_TYPE_THERE;
        snprintf(s_pair_heading, sizeof s_pair_heading, "%03u %03u", (unsigned)(st.code / 1000),
                 (unsigned)(st.code % 1000));
        // One side confirms (Tom, 2026-12-19): the code is typed on the
        // computer; nothing to tap here. Big and centred like the compare page.
        snprintf(s_pair_body, sizeof s_pair_body, "Type this code on the %s, then press Enter.", other());
        ui_pair_code_show(title, s_pair_heading, s_pair_body, NULL, NULL, "Cancel", pair_cancel, pair_poll);
    } else if (st.code_answered && st.code_kind == BLE_CODE_COMPARE && s_step != STEP_FINISHING) {
        s_step = STEP_FINISHING;
        snprintf(s_pair_body, sizeof s_pair_body,
                 "If the %s still shows the code, click Connect (or Pair) on it.", other());
        ui_pair_wait_show(title, "Pairing...", s_pair_body, "Cancel", pair_cancel, NULL, NULL, pair_poll);
    } else if (s_step == STEP_READY) {
        ready_body((st.pairing_left_s + 9) / 10 * 10);  // whole tens: a refresh every 10 s at most
        ui_pair_wait_set(NULL, s_pair_body);
    }
}

static uint8_t s_rename_addr[6];
static bool s_renaming;

static void rename_done(const char *text)
{
    // Printable ASCII, trimmed, HOST_NAME_MAX characters at most.
    char name[HOST_NAME_MAX + 1];
    size_t n = 0;
    while (*text == ' ') text++;
    for (; *text && n < HOST_NAME_MAX; text++) {
        if (*text >= 0x20 && *text <= 0x7E) name[n++] = *text;
    }
    while (n > 0 && name[n - 1] == ' ') n--;
    name[n] = 0;
    if (s_renaming) name_set(s_rename_addr, name);
    s_renaming = false;
    app_bluetooth_show(s_back);
}

static void rename_cancel(void)
{
    s_renaming = false;
    app_bluetooth_show(s_back);
}

static void rename_host(size_t index)
{
    uint8_t addr[BLE_KEYBOARD_MAX_HOSTS][6];
    bool connected[BLE_KEYBOARD_MAX_HOSTS];
    if ((int)index >= ble_keyboard_hosts(addr, connected)) return;
    memcpy(s_rename_addr, addr[index], 6);
    s_renaming = true;
    char current[HOST_NAME_MAX + 1];
    host_name((int)index, addr[index], current, sizeof current);
    char prompt[96];
    snprintf(prompt, sizeof prompt, "A name for \"%s\", e.g. Work PC or My Phone (up to %d letters)", current,
             HOST_NAME_MAX);
    ui_text_entry_show("Name This Device", prompt, false, rename_done, rename_cancel);
}

static void forget(size_t index)
{
    uint8_t addr[BLE_KEYBOARD_MAX_HOSTS][6];
    bool connected[BLE_KEYBOARD_MAX_HOSTS];
    if ((int)index < ble_keyboard_hosts(addr, connected)) name_set(addr[index], NULL);
    ble_keyboard_forget((int)index);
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
    if (s_back != NULL) s_back();
}

void app_bluetooth_show(ui_button_cb_t on_back)
{
    s_back = on_back;
    s_notice = NULL;
    s_nearby_open = false;
    static const ui_bluetooth_actions_t actions = {
        .title = "Bluetooth",
        .view = fill_view,
        .key = {pair_computer, next_layout, toggle_speed, show_nearby},
        .forget = forget,
        .rename = rename_host,
        .back_label = "Home",
        .on_back = back,
    };
    ui_bluetooth_screen_show(&actions);
}

// ----------------------------------------------------- nearby devices ---
// Trusted devices whose presence the PIN needs (ble_nearby.h): add a phone
// by pairing it once, or pick a fixed-address device from a scan.

static char s_near[BLE_NEARBY_MAX][64];
static char s_near_status[200];
static char s_found_title[BLE_NEARBY_FOUND_MAX][BLE_NEARBY_NAME_MAX + 1];
static char s_found_detail[BLE_NEARBY_FOUND_MAX][40];
static ble_nearby_found_t s_found[BLE_NEARBY_FOUND_MAX];
static int s_found_count;
static int s_near_rename = -1;

static void ago(int32_t s, char *out, size_t len)
{
    if (s < 0) {
        snprintf(out, len, "Not heard yet");
    } else if (s <= NEARBY_SEEN_S) {
        snprintf(out, len, "Near now");
    } else if (s < 60) {
        // Not to the second: each change would be an e-paper refresh.
        snprintf(out, len, "Heard under a minute ago");
    } else if (s < 2 * 3600) {
        snprintf(out, len, "Heard %d min ago", (int)(s / 60));
    } else {
        snprintf(out, len, "Heard %d h ago", (int)(s / 3600));
    }
}

static void fill_nearby(ui_bluetooth_view_t *v)
{
    ble_keyboard_status_t st;
    ble_keyboard_status(&st);
    const int n = ble_nearby_count();
    for (int i = 0; i < n && i < UI_BT_MAX_HOSTS; i++) {
        ble_nearby_info_t info;
        if (!ble_nearby_get(i, &info)) continue;
        char when[32];
        if (info.linked) {
            snprintf(when, sizeof when, info.connected ? "Connected" : "Not connected");
        } else {
            ago(info.seen_ago_s, when, sizeof when);
        }
        snprintf(s_near[i], sizeof s_near[i], "%s\n%s", info.name, when);
        v->host[i] = s_near[i];
        v->host_connected[i] =
            info.linked ? info.connected : info.seen_ago_s >= 0 && info.seen_ago_s <= NEARBY_SEEN_S;
    }
    v->host_count = (size_t)(n < UI_BT_MAX_HOSTS ? n : UI_BT_MAX_HOSTS);
    v->list_heading = n == 0 ? "No trusted devices yet" : "Trusted devices: tap one to name it";

    v->passkey = NULL;
    const int mode = presence_mode();
    if (mode == 0 || n == 0) {
        snprintf(s_near_status, sizeof s_near_status,
                 n == 0 ? "Add your phone or a tag, then the PIN can unlock the Sticky only while it is nearby."
                        : "The PIN unlocks the Sticky anywhere. Tap PIN Unlock to need a trusted device nearby.");
    } else {
        snprintf(s_near_status, sizeof s_near_status, "%s The master password always works.",
                 mode == 1 ? "The PIN works only while a trusted device is nearby."
                           : "The PIN works only while a trusted device is nearby. The Sticky locks itself "
                             "15 s after they all go quiet.");
    }
    if (s_notice != NULL && esp_timer_get_time() < s_notice_until) {
        snprintf(s_near_status, sizeof s_near_status, "%s", s_notice);
    }
    v->status = s_near_status;
    static const char *const modes[] = {"PIN Unlock\nAnywhere", "PIN Unlock\nNear Device", "Near Device\n+ Auto Lock"};
    // v0.20.0: one Bluetooth link (the computer's), so phones are listened
    // for; Connect Phone (a second link) is paused.
    v->key[0] = "Add a\nPhone";
    v->key[1] = "Add From\nScan";
    v->key[2] = modes[mode];
    v->key[3] = NULL;
}

// Add a Phone: pairs once for its address key, then only its signal is
// listened for (Connect Phone, a second link, is paused in v0.20.0).
static void listen_phone(void)
{
    start_pair(PAIR_PHONE_LISTEN);
}

static void toggle_presence(void)
{
    const int next = (presence_mode() + 1) % 3;
    if (next != 0 && ble_nearby_count() == 0) {
        notice("Add a trusted device first: the PIN unlock will need it nearby.");
        return;
    }
    set_presence(next);
    notice(next == 0   ? "The PIN now unlocks the Sticky anywhere."
           : next == 1 ? "The PIN now unlocks only while a trusted device is nearby. The master password always works."
                       : "Also locks itself 15 s after your trusted devices all go quiet.");
}

static void found_item(size_t i, const char **title, const char **detail)
{
    *title = s_found_title[i];
    *detail = s_found_detail[i];
}

static void found_pick(size_t i)
{
    if ((int)i >= s_found_count) return;
    const ble_nearby_found_t *f = &s_found[i];
    const esp_err_t err = ble_nearby_add(f->addr, f->addr_type, NULL, f->name[0] ? f->name : "Device", false);
    notice(err == ESP_OK ? "Added. Tap it to give it a name." : "The list is full: forget a device first.");
    show_nearby();
}

static void add_from_scan(void)
{
    s_found_count = ble_nearby_found(s_found, BLE_NEARBY_FOUND_MAX);
    for (int i = 0; i < s_found_count; i++) {
        const ble_nearby_found_t *f = &s_found[i];
        snprintf(s_found_title[i], sizeof s_found_title[i], "%s", f->name[0] ? f->name : "Unnamed device");
        snprintf(s_found_detail[i], sizeof s_found_detail[i], "Signal %s  (...%02X:%02X)",
                 f->rssi >= -60 ? "strong" : f->rssi >= -80 ? "medium" : "weak", f->addr[1], f->addr[0]);
    }
    ui_list_screen_show("Add From Scan", (size_t)s_found_count, 0, found_item, found_pick, show_nearby,
                        "Nothing with a fixed address heard yet. Watches, fitness bands and tags often have one; "
                        "phones change theirs, so add a phone with Add a Phone. Wait a few seconds and try again.");
}

static void near_forget(size_t index)
{
    ble_nearby_forget((int)index);
    if (ble_nearby_count() == 0 && presence_mode() != 0) {
        set_presence(0);
        notice("No trusted devices left, so the PIN now unlocks the Sticky anywhere.");
    }
}

static void near_rename_done(const char *text)
{
    char name[BLE_NEARBY_NAME_MAX + 1];
    size_t n = 0;
    while (*text == ' ') text++;
    for (; *text && n < BLE_NEARBY_NAME_MAX; text++) {
        if (*text >= 0x20 && *text <= 0x7E) name[n++] = *text;
    }
    while (n > 0 && name[n - 1] == ' ') n--;
    name[n] = 0;
    if (s_near_rename >= 0 && n > 0) ble_nearby_rename(s_near_rename, name);
    s_near_rename = -1;
    show_nearby();
}

static void near_rename(size_t index)
{
    ble_nearby_info_t info;
    if (!ble_nearby_get((int)index, &info)) return;
    s_near_rename = (int)index;
    char prompt[96];
    snprintf(prompt, sizeof prompt, "A name for \"%s\", e.g. My Phone or My Watch (up to %d letters)", info.name,
             BLE_NEARBY_NAME_MAX);
    ui_text_entry_show("Name This Device", prompt, false, near_rename_done, show_nearby);
}

static void near_back(void)
{
    app_bluetooth_show(s_back);
}

static void show_nearby(void)
{
    s_nearby_open = true;
    ble_nearby_want_scan(true);
    static const ui_bluetooth_actions_t actions = {
        .title = "Nearby Devices",
        .view = fill_nearby,
        .key = {listen_phone, add_from_scan, toggle_presence, NULL},
        .forget = near_forget,
        .rename = near_rename,
        .back_label = "Back",
        .on_back = near_back,
    };
    ui_bluetooth_screen_show(&actions);
}

// The typing task's result, on whichever typing screen is up (each setter
// does nothing unless its screen exists).
void app_type_done(const char *note)
{
    ui_lock();
    ui_entry_screen_set_note(note);
    ui_totp_screen_set_note(note);
    ui_generator_screen_set_note(note);
    ui_macro_screen_set_note(note);
    ui_unlock();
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
        return "Typing...";
    case ESP_ERR_NOT_FINISHED:
        return "Types when the computer connects";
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

// Sticky Vault - the Connections page and typing for the other pages.
// The page itself is generic (ui_bluetooth_screen.c); this fills it from
// the keyboard's state. Nothing typed is ever logged.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "app_bluetooth.h"
#include "ble_keyboard.h"
#include "ui_display.h"
#include "vault.h"
#include "kdbx.h"
#include "nvs.h"
#include "ui_screens.h"

static ui_button_cb_t s_back;
static const char *s_back_label = "Home";
static void show_again(void);
static char s_status[256];
static char s_hosts[BLE_KEYBOARD_MAX_HOSTS][64];
static char s_layout_key[32];

// ------------------------------------------------------- device names ---
// Names for saved devices ("Work PC"), NVS namespace "btnames",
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

void app_device_name(const uint8_t addr[6], char *out, size_t len)
{
    uint8_t all[BLE_KEYBOARD_MAX_HOSTS][6];
    int chosen, index = 0;
    const int n = ble_keyboard_hosts(all, &chosen);
    for (int i = 0; i < n; i++) {
        if (memcmp(all[i], addr, 6) == 0) index = i;
    }
    host_name(index, addr, out, len);
}

// The chosen device's name, for the title bar and the notes.
static const char *target_name(void)
{
    static char name[HOST_NAME_MAX + 1];
    uint8_t addr[BLE_KEYBOARD_MAX_HOSTS][6];
    int chosen;
    ble_keyboard_hosts(addr, &chosen);
    if (chosen < 0) return "No device";
    host_name(chosen, addr[chosen], name, sizeof name);
    return name;
}

static void fill_view(ui_bluetooth_view_t *v)
{
    ble_keyboard_status_t st;
    ble_keyboard_status(&st);
    uint8_t addr[BLE_KEYBOARD_MAX_HOSTS][6];
    int chosen;
    const int hosts = ble_keyboard_hosts(addr, &chosen);
    for (int i = 0; i < hosts; i++) {
        // A name alone, or "Device N" and the end of its address.
        if (!name_get(addr[i], s_hosts[i], sizeof s_hosts[i])) {
            snprintf(s_hosts[i], sizeof s_hosts[i], "Device %d (...%02X:%02X)", i + 1, addr[i][4], addr[i][5]);
        }
        v->host[i] = s_hosts[i];
    }
    v->host_count = (size_t)hosts;
    v->chosen = chosen;
    v->chosen_state = st.secure ? "Connected" : st.connected ? "Connecting..." : "Not connected";

    if (!st.started) {
        snprintf(s_status, sizeof s_status, "Bluetooth did not start. Hold the AI button 3 seconds to restart.");
    } else if (st.pair_refused_recently) {
        // Usually a device that still has an old pairing (the Sticky was
        // erased, or it was forgotten here): it retries every few seconds.
        snprintf(s_status, sizeof s_status,
                 "A device is trying to pair. To let it, tap Pair New Device. If it keeps trying, remove "
                 "Sticky Vault from its Bluetooth devices first.");
    } else if (hosts == 0) {
        snprintf(s_status, sizeof s_status,
                 "Tap Pair New Device to use the Sticky as a keyboard for a computer, phone or tablet.");
    } else if (chosen < 0) {
        snprintf(s_status, sizeof s_status, "Tap the device the Sticky should type on.");
    } else if (st.secure) {
        snprintf(s_status, sizeof s_status, "Typing goes to %s. Tap another device to switch.", s_hosts[chosen]);
    } else {
        snprintf(s_status, sizeof s_status,
                 "Waiting for %s. It connects by itself when it is near and its Bluetooth is on.", s_hosts[chosen]);
    }
    v->status = s_status;
    snprintf(s_layout_key, sizeof s_layout_key, "Keyboard\n%s", keymap_name(ble_keyboard_layout()));
    // Fixed keys: each always does the same thing (Tom, 2026-12-17).
    v->key[0] = "Pair New\nDevice";
    v->key[1] = s_layout_key;
    v->key[2] = "Typing\nSettings";
}

// ------------------------------------------------------------ pairing ---
// Each step is its own page with fixed keys, driven by the keyboard's state
// twice a second. Ready to pair -> the computer shows a code, the owner types
// it here (Tom, 2026-12-31: whoever holds the Sticky makes the connection;
// nothing to confirm on the computer) -> Pairing... -> Paired / Not paired.

#define PAIR_TITLE "Pair New Device"

typedef enum { STEP_READY, STEP_CODE, STEP_FINISHING, STEP_RESULT } pair_step_t;
static pair_step_t s_step;
static char s_pair_body[400];
static void pair_poll(void);

static void pair_leave(void)
{
    show_again();
}

static void pair_cancel(void)
{
    ble_keyboard_status_t st;
    ble_keyboard_status(&st);
    if (st.pairing) ble_keyboard_pair(false);
    pair_leave();
}

static void ready_body(unsigned left_s)
{
    snprintf(s_pair_body, sizeof s_pair_body,
             "On the computer, phone or tablet, open Bluetooth settings, add a new device and choose "
             "Sticky Vault. It then shows a code to type here.\n\nPairing mode ends in %u seconds.", left_s);
}

static void pair_computer(void)
{
    s_step = STEP_READY;
    if (ble_keyboard_pair(true) != ESP_OK) {
        ui_pair_wait_show(PAIR_TITLE, "Bluetooth is off",
                          "Bluetooth did not start. Hold the AI button 3 seconds to restart the Sticky.", "Done",
                          pair_leave, NULL, NULL, NULL);
        return;
    }
    ready_body(BLE_KEYBOARD_PAIR_SECONDS);
    ui_pair_wait_show(PAIR_TITLE, "Ready to pair", s_pair_body, "Cancel", pair_cancel, NULL, NULL, pair_poll);
}

static void code_typed(uint32_t code)
{
    ble_keyboard_enter_code(code);
    pair_poll();  // "Pairing...", or why not
}

static void show_result(const ble_keyboard_status_t *st)
{
    s_step = STEP_RESULT;
    const char *heading = "Not paired";
    const char *body;
    switch (st->pair_result) {
    case BLE_PAIR_OK:
        // Just that (Tom, 2026-12-17).
        ui_pair_wait_show(PAIR_TITLE, "Paired", "", "Done", pair_leave, NULL, NULL, NULL);
        return;
    case BLE_PAIR_WRONG_PIN:
        body = "That was not the code on the other device, so nothing was paired. Each try gets a new code.";
        break;
    case BLE_PAIR_TIMEOUT:
        body = "The code was not typed in time. The other device waits about 30 seconds.";
        break;
    case BLE_PAIR_NO_CODE:
        body = "The device tried to pair without a code, which isn't safe for passwords. If it already lists "
               "Sticky Vault, remove it there, then try again.";
        break;
    case BLE_PAIR_NOTHING:
        heading = "Pairing mode ended";
        body = "No device tried to pair.";
        break;
    default:
        body = "The other device stopped the pairing. If it already lists Sticky Vault, remove it there, then try "
               "again.";
        break;
    }
    ui_pair_wait_show(PAIR_TITLE, heading, body, "Done", pair_leave, "Try Again", pair_computer, NULL);
}

static void pair_poll(void)
{
    ble_keyboard_status_t st;
    ble_keyboard_status(&st);
    if (s_step == STEP_RESULT) return;
    if (st.pair_result != BLE_PAIR_NONE || !st.pairing) {
        show_result(&st);
    } else if (st.code_wanted && !st.code_sent) {
        if (s_step == STEP_CODE) return;
        s_step = STEP_CODE;
        ui_pair_pin_show(PAIR_TITLE, "Type the code the other device shows", code_typed, pair_cancel, pair_poll);
    } else if (st.code_sent) {
        if (s_step == STEP_FINISHING) return;
        s_step = STEP_FINISHING;
        ui_pair_wait_show(PAIR_TITLE, "Pairing...", "", "Cancel", pair_cancel, NULL, NULL, pair_poll);
    } else if (s_step == STEP_READY) {
        ready_body((st.pairing_left_s + 9) / 10 * 10);  // whole tens: a refresh every 10 s at most
        ui_pair_wait_set(NULL, s_pair_body);
    }
}

// -------------------------------------------------------- one device ---

static uint8_t s_edit_addr[6];  // by address: the list may change meanwhile

static int edit_index(void)
{
    uint8_t addr[BLE_KEYBOARD_MAX_HOSTS][6];
    int chosen;
    const int hosts = ble_keyboard_hosts(addr, &chosen);
    for (int i = 0; i < hosts; i++) {
        if (memcmp(addr[i], s_edit_addr, 6) == 0) return i;
    }
    return -1;
}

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
    if (edit_index() >= 0) name_set(s_edit_addr, name);
    show_again();
}

static bool is_phone_key(const uint8_t addr[6])
{
    uint8_t id[VAULT_PHONES_MAX][7];
    const int n = vault_phones(id);
    for (int i = 0; i < n; i++) {
        if (memcmp(id[i] + 1, addr, 6) == 0) return true;
    }
    return false;
}

static void pick_edit(size_t what)
{
    const int i = edit_index();
    if (i < 0) {
        show_again();
    } else if (what == 0) {
        char current[HOST_NAME_MAX + 1], prompt[96];
        host_name(i, s_edit_addr, current, sizeof current);
        snprintf(prompt, sizeof prompt, "A name for \"%s\", e.g. Work PC (up to %d letters)", current,
                 HOST_NAME_MAX);
        ui_text_entry_show("Name This Device", prompt, false, rename_done, show_again);
    } else if (is_phone_key(s_edit_addr)) {
        ui_message_screen_show("Phone Key", "This device is half of the key to your vault.\n\nFirst turn the Phone Key off: "
                               "Home, Lock Settings, Unlock With.", "Back", show_again);
    } else {
        ble_keyboard_forget(i);
        name_set(s_edit_addr, NULL);
        show_again();
    }
}

static void edit_host(size_t index)
{
    static const char *const labels[] = {"Rename", "Forget This Device"};
    uint8_t addr[BLE_KEYBOARD_MAX_HOSTS][6];
    int chosen;
    if ((int)index >= ble_keyboard_hosts(addr, &chosen)) return;
    memcpy(s_edit_addr, addr[index], 6);
    char title[HOST_NAME_MAX + 1];
    host_name((int)index, addr[index], title, sizeof title);
    ui_choice_screen_show(title, labels, 2, SIZE_MAX, pick_edit, show_again);
}

static void choose_host(size_t index)
{
    ble_keyboard_choose((int)index);
}

static void pick_layout(size_t index)
{
    ble_keyboard_set_layout((keymap_t)index);
    show_again();
}

static void choose_layout(void)
{
    const char *labels[KEYMAP_COUNT];
    for (int i = 0; i < KEYMAP_COUNT; i++) labels[i] = keymap_name((keymap_t)i);
    ui_choice_screen_show("The Device's Keyboard", labels, KEYMAP_COUNT, (size_t)ble_keyboard_layout(),
                          pick_layout, show_again);
}

// What to press after a user name, a password (also New Password) and a 2FA
// code (Tom, 2026-12-31).
typedef enum { AFTER_TAB = 0, AFTER_ENTER, AFTER_NOTHING, AFTER_COUNT } after_t;
#define AFTER_NS "typing"
static uint8_t s_after_user = AFTER_TAB, s_after_password = AFTER_ENTER, s_after_code = AFTER_NOTHING;
static const char *const k_after[AFTER_COUNT] = {"Tab", "Enter", "Nothing"};

static void load_after(void)
{
    static bool loaded;
    nvs_handle_t nvs;
    if (loaded) return;
    loaded = true;
    if (nvs_open(AFTER_NS, NVS_READONLY, &nvs) != ESP_OK) return;
    uint8_t v;
    if (nvs_get_u8(nvs, "after_user", &v) == ESP_OK && v < AFTER_COUNT) s_after_user = v;
    if (nvs_get_u8(nvs, "after_pass", &v) == ESP_OK && (v == AFTER_ENTER || v == AFTER_NOTHING)) s_after_password = v;
    if (nvs_get_u8(nvs, "after_code", &v) == ESP_OK && v < AFTER_COUNT) s_after_code = v;
    nvs_close(nvs);
}

static void save_after(const char *key, uint8_t v)
{
    nvs_handle_t nvs;
    if (nvs_open(AFTER_NS, NVS_READWRITE, &nvs) != ESP_OK) return;
    if (nvs_set_u8(nvs, key, v) == ESP_OK) nvs_commit(nvs);
    nvs_close(nvs);
}

static void show_typing(void);

static void pick_speed(size_t index)
{
    ble_keyboard_set_speed((ble_speed_t)index);
    show_typing();
}

static void pick_after_user(size_t index)
{
    s_after_user = (uint8_t)index;
    save_after("after_user", s_after_user);
    show_typing();
}

static void pick_after_password(size_t index)
{
    s_after_password = index == 0 ? AFTER_ENTER : AFTER_NOTHING;
    save_after("after_pass", s_after_password);
    show_typing();
}

static void pick_after_code(size_t index)
{
    s_after_code = (uint8_t)index;
    save_after("after_code", s_after_code);
    show_typing();
}

static void choose_speed(void)
{
    // About how many characters a second, at the usual 15 ms interval.
    static const char *const labels[BLE_SPEED_COUNT] = {
        "Slow: 8 characters a second", "Normal: 33 a second", "Fast: 65 a second", "Fastest: 130 a second"};
    ui_choice_screen_show("Typing Speed", labels, BLE_SPEED_COUNT, (size_t)ble_keyboard_speed(), pick_speed,
                          show_typing);
}

static void pick_typing(size_t index)
{
    if (index == 0) {
        choose_speed();
    } else if (index == 1) {
        ui_choice_screen_show("After the User Name, Press", k_after, AFTER_COUNT, s_after_user, pick_after_user,
                              show_typing);
    } else if (index == 3) {
        ui_choice_screen_show("After a 2FA Code, Press", k_after, AFTER_COUNT, s_after_code, pick_after_code,
                              show_typing);
    } else {
        ui_choice_screen_show("After the Password, Press", &k_after[AFTER_ENTER], 2, s_after_password - AFTER_ENTER,
                              pick_after_password, show_typing);
    }
}

static void show_typing(void)
{
    load_after();
    char text[4][40];
    snprintf(text[0], sizeof text[0], "Speed: %s", ble_keyboard_speed_name(ble_keyboard_speed()));
    snprintf(text[1], sizeof text[1], "After the user name: %s", k_after[s_after_user]);
    snprintf(text[2], sizeof text[2], "After the password: %s", k_after[s_after_password]);
    snprintf(text[3], sizeof text[3], "After a 2FA code: %s", k_after[s_after_code]);
    const char *const labels[4] = {text[0], text[1], text[2], text[3]};
    ui_choice_screen_show("Typing Settings", labels, 4, SIZE_MAX, pick_typing, show_again);
}

static void back(void)
{
    if (s_back != NULL) s_back();
}

static void show_again(void)
{
    const ui_bluetooth_actions_t actions = {
        .title = "Connections",
        .view = fill_view,
        .key = {pair_computer, choose_layout, show_typing},
        .choose = choose_host,
        .edit = edit_host,
        .back_label = s_back_label,
        .on_back = back,
    };
    ui_bluetooth_screen_show(&actions);
}

void app_bluetooth_show(ui_button_cb_t on_back)
{
    s_back = on_back;
    s_back_label = "Home";
    show_again();
}

// From the device's name on a typing page, and back to that page.
static ui_button_cb_t s_typing_page;

static void target_tapped(void)
{
    if (s_typing_page == NULL) return;
    s_back = s_typing_page;
    s_back_label = "Back";
    show_again();
}

void app_typing_page(ui_button_cb_t show)
{
    s_typing_page = show;
    ui_set_target_key(target_name, target_tapped);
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

const char *app_type_note(esp_err_t err)
{
    static char waiting[40];
    switch (err) {
    case ESP_OK:
        return "Typing...";
    case ESP_ERR_NOT_FINISHED:
        snprintf(waiting, sizeof waiting, "Waiting for %s", target_name());
        return waiting;
    case ESP_ERR_INVALID_STATE:
        return "No device chosen";
    case ESP_ERR_NOT_SUPPORTED:
        return "Can't type it on this layout";
    case ESP_ERR_INVALID_SIZE:
        return "Still typing...";
    case ESP_ERR_NO_MEM:
        return "Not enough memory";
    default:
        return "Nothing to type";
    }
}

const char *app_type(const char *a, const char *b, const char *c, const char *d)
{
    if (ui_display_double_tap()) return APP_DOUBLE_TAP;
    const char *parts[4] = {a, b, c, d};
    size_t len = 0;
    for (int i = 0; i < 4; i++) len += parts[i] ? strlen(parts[i]) : 0;
    char *text = malloc(len + 1);
    if (text == NULL) return app_type_note(ESP_ERR_NO_MEM);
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
    return app_type_note(err);
}

// The key a typing setting stands for; loads the settings the first time.
static const char *after_key(const uint8_t *setting)
{
    load_after();
    return *setting == AFTER_TAB ? "\t" : *setting == AFTER_ENTER ? "\n" : NULL;
}

const char *app_type_username(const char *username)
{
    return app_type(username, after_key(&s_after_user), NULL, NULL);
}

const char *app_type_password(const char *password)
{
    return app_type(password, after_key(&s_after_password), NULL, NULL);
}

const char *app_type_code(const char *code)
{
    return app_type(code, after_key(&s_after_code), NULL, NULL);
}

const char *app_type_only(const char *text)
{
    return app_type(text, NULL, NULL, NULL);
}

// Exactly the one and then the other, as set (Tom, 2026-12-31: type what it is
// told to, no second-guessing).
const char *app_type_login(const char *username, const char *password)
{
    if (!username[0]) return app_type_password(password);
    return app_type(username, after_key(&s_after_user), password, after_key(&s_after_password));
}

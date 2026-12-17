// Sticky Vault - Bluetooth LE keyboard. See ble_keyboard.h.
//
// v0.20.0 (Tom, 2026-12-17: v0.19's keys "click but do NOTHING"; the
// coordinator: rebuild on a proven reference, as close to stock as
// possible): this follows ESP-IDF's esp_hid_device example (Unlicense /
// CC0) and its esp_hid component (Apache-2.0) - one connection, the HID
// service from esp_hidd_dev_init(), key reports sent with the stock
// esp_hidd_dev_input_set(), the example's security settings (bonding,
// MITM, Secure Connections) and advertising (30-50 ms, appearance
// keyboard, HID UUID, name). What the Sticky adds on top: pairing only in
// the owner's window and only after the owner confirms the code on the
// Sticky (the example auto-accepts - unsafe for a password vault), and
// logs of every link event and every key report (never what is typed).
//
// Why v0.18.4 - v0.19.0 typed nothing: typing waited for the computer's
// "subscribe" to the keyboard report. Windows writes that once, at the
// first pairing; on every later connection it expects the Sticky to
// remember it, and NimBLE stores it under the address the computer used
// then (Windows uses changing private addresses), so it never came back -
// the taps waited 10 s and were dropped. Now typing starts once the link
// is encrypted and bonded (plus a short settle), as in the example.
#include "ble_keyboard.h"

#include <string.h>

#include "bsp_sticky.h"
#include "macro.h"
#include "esp_bt.h"
#include "esp_hidd.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "host/ble_store.h"
#include "ble_nearby.h"
#include "host/ble_sm.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs.h"

static const char *TAG = "ble_kbd";

#define NVS_NS     "kbd"
#define DEVICE_NAME "Sticky Vault"
#define REPORT_ID_KEYBOARD 1
#define REPORT_ID_CONSUMER 2
#define SECURE_WITHIN_US (20LL * 1000 * 1000)  // unpaired links are dropped after this
#define TYPE_MAX   1024  // characters of text
#define KEYS_MAX   (2 * TYPE_MAX)

void ble_store_config_init(void);

// Keyboard: 8-byte input report (modifiers, reserved, 6 keys) and the LED
// output report the computer may send; then media keys.
static const uint8_t k_report_map[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, REPORT_ID_KEYBOARD,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x03,
    0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02,
    0x95, 0x01, 0x75, 0x03, 0x91, 0x03,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00,
    0xC0,
    // Consumer control (media keys): one 16-bit usage.
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, REPORT_ID_CONSUMER,
    0x15, 0x00, 0x26, 0xFF, 0x03, 0x19, 0x00, 0x2A, 0xFF, 0x03, 0x75, 0x10, 0x95, 0x01, 0x81, 0x00,
    0xC0,
};

static esp_hid_raw_report_map_t s_maps[] = {{.data = k_report_map, .len = sizeof(k_report_map)}};

static esp_hid_device_config_t s_config = {
    .vendor_id = 0x16C0,  // pid.codes test range, as in ESP-IDF's example
    .product_id = 0x05DF,
    .version = 0x0100,
    .device_name = DEVICE_NAME,
    .manufacturer_name = "Sticky Vault",
    .serial_number = "1",
    .report_maps = s_maps,
    .report_maps_len = 1,
};


static esp_hidd_dev_t *s_dev;
static SemaphoreHandle_t s_mux;
static volatile bool s_started;

// One connection at a time (as the example): the computer typed into, or
// - while its pairing window is open - a phone being added as a trusted
// nearby device (paired once for its address key, then forgotten).
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static int64_t s_conn_since;     // when it connected
static bool s_is_pc;             // ...it is a bonded computer, secure
static int64_t s_secure_since;   // ...since then
static bool s_subscribed;        // the computer turned on the keyboard reports on this link
static bool s_paired_now;        // ...which was paired just now (the computer is still setting up)
static uint8_t s_tune_tries;
static int64_t s_tune_at;
static int64_t s_fast_adv_until; // quick advertising after start / a disconnect

static bool s_pairing;
static bool s_pair_nearby;     // the window adds a trusted nearby device, not a computer
static bool s_nearby_added;    // ...and one was added
static bool s_nearby_full;     // ...or the list was full
static int64_t s_pair_until;
// Pairing (v0.19.0): the other device and the Sticky show the same 6-digit
// code; the owner clicks Connect there and taps Yes, connect here (numeric
// comparison). s_pin_wanted: a code is up waiting for the owner's answer.
static bool s_pin_wanted;
static bool s_pin_entered;     // ...answered Yes (ble_keyboard_answer_code)
static uint32_t s_code;
static ble_code_kind_t s_code_kind;
static ble_pair_result_t s_pair_result;
static bool s_just_paired;
static bool s_adv_on;          // advertising runs, of this kind:
static bool s_adv_fast, s_adv_disc;

static keymap_t s_layout = KEYMAP_US_ANSI;
static bool s_slow;

static keystroke_t *s_keys;  // key presses being sent (wiped after)
static size_t s_nkeys;
static volatile bool s_cancel;
static TaskHandle_t s_type_task;

static void lock(void) { xSemaphoreTake(s_mux, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mux); }

static void clear_keys(void)
{
    volatile uint8_t *p = (volatile uint8_t *)s_keys;
    for (size_t i = 0; s_keys != NULL && i < s_nkeys * sizeof *s_keys; i++) p[i] = 0;
}

static void wipe_keys(void)
{
    if (s_keys) {
        clear_keys();
        free(s_keys);
        s_keys = NULL;
        s_nkeys = 0;
    }
}

// ------------------------------------------------------------- settings ----

static void load_settings(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READONLY, &nvs) != ESP_OK) return;
    uint8_t v;
    if (nvs_get_u8(nvs, "layout", &v) == ESP_OK && v < KEYMAP_COUNT) s_layout = (keymap_t)v;
    if (nvs_get_u8(nvs, "slow", &v) == ESP_OK) s_slow = v != 0;
    nvs_close(nvs);
}

static void save_u8(const char *key, uint8_t v)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READWRITE, &nvs) != ESP_OK) return;
    nvs_set_u8(nvs, key, v);
    nvs_commit(nvs);
    nvs_close(nvs);
}

keymap_t ble_keyboard_layout(void) { return s_layout; }
bool ble_keyboard_slow(void) { return s_slow; }

void ble_keyboard_set_layout(keymap_t map)
{
    if (map >= KEYMAP_COUNT) return;
    s_layout = map;
    save_u8("layout", (uint8_t)map);
}

void ble_keyboard_set_slow(bool slow)
{
    s_slow = slow;
    save_u8("slow", slow);
}

// ----------------------------------------------------------- connection ----

static bool link_secure(uint16_t conn)
{
    struct ble_gap_conn_desc desc;
    return conn != BLE_HS_CONN_HANDLE_NONE && ble_gap_conn_find(conn, &desc) == 0 &&
           desc.sec_state.encrypted && desc.sec_state.authenticated && desc.sec_state.bonded;
}

static int gap_event(struct ble_gap_event *event, void *arg);

// Saved computers (every bond is a computer: phones' pairings are deleted
// once their address key is taken).
static int pc_peers(ble_addr_t *out, int max)
{
    ble_addr_t all[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
    int count = 0, n = 0;
    if (ble_store_util_bonded_peers(all, &count, MYNEWT_VAL(BLE_STORE_MAX_BONDS)) != 0) return 0;
    for (int i = 0; i < count && n < max; i++) out[n++] = all[i];
    return n;
}

// At most BLE_KEYBOARD_MAX_HOSTS computers: the oldest go.
static void trim_computers(const ble_addr_t *keep)
{
    ble_addr_t pcs[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
    int n = pc_peers(pcs, MYNEWT_VAL(BLE_STORE_MAX_BONDS));
    for (int i = 0; n > BLE_KEYBOARD_MAX_HOSTS && i < MYNEWT_VAL(BLE_STORE_MAX_BONDS); i++) {
        if (ble_addr_cmp(&pcs[i], keep) == 0) continue;
        ble_store_util_delete_peer(&pcs[i]);
        n--;
    }
}

// Advertising, as the example does it: only while nobody is connected
// (one link). Discoverable only while the owner's pairing window is open;
// otherwise saved computers reconnect by address. 30-50 ms (the example's
// "recommended interval") while pairing and for 30 s after start or a
// disconnect, then 150-200 ms to save the battery.
static void advertise(void)
{
    lock();
    const bool want = s_started && s_conn == BLE_HS_CONN_HANDLE_NONE;
    const bool disc = s_pairing;
    const bool fast = s_pairing || esp_timer_get_time() < s_fast_adv_until;
    unlock();
    if (ble_gap_adv_active()) {
        if (want && fast == s_adv_fast && disc == s_adv_disc) return;
        ble_gap_adv_stop();
    }
    s_adv_on = false;
    if (!want) return;
    struct ble_hs_adv_fields fields = {0};
    fields.flags = (disc ? BLE_HS_ADV_F_DISC_GEN : 0) | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.appearance = ESP_HID_APPEARANCE_KEYBOARD;
    fields.appearance_is_present = 1;
    fields.name = (uint8_t *)DEVICE_NAME;
    fields.name_len = strlen(DEVICE_NAME);
    fields.name_is_complete = 1;
    static const ble_uuid16_t hid = BLE_UUID16_INIT(0x1812);
    fields.uuids16 = &hid;
    fields.num_uuids16 = 1;
    fields.uuids16_is_complete = 1;
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGW(TAG, "advertising data: %d", rc);
        return;
    }
    struct ble_gap_adv_params params = {0};
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = disc ? BLE_GAP_DISC_MODE_GEN : BLE_GAP_DISC_MODE_NON;
    params.itvl_min = BLE_GAP_ADV_ITVL_MS(fast ? 30 : 150);
    params.itvl_max = BLE_GAP_ADV_ITVL_MS(fast ? 50 : 200);
    rc = ble_gap_adv_start(BLE_OWN_ADDR_PUBLIC, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
    if (rc == 0) {
        s_adv_on = true;
        s_adv_fast = fast;
        s_adv_disc = disc;
        ESP_LOGI(TAG, "advertising (%s, %s)", disc ? "pairing: discoverable" : "for saved computers",
                 fast ? "quick" : "slow");
    } else if (rc != BLE_HS_EALREADY) {
        ESP_LOGW(TAG, "advertising: %d", rc);
    }
}

// The computer's link: a short interval so key reports go out at once
// (Tom, v0.18.1: "like watching paint dry"). Asked a few times, 5 s apart
// (a host may refuse or be busy).
#define TUNE_TRIES 4
static void tune_link(int64_t now)
{
    lock();
    const uint16_t h = s_is_pc ? s_conn : BLE_HS_CONN_HANDLE_NONE;
    const bool due = h != BLE_HS_CONN_HANDLE_NONE && s_tune_tries < TUNE_TRIES && now >= s_tune_at;
    unlock();
    if (!due) return;
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(h, &desc) != 0) return;
    if (desc.conn_itvl <= 12) {
        s_tune_tries = TUNE_TRIES;  // already fine
        return;
    }
    static const struct ble_gap_upd_params params = {
        .itvl_min = 9, .itvl_max = 12,   // 11.25-15 ms
        .latency = 0,
        .supervision_timeout = 500,      // 5 s
    };
    const int rc = ble_gap_update_params(h, &params);
    s_tune_tries++;
    s_tune_at = now + 5 * 1000000LL;
    ESP_LOGI(TAG, "computer link: interval %u ms, asking for 11.25-15 ms (%d)", (unsigned)(desc.conn_itvl * 5 / 4),
             rc);
}

// A phone paired in the nearby window: keep its address and Identity
// Resolving Key in the trusted list, then forget the pairing itself.
static void nearby_capture(const struct ble_gap_conn_desc *desc)
{
    struct ble_store_key_sec key = {0};
    struct ble_store_value_sec value = {0};
    key.peer_addr = desc->peer_id_addr;
    const bool have = ble_store_read_peer_sec(&key, &value) == 0;
    const uint8_t *irk = have && value.irk_present ? value.irk : NULL;
    char name[BLE_NEARBY_NAME_MAX + 1];
    snprintf(name, sizeof name, "Phone %d", ble_nearby_count() + 1);
    const esp_err_t err = ble_nearby_add(desc->peer_id_addr.val, desc->peer_id_addr.type, irk, name, false);
    memset(&value, 0, sizeof value);
    ble_store_util_delete_peer(&desc->peer_id_addr);
    lock();
    s_nearby_added = err == ESP_OK;
    s_nearby_full = err == ESP_ERR_NO_MEM;
    unlock();
    ESP_LOGI(TAG, "nearby device %s (%s key)", err == ESP_OK ? "added" : "not added", irk ? "with" : "no");
}

// Why a link ended, in words for the log (HCI reasons + 0x200).
static const char *reason_text(int reason)
{
    switch (reason) {
    case BLE_HS_ERR_HCI_BASE + 0x05: return "authentication failed";
    case BLE_HS_ERR_HCI_BASE + 0x06: return "the other side has no key (an old pairing)";
    case BLE_HS_ERR_HCI_BASE + 0x08: return "signal lost (supervision timeout)";
    case BLE_HS_ERR_HCI_BASE + 0x13: return "the other device closed it";
    case BLE_HS_ERR_HCI_BASE + 0x16: return "the Sticky closed it";
    case BLE_HS_ERR_HCI_BASE + 0x22: return "no answer to a link request (LMP/LL timeout)";
    case BLE_HS_ERR_HCI_BASE + 0x3B: return "unacceptable link parameters";
    case BLE_HS_ERR_HCI_BASE + 0x3D: return "encryption check failed (MIC)";
    case BLE_HS_ERR_HCI_BASE + 0x3E: return "link never got going";
    default: return "other";
    }
}

static void pair_failed_locked(ble_pair_result_t why)
{
    if (s_pairing && s_pair_result == BLE_PAIR_NONE) {
        s_pair_result = why;
        s_pairing = false;
    }
    s_pin_wanted = false;
    s_pin_entered = false;
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    struct ble_gap_conn_desc desc;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status != 0) {
            ESP_LOGW(TAG, "connection failed (%d)", event->connect.status);
            advertise();
            return 0;
        }
        lock();
        if (s_conn != BLE_HS_CONN_HANDLE_NONE) {
            // Shouldn't happen (no advertising while connected).
            unlock();
            ESP_LOGW(TAG, "a second link (%u): refused", (unsigned)event->connect.conn_handle);
            ble_gap_terminate(event->connect.conn_handle, BLE_ERR_CONN_LIMIT);
            return 0;
        }
        s_conn = event->connect.conn_handle;
        s_conn_since = esp_timer_get_time();
        s_is_pc = false;
        s_subscribed = false;
        s_paired_now = false;
        s_tune_tries = 0;
        s_tune_at = 0;
        unlock();
        if (ble_gap_conn_find(event->connect.conn_handle, &desc) == 0) {
            ESP_LOGI(TAG, "connected (link %u, address type %u, interval %u ms)",
                     (unsigned)event->connect.conn_handle, (unsigned)desc.peer_id_addr.type,
                     (unsigned)(desc.conn_itvl * 5 / 4));
        }
        s_adv_on = false;  // connecting ends advertising
        return 0;
    case BLE_GAP_EVENT_DISCONNECT: {
        const uint16_t h = event->disconnect.conn.conn_handle;
        lock();
        const bool was_pc = h == s_conn && s_is_pc;
        if (h == s_conn) {
            s_conn = BLE_HS_CONN_HANDLE_NONE;
            s_is_pc = false;
            s_subscribed = false;
            // A pairing that broke off before it finished.
            if (s_pin_wanted || s_pin_entered) pair_failed_locked(s_pin_entered ? BLE_PAIR_WRONG_PIN : BLE_PAIR_STOPPED);
        }
        s_fast_adv_until = esp_timer_get_time() + 30 * 1000000LL;
        unlock();
        ESP_LOGI(TAG, "%s disconnected (%d: %s)", was_pc ? "computer" : "link", event->disconnect.reason,
                 reason_text(event->disconnect.reason));
        advertise();
        return 0;
    }
    case BLE_GAP_EVENT_ADV_COMPLETE:
        s_adv_on = false;
        advertise();
        return 0;
    case BLE_GAP_EVENT_CONN_UPDATE:
        if (ble_gap_conn_find(event->conn_update.conn_handle, &desc) == 0) {
            ESP_LOGI(TAG, "link %u: interval %u.%02u ms, latency %u, timeout %u ms (%d)",
                     (unsigned)event->conn_update.conn_handle, (unsigned)(desc.conn_itvl * 125 / 100),
                     (unsigned)(desc.conn_itvl * 125 % 100), (unsigned)desc.conn_latency,
                     (unsigned)desc.supervision_timeout * 10, event->conn_update.status);
        }
        return 0;
    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "link %u: MTU %u", (unsigned)event->mtu.conn_handle, (unsigned)event->mtu.value);
        return 0;
    case BLE_GAP_EVENT_ENC_CHANGE: {
        // Every outcome in the log (v0.18.6): what the pairing / reconnect
        // ended as, so a failure on Tom's PC can be read from the flasher's
        // log. SM errors: 0x500 + ours, 0x600 + the other side's.
        if (ble_gap_conn_find(event->enc_change.conn_handle, &desc) == 0) {
            const int st = event->enc_change.status;
            ESP_LOGI(TAG, "link %u security: status %d%s%s, encrypted %d, code-checked %d, saved %d, key %u",
                     (unsigned)event->enc_change.conn_handle, st,
                     st >= 0x500 && st < 0x600 ? " (refused by the Sticky, SM error " :
                     st >= 0x600 && st < 0x700 ? " (refused by the other side, SM error " : "",
                     st >= 0x500 && st < 0x700 ? (st & 0xFF) == 3 ? "3: needs a code)" :
                                                 (st & 0xFF) == 4 ? "4: codes didn't match)" :
                                                 (st & 0xFF) == 5 ? "5: pairing not supported)" :
                                                 (st & 0xFF) == 8 ? "8: unspecified)" :
                                                 (st & 0xFF) == 12 ? "12: key not accepted)" : "other)" : "",
                     desc.sec_state.encrypted, desc.sec_state.authenticated, desc.sec_state.bonded,
                     (unsigned)desc.sec_state.key_size);
        }
        const uint16_t h = event->enc_change.conn_handle;
        if (event->enc_change.status == 0 && ble_gap_conn_find(h, &desc) == 0 && desc.sec_state.bonded &&
            desc.sec_state.authenticated) {
            lock();
            // A new pairing only on the link whose code the owner confirmed.
            const bool new_pairing = s_pairing && s_pin_entered;
            const bool nearby = s_pair_nearby;
            if (new_pairing) {
                s_just_paired = !nearby;
                s_pairing = false;
                s_pin_wanted = false;
                s_pin_entered = false;
                s_pair_result = BLE_PAIR_OK;
            }
            unlock();
            if (new_pairing && nearby) {
                nearby_capture(&desc);
                ble_gap_terminate(h, BLE_ERR_REM_USER_CONN_TERM);
                return 0;
            }
            if (s_pairing) {
                // A saved computer came back while a new device is being
                // added: it waits (one link: the new device needs the Sticky
                // free) and reconnects by itself once the window closes.
                ESP_LOGI(TAG, "a saved computer came back during the pairing window: asked to wait");
                ble_gap_terminate(h, BLE_ERR_REM_USER_CONN_TERM);
                return 0;
            }
            lock();
            s_is_pc = true;
            s_paired_now = new_pairing;
            s_secure_since = esp_timer_get_time();
            unlock();
            if (new_pairing) trim_computers(&desc.peer_id_addr);
            ESP_LOGI(TAG, "computer ready: secure link (%s)", new_pairing ? "just paired" : "saved computer");
        } else if (event->enc_change.status == 0 && ble_gap_conn_find(h, &desc) == 0) {
            // Encrypted without a code (Just Works): never kept.
            ESP_LOGW(TAG, "pairing without a code: refused, forgetting it");
            lock();
            pair_failed_locked(BLE_PAIR_NO_CODE);
            unlock();
            ble_store_util_delete_peer(&desc.peer_id_addr);
            ble_gap_terminate(h, BLE_ERR_AUTH_FAIL);
        } else {
            lock();
            if (s_pin_wanted || s_pin_entered || s_pairing) {
                // SM error 4 = the codes differed; 13 = nobody answered within 30 s.
                const int st = event->enc_change.status & 0xFF;
                pair_failed_locked(st == 4 ? BLE_PAIR_WRONG_PIN : st == 13 ? BLE_PAIR_TIMEOUT : BLE_PAIR_STOPPED);
            }
            unlock();
            ble_gap_terminate(h, BLE_ERR_AUTH_FAIL);
        }
        return 0;
    }
    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        // A device pairs: only while the owner's pairing window is open, and
        // only with a code: numeric comparison with Windows and Android (both
        // show the code; nothing is typed), or - from a device that only has
        // a keyboard - the Sticky shows a code to type there. Nothing is sent
        // until the owner answers on the Sticky (never auto-accepted, unlike
        // the example: that answer is what stops a stranger pairing). One
        // link only, so no other device can be pairing at the same time.
        struct ble_sm_io io = {0};
        lock();
        const bool open = s_pairing && esp_timer_get_time() < s_pair_until;
        const uint8_t action = event->passkey.params.action;
        const bool ok = open && event->passkey.conn_handle == s_conn &&
                        (action == BLE_SM_IOACT_NUMCMP || action == BLE_SM_IOACT_DISP);
        if (ok) {
            s_pin_wanted = true;
            s_pin_entered = false;
            if (action == BLE_SM_IOACT_NUMCMP) {
                s_code = event->passkey.params.numcmp % 1000000;
                s_code_kind = BLE_CODE_COMPARE;
            } else {
                s_code = esp_random() % 1000000;
                s_code_kind = BLE_CODE_TYPE_THERE;
                s_pin_entered = true;  // nothing to answer here: the device checks it
                io.action = BLE_SM_IOACT_DISP;
                io.passkey = s_code;
            }
        }
        unlock();
        if (!ok) {
            ESP_LOGW(TAG, "pairing refused (%s, action %d)", open ? "no code" : "pairing mode off", action);
            ble_gap_terminate(event->passkey.conn_handle, BLE_ERR_AUTH_FAIL);
        } else if (io.action == BLE_SM_IOACT_DISP) {
            ESP_LOGI(TAG, "pairing: showing a code to type on the other device");
            ble_sm_inject_io(event->passkey.conn_handle, &io);
        } else {
            ESP_LOGI(TAG, "pairing: both show a code, waiting for the owner's answer on the Sticky");
            bsp_buzzer_tone(2000, 120);
        }
        return 0;
    }
    case BLE_GAP_EVENT_SUBSCRIBE:
        // Logged only (see the top of this file: typing no longer waits for it).
        ESP_LOGI(TAG, "link %u: reports at handle %u %s (reason %d)", (unsigned)event->subscribe.conn_handle,
                 (unsigned)event->subscribe.attr_handle, event->subscribe.cur_notify ? "on" : "off",
                 event->subscribe.reason);
        if (event->subscribe.cur_notify) s_subscribed = true;
        return 0;
    case BLE_GAP_EVENT_NOTIFY_TX:
        // A key report that the radio could not send (sent ones aren't logged
        // here: send_report logs each one).
        if (event->notify_tx.status != 0 && event->notify_tx.status != BLE_HS_EDONE) {
            ESP_LOGW(TAG, "report at handle %u not sent (%d)", (unsigned)event->notify_tx.attr_handle,
                     event->notify_tx.status);
        }
        return 0;
    case BLE_GAP_EVENT_REPEAT_PAIRING:
        // A saved computer pairs again (it forgot us): allowed while pairing.
        if (s_pairing && ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0) {
            ESP_LOGI(TAG, "a saved computer pairs again: its old pairing is replaced");
            ble_store_util_delete_peer(&desc.peer_id_addr);
            return BLE_GAP_REPEAT_PAIRING_RETRY;
        }
        ESP_LOGW(TAG, "a saved computer tried to pair again outside pairing mode: refused");
        return BLE_GAP_REPEAT_PAIRING_IGNORE;
    default:
        return 0;
    }
}

static void hidd_event(void *handler_args, esp_event_base_t base, int32_t id, void *event_data)
{
    (void)handler_args;
    (void)base;
    (void)event_data;
    if ((esp_hidd_event_t)id == ESP_HIDD_START_EVENT) {
        // v0.20.0: one link, so no more connected phones - each becomes a
        // listened-for one (its address key is kept) and its pairing goes.
        ble_addr_t all[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
        int count = 0;
        if (ble_store_util_bonded_peers(all, &count, MYNEWT_VAL(BLE_STORE_MAX_BONDS)) == 0) {
            for (int i = 0; i < count; i++) {
                if (ble_nearby_is_linked(all[i].val)) ble_store_util_delete_peer(&all[i]);
            }
        }
        const int changed = ble_nearby_unlink_all();
        if (changed > 0) ESP_LOGI(TAG, "%d connected phone(s) now listened for instead", changed);
        s_started = true;
        advertise();
        ble_nearby_host_ready();
    }
}

static void host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

// Housekeeping every second: close the pairing window when it runs out,
// drop a link that never became secure, tune the computer's link.
static void tick(void *arg)
{
    (void)arg;
    lock();
    const int64_t now = esp_timer_get_time();
    uint16_t drop = BLE_HS_CONN_HANDLE_NONE;
    if (s_pairing && now >= s_pair_until) {
        const bool waiting = s_pin_wanted;
        s_pairing = false;
        s_pair_nearby = false;
        if (s_pair_result == BLE_PAIR_NONE) s_pair_result = waiting ? BLE_PAIR_TIMEOUT : BLE_PAIR_NOTHING;
        if (waiting && !s_is_pc) drop = s_conn;
        s_pin_wanted = false;
        s_pin_entered = false;
    }
    const bool showing = s_pairing && (s_pin_wanted || s_pin_entered);
    // A link that never secured goes after 20 s, unless a code is on screen.
    if (drop == BLE_HS_CONN_HANDLE_NONE && s_conn != BLE_HS_CONN_HANDLE_NONE && !s_is_pc && !showing &&
        now - s_conn_since > SECURE_WITHIN_US) {
        drop = s_conn;
        ESP_LOGW(TAG, "dropping a link that never secured");
    }
    unlock();
    if (drop != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(drop, BLE_ERR_AUTH_FAIL);
    tune_link(now);
    advertise();  // starts / stops / changes speed as needed
    ble_nearby_tick();
}

esp_err_t ble_keyboard_start(void)
{
    if (s_mux) return ESP_OK;
    s_mux = xSemaphoreCreateMutex();
    if (s_mux == NULL) return ESP_ERR_NO_MEM;
    load_settings();

    esp_err_t err = esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);
    esp_bt_controller_config_t cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    if (err == ESP_OK) err = esp_bt_controller_init(&cfg);
    if (err == ESP_OK) err = esp_bt_controller_enable(ESP_BT_MODE_BLE);
    if (err == ESP_OK) err = esp_nimble_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Bluetooth did not start: %s", esp_err_to_name(err));
        return err;
    }
    // The example's security, with Display + Yes/No instead of its
    // display-only fixed code: numeric comparison with Windows and Android
    // (Tom: no typing; Display Only made Windows pair without any code).
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_DISP_YES_NO;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_sc_only = 1;  // and only LE Secure Connections (legacy pairing can be sniffed)
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    err = esp_hidd_dev_init(&s_config, ESP_HID_TRANSPORT_BLE, hidd_event, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HID did not start: %s", esp_err_to_name(err));
        return err;
    }
    ble_store_config_init();
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;  // full: the oldest computer goes
    s_fast_adv_until = esp_timer_get_time() + 30 * 1000000LL;
    err = esp_nimble_enable(host_task);
    if (err != ESP_OK) return err;

    const esp_timer_create_args_t timer = {.callback = tick, .name = "ble_kbd"};
    esp_timer_handle_t handle;
    if (esp_timer_create(&timer, &handle) == ESP_OK) esp_timer_start_periodic(handle, 1000 * 1000);
    bsp_register_wipe_hook(ble_keyboard_cancel);
    return ESP_OK;
}

void ble_keyboard_status(ble_keyboard_status_t *out)
{
    memset(out, 0, sizeof *out);
    if (s_mux == NULL) return;
    lock();
    const uint16_t conn = s_conn;
    out->started = s_started;
    out->connected = conn != BLE_HS_CONN_HANDLE_NONE && !s_pairing;
    out->pairing = s_pairing;
    out->code_kind = s_pairing && s_pin_wanted ? s_code_kind : BLE_CODE_NONE;
    out->code = s_pairing && s_pin_wanted ? s_code : 0;
    out->code_answered = s_pairing && s_pin_entered;
    out->pair_result = s_pair_result;
    const int64_t left = s_pair_until - esp_timer_get_time();
    out->pairing_left_s = s_pairing && left > 0 ? (uint16_t)((left + 999999) / 1000000) : 0;
    out->just_paired = s_just_paired;
    out->pairing_nearby = s_pairing && s_pair_nearby;
    out->pairing_keep = false;
    out->nearby_added = s_nearby_added;
    out->nearby_full = s_nearby_full;
    out->typing = s_keys != NULL;
    const bool pc = s_is_pc;
    unlock();
    out->secure = pc && link_secure(conn);
}

// Opens or closes a pairing window (for a computer, or a trusted nearby
// phone). Closing it while a pairing is under way drops that link. A
// connected computer steps aside for the window (one link: the new device
// needs the Sticky free; the computer reconnects by itself afterwards).
static esp_err_t pairing_window(bool open, bool nearby)
{
    if (!s_started) return ESP_ERR_INVALID_STATE;
    lock();
    const bool busy = s_pin_wanted || s_pin_entered;
    const uint16_t conn = s_conn;
    const bool conn_is_pc = s_is_pc;
    s_pairing = open;
    s_pair_nearby = open && nearby;
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_DISP_YES_NO;
    s_pair_until = esp_timer_get_time() + BLE_KEYBOARD_PAIR_SECONDS * 1000000LL;
    s_pin_wanted = false;
    s_pin_entered = false;
    if (open) {
        s_pair_result = BLE_PAIR_NONE;
        s_just_paired = false;
        s_nearby_added = false;
        s_nearby_full = false;
    }
    unlock();
    if (conn != BLE_HS_CONN_HANDLE_NONE && ((open && conn_is_pc) || (!open && busy && !conn_is_pc))) {
        ESP_LOGI(TAG, "%s", open ? "pairing window: the connected computer steps aside" : "pairing cancelled");
        ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    }
    ESP_LOGI(TAG, "pairing window %s (%s)", open ? "open" : "closed", nearby ? "phone" : "computer");
    advertise();
    return ESP_OK;
}

esp_err_t ble_keyboard_pair(bool open)
{
    return pairing_window(open, false);
}

esp_err_t ble_keyboard_pair_nearby(bool open, bool keep)
{
    (void)keep;  // v0.20.0: phones are listened for, never kept connected
    return pairing_window(open, true);
}

esp_err_t ble_keyboard_answer_code(bool yes)
{
    if (s_mux == NULL) return ESP_ERR_INVALID_STATE;
    lock();
    const bool waiting = s_pairing && s_pin_wanted && !s_pin_entered && s_code_kind == BLE_CODE_COMPARE;
    const uint16_t conn = waiting ? s_conn : BLE_HS_CONN_HANDLE_NONE;
    if (waiting) {
        s_pin_entered = yes;
        if (!yes) pair_failed_locked(BLE_PAIR_WRONG_PIN);
    }
    unlock();
    if (conn == BLE_HS_CONN_HANDLE_NONE) return ESP_ERR_INVALID_STATE;
    struct ble_sm_io io = {0};
    io.action = BLE_SM_IOACT_NUMCMP;
    io.numcmp_accept = yes ? 1 : 0;
    const int rc = ble_sm_inject_io(conn, &io);
    ESP_LOGI(TAG, "pairing: owner answered %s (%d)", yes ? "Yes, connect" : "No, don't connect", rc);
    if (!yes) ble_gap_terminate(conn, BLE_ERR_AUTH_FAIL);
    return rc == 0 ? ESP_OK : ESP_FAIL;
}

int ble_keyboard_hosts(uint8_t addr[BLE_KEYBOARD_MAX_HOSTS][6], bool connected[BLE_KEYBOARD_MAX_HOSTS])
{
    if (!s_started) return 0;
    ble_addr_t peers[BLE_KEYBOARD_MAX_HOSTS];
    const int count = pc_peers(peers, BLE_KEYBOARD_MAX_HOSTS);
    struct ble_gap_conn_desc desc;
    const uint16_t conn = s_is_pc ? s_conn : BLE_HS_CONN_HANDLE_NONE;
    const bool have = conn != BLE_HS_CONN_HANDLE_NONE && ble_gap_conn_find(conn, &desc) == 0;
    for (int i = 0; i < count; i++) {
        for (int b = 0; b < 6; b++) addr[i][b] = peers[i].val[5 - b];
        connected[i] = have && ble_addr_cmp(&desc.peer_id_addr, &peers[i]) == 0;
    }
    return count;
}

// Forgets a bonded device and drops its link. ble_gap_unpair refuses
// (BLE_HS_EBUSY) while the Sticky advertises or scans: both are stopped
// around it, and the store records are deleted directly if it still fails.
esp_err_t ble_keyboard_unpair(const uint8_t addr[6], uint8_t addr_type)
{
    if (!s_started) return ESP_ERR_INVALID_STATE;
    ble_addr_t a = {.type = addr_type};
    memcpy(a.val, addr, 6);
    ble_nearby_pause_scan(true);
    if (ble_gap_adv_active()) ble_gap_adv_stop();
    s_adv_on = false;
    int rc = ble_gap_unpair(&a);
    if (rc != 0) {
        struct ble_gap_conn_desc desc;
        if (ble_gap_conn_find_by_addr(&a, &desc) == 0) ble_gap_terminate(desc.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        const int rc2 = ble_store_util_delete_peer(&a);
        ESP_LOGW(TAG, "unpair: %d, deleted the records instead (%d)", rc, rc2);
        rc = rc2;
    } else {
        ESP_LOGI(TAG, "forgot a saved device");
    }
    ble_nearby_pause_scan(false);
    advertise();
    return rc == 0 ? ESP_OK : ESP_FAIL;
}

esp_err_t ble_keyboard_forget(int index)
{
    ble_addr_t peers[BLE_KEYBOARD_MAX_HOSTS];
    const int count = s_started ? pc_peers(peers, BLE_KEYBOARD_MAX_HOSTS) : 0;
    if (index < 0 || index >= count) return ESP_ERR_NOT_FOUND;
    return ble_keyboard_unpair(peers[index].val, peers[index].type);
}

// --------------------------------------------------------------- typing ----
//
// As the example: each key is a press report and a release report through
// esp_hidd_dev_input_set(). A report the stack has no room for is retried
// (a release is never given up while the link lasts), every job starts and
// ends with "all keys up". Every report is logged by number and outcome -
// never which key (that would put the password in the log).

#define SETTLE_US      (500LL * 1000)    // after the link became secure
#define WAIT_READY_US  (10000LL * 1000)  // an early tap waits this long for the computer
#define RETRY_FOR_US   (3000LL * 1000)   // keep retrying a report this long

static uint32_t conn_interval_ms(void)
{
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(s_conn, &desc) != 0) return 15;
    const uint32_t ms = (uint32_t)desc.conn_itvl * 5 / 4;  // 1.25 ms units
    return ms < 8 ? 8 : ms > 60 ? 60 : ms;
}

// The computer can take key reports: a bonded, code-checked, encrypted link.
static bool pc_ready(void)
{
    lock();
    const uint16_t conn = s_is_pc ? s_conn : BLE_HS_CONN_HANDLE_NONE;
    unlock();
    return link_secure(conn) && esp_hidd_dev_connected(s_dev);
}

static uint32_t s_report_no;  // reports in this job (for the log)
static ble_keyboard_done_cb_t s_done_cb;

void ble_keyboard_on_done(ble_keyboard_done_cb_t cb) { s_done_cb = cb; }

static void done(const char *note)
{
    if (s_done_cb) s_done_cb(note);
}

static bool send_report(uint8_t id, uint8_t *data, size_t len)
{
    const int64_t give_up = esp_timer_get_time() + RETRY_FOR_US;
    int tries = 0;
    s_report_no++;
    while (true) {
        if (!pc_ready()) {
            ESP_LOGW(TAG, "report %u: no computer link", (unsigned)s_report_no);
            return false;
        }
        tries++;
        const esp_err_t err = esp_hidd_dev_input_set(s_dev, 0, id, data, len);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "report %u: sent%s", (unsigned)s_report_no, tries > 1 ? " (retried)" : "");
            return true;
        }
        if (esp_timer_get_time() > give_up) {
            ESP_LOGW(TAG, "report %u: not sent after %d tries", (unsigned)s_report_no, tries);
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(conn_interval_ms()));
    }
}

static bool send_keys(uint8_t mod, uint8_t usage)
{
    uint8_t report[8] = {mod, 0, usage, 0, 0, 0, 0, 0};
    const bool ok = send_report(REPORT_ID_KEYBOARD, report, sizeof report);
    memset(report, 0, sizeof report);
    return ok;
}

static bool send_consumer(uint16_t usage)
{
    uint8_t report[2] = {(uint8_t)usage, (uint8_t)(usage >> 8)};
    return send_report(REPORT_ID_CONSUMER, report, sizeof report);
}

static void type_task(void *arg)
{
    (void)arg;
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        const int64_t asked = esp_timer_get_time();
        const int64_t give_up = asked + WAIT_READY_US;
        while (!pc_ready() && !s_cancel && esp_timer_get_time() < give_up) vTaskDelay(pdMS_TO_TICKS(50));
        if (!pc_ready() || s_cancel) {
            ESP_LOGW(TAG, "typing dropped: %s", s_cancel ? "cancelled" : "no computer connected within 10 s");
            const bool cancelled = s_cancel;
            lock();
            wipe_keys();
            s_cancel = false;
            unlock();
            if (!cancelled) done("Not typed: no computer connected");
            continue;
        }
        // Right after a first pairing the computer is still setting the
        // keyboard up: wait (up to 10 s) until it turns the reports on. A
        // saved computer reconnecting doesn't do that again (it remembers),
        // so then only a short settle.
        while (s_paired_now && !s_subscribed && !s_cancel && pc_ready() && esp_timer_get_time() < give_up) {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        lock();
        const int64_t settle = s_secure_since + SETTLE_US - esp_timer_get_time();
        const bool sub = s_subscribed;
        unlock();
        if (settle > 0) vTaskDelay(pdMS_TO_TICKS((uint32_t)(settle / 1000) + 1));
        ble_nearby_pause_scan(true);  // the scan shares the radio: not while typing
        const uint32_t itvl = conn_interval_ms();
        // A key = press + release, then one connection interval (2 keys per
        // interval when it is 16 ms or more); Typing Slow = 60 ms gaps.
        const TickType_t gap = pdMS_TO_TICKS(s_slow ? 60 : itvl);
        const size_t per_gap = s_slow ? 1 : itvl >= 16 ? 2 : 1;
        ESP_LOGI(TAG, "typing %u keys (link interval %u ms, waited %u ms, reports %s)", (unsigned)s_nkeys,
                 (unsigned)itvl, (unsigned)((esp_timer_get_time() - asked) / 1000),
                 sub ? "turned on this connection" : "remembered by the computer");
        s_report_no = 0;
        const int64_t t0 = esp_timer_get_time();
        size_t sent = 0;
        bool ok = send_keys(0, 0);  // start from all keys up
        vTaskDelay(gap);
        for (size_t i = 0; ok && !s_cancel && s_keys != NULL && i < s_nkeys; i++) {
            const keystroke_t ks = s_keys[i];
            if (ks.mod == KEY_WAIT_MOD) {
                vTaskDelay(pdMS_TO_TICKS(10 * (uint32_t)ks.usage));
                continue;
            }
            const bool media = ks.mod == KEY_MEDIA_MOD;
            ok = media ? send_consumer(ks.usage) : send_keys(ks.mod, ks.usage);
            if (media || s_slow) vTaskDelay(media ? pdMS_TO_TICKS(itvl > 20 ? itvl : 20) : gap);
            const bool up = media ? send_consumer(0) : send_keys(0, 0);  // always let go
            ok = ok && up;
            sent++;
            if (sent % per_gap == 0 || media) vTaskDelay(gap);
        }
        const uint32_t ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
        ESP_LOGI(TAG, "typed %u keys in %u ms (%u a second), %u reports", (unsigned)sent, (unsigned)ms,
                 (unsigned)(ms ? sent * 1000 / ms : 0), (unsigned)s_report_no);
        if (!ok) {
            ESP_LOGW(TAG, "typing stopped: the link went away");
            send_keys(0, 0);
            send_consumer(0);
        }
        ble_nearby_pause_scan(false);
        const bool cancelled = s_cancel;
        lock();
        wipe_keys();
        s_cancel = false;
        unlock();
        if (!cancelled) done(ok ? "Typed" : "Typing stopped: Bluetooth link lost");
    }
}

// A computer may be about to be ready: one is connected, or one is saved.
static bool pc_expected(void)
{
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) return true;
    ble_addr_t peers[BLE_KEYBOARD_MAX_HOSTS];
    return pc_peers(peers, BLE_KEYBOARD_MAX_HOSTS) > 0;
}

esp_err_t ble_keyboard_send(const keystroke_t *keys, size_t count)
{
    if (!s_started) return ESP_ERR_INVALID_STATE;
    const bool ready = pc_ready();
    if (!ready && !pc_expected()) {
        ESP_LOGW(TAG, "tap: no computer saved or connected");
        return ESP_ERR_INVALID_STATE;
    }
    if (count == 0 || count > KEYS_MAX) return ESP_ERR_INVALID_ARG;
    lock();
    if (s_keys != NULL) {
        unlock();
        return ESP_ERR_INVALID_SIZE;
    }
    // 6 KB: ESP_LOG through the log ring needs room (v0.19's 3 KB was tight).
    if (s_type_task == NULL && xTaskCreate(type_task, "type", 6144, NULL, 3, &s_type_task) != pdPASS) {
        s_type_task = NULL;
        unlock();
        return ESP_ERR_NO_MEM;
    }
    s_keys = malloc(count * sizeof *s_keys);
    if (s_keys == NULL) {
        unlock();
        return ESP_ERR_NO_MEM;
    }
    memcpy(s_keys, keys, count * sizeof *s_keys);
    s_nkeys = count;
    s_cancel = false;
    unlock();
    ESP_LOGI(TAG, "tap: %u keys queued (computer %s)", (unsigned)count, ready ? "ready" : "not connected yet");
    xTaskNotifyGive(s_type_task);
    return ready ? ESP_OK : ESP_ERR_NOT_FINISHED;  // queued until the computer is ready
}

esp_err_t ble_keyboard_type(const char *text)
{
    if (!s_started) return ESP_ERR_INVALID_STATE;
    const size_t len = strlen(text);
    if (len == 0 || len > TYPE_MAX) return ESP_ERR_INVALID_ARG;
    if (keymap_untypable(s_layout, text) > 0) return ESP_ERR_NOT_SUPPORTED;
    keystroke_t *keys = malloc(2 * len * sizeof *keys);
    if (keys == NULL) return ESP_ERR_NO_MEM;
    size_t n = 0;
    const char *p = text;
    uint32_t ch;
    while ((ch = keymap_next_utf8(&p)) != 0) n += (size_t)keymap_char(s_layout, ch, keys + n);
    const esp_err_t err = ble_keyboard_send(keys, n);
    volatile uint8_t *w = (volatile uint8_t *)keys;
    for (size_t i = 0; i < 2 * len * sizeof *keys; i++) w[i] = 0;
    free(keys);
    return err;
}

void ble_keyboard_cancel(void)
{
    if (s_mux == NULL) return;
    s_cancel = true;  // the typing task stops at the next key and wipes its copy
    // Wipe hooks run right before sleep: give the task a moment to let go of
    // the keys and wipe; if it doesn't, clear the copy here anyway.
    for (int i = 0; i < 20 && s_keys != NULL; i++) vTaskDelay(pdMS_TO_TICKS(10));
    lock();
    clear_keys();  // the task may still hold the pointer: clear, don't free
    unlock();
}

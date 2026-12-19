// Sticky Vault - Bluetooth LE keyboard. See ble_keyboard.h.
//
// v0.21.0 (Tom, 2026-12-19: "it doesn't work worth crap ... do the research
// yourself and write the code correctly"): rewritten from scratch. What is
// kept, and why:
//
// - The HID database is ESP-IDF's (esp_hidd_dev_init -> NimBLE's
//   ble_svc_hid): the one that typed on Tom's PC in v0.15. Its attribute
//   layout is unchanged since v0.15, so saved pairings stay valid.
// - Pairing: LE Secure Connections, MITM, bonding, numeric comparison
//   (Display + Yes/No), only inside the owner's pairing window, only after
//   the owner taps "Yes, connect" on the Sticky. Never auto-accepted.
//
// What is new:
//
// - Key reports are sent here, straight to the computer's own link
//   (ble_gatts_notify_custom with the report's handle), not through
//   esp_hidd_dev_input_set(). esp_hid tracks ONE link: the last one that
//   connected. Any second link (a phone being added, a saved computer
//   coming back, a stranger trying) moved its target, and when that link
//   dropped it marked the keyboard "not connected" while the computer was
//   still there - taps then typed nothing.
// - Two links: the computer stays connected while another device pairs.
//   v0.20 dropped the computer when the pairing window opened; Windows then
//   reconnected again and again, was kicked each time, and kept the Sticky
//   busy while the new device tried to pair ("spun for a long time").
// - Typing waits only for what matters: a bonded, code-checked, encrypted
//   link. After a FIRST pairing it also waits (up to 10 s) for the computer
//   to turn the keyboard report on; a saved computer that reconnects
//   remembers that, so only a short settle (it never says so again, which
//   is why v0.18.4 - v0.19 typed nothing).
// - The log says, per typing job, how many reports went, were retried or
//   failed, and why - never which keys.
#include "ble_keyboard.h"

#include <string.h>

#include "ble_nearby.h"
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
#include "host/ble_att.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_sm.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs.h"
#include "services/gap/ble_svc_gap.h"

static const char *TAG = "ble_kbd";

#define NVS_NS              "kbd"
#define DEVICE_NAME         "Sticky Vault"
#define APPEARANCE_KEYBOARD 0x03C1
#define REPORT_ID_KEYBOARD  1
#define REPORT_ID_CONSUMER  2
#define LINKS_MAX           2      // the computer + one device pairing (or a 2nd computer)
#define UNSECURED_DROP_US   (20LL * 1000 * 1000)  // a link that never secures goes
#define TYPE_MAX            1024   // characters of text
#define KEYS_MAX            (2 * TYPE_MAX)

void ble_store_config_init(void);

// Keyboard: 8-byte input report (modifiers, reserved, 6 keys) and the LED
// output report; then media keys (one 16-bit usage). Unchanged since v0.12.
static const uint8_t k_report_map[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, REPORT_ID_KEYBOARD,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x03,
    0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02,
    0x95, 0x01, 0x75, 0x03, 0x91, 0x03,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00,
    0xC0,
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

// ------------------------------------------------------------- state ----

typedef struct {
    uint16_t h;            // BLE_HS_CONN_HANDLE_NONE = free slot
    int64_t since;         // connected at
    bool secure;           // bonded + encrypted (+ code-checked for phones)
    ble_addr_t known[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];  // saved peers when it connected
    int nknown;
    bool computer;         // ...a saved computer: may be typed to
    bool fresh;            // ...paired on this link just now
    bool kbd_on;           // the host turned the keyboard report on (or it was restored)
    int64_t secure_at;
    uint8_t tune_tries;
    int64_t tune_at;
} link_t;

static esp_hidd_dev_t *s_dev;
static SemaphoreHandle_t s_mux;
static volatile bool s_started;
static link_t s_link[LINKS_MAX];

// Attribute handles of the input reports, read from their Report Reference
// descriptors as NimBLE registers the HID service.
static uint16_t s_kbd_handle, s_media_handle;
static ble_gatt_register_fn *s_prev_register_cb;

// Pairing window.
static bool s_pairing;
static bool s_pair_nearby;      // ...for a trusted nearby phone, not a computer
static int64_t s_pair_until;
static uint16_t s_pair_conn = BLE_HS_CONN_HANDLE_NONE;  // the link whose code is up
static ble_code_kind_t s_code_kind;
static uint32_t s_code;
static bool s_answered;         // the owner tapped Yes (or the code is typed there)
static ble_pair_result_t s_pair_result;
static bool s_just_paired;
static bool s_nearby_added, s_nearby_full;
static int64_t s_refused_at;    // a device tried to pair while the window was closed

// Our own address (see choose_address).
static uint8_t s_own_addr_type = BLE_OWN_ADDR_PUBLIC;

// Advertising as it runs now.
static bool s_adv_fast, s_adv_disc;
static int64_t s_fast_adv_until;

// Settings.
static keymap_t s_layout = KEYMAP_US_ANSI;
static bool s_slow;

// Typing job.
static keystroke_t *s_keys;
static size_t s_nkeys;
static volatile bool s_cancel;
static TaskHandle_t s_type_task;
static ble_keyboard_done_cb_t s_done_cb;

static void lock(void) { xSemaphoreTake(s_mux, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mux); }

static link_t *find_link(uint16_t h)
{
    for (int i = 0; i < LINKS_MAX; i++) {
        if (s_link[i].h == h && h != BLE_HS_CONN_HANDLE_NONE) return &s_link[i];
    }
    return NULL;
}

static int links_used(void)
{
    int n = 0;
    for (int i = 0; i < LINKS_MAX; i++) n += s_link[i].h != BLE_HS_CONN_HANDLE_NONE;
    return n;
}

// The computer to type to: the secure computer link that became ready last.
static link_t *computer_link(void)
{
    link_t *best = NULL;
    for (int i = 0; i < LINKS_MAX; i++) {
        link_t *l = &s_link[i];
        if (l->h != BLE_HS_CONN_HANDLE_NONE && l->secure && l->computer && (!best || l->secure_at > best->secure_at)) {
            best = l;
        }
    }
    return best;
}

static bool any_unsecured(void)
{
    for (int i = 0; i < LINKS_MAX; i++) {
        if (s_link[i].h != BLE_HS_CONN_HANDLE_NONE && !s_link[i].secure) return true;
    }
    return false;
}

static void wipe_keys_locked(void)
{
    if (s_keys) {
        volatile uint8_t *p = (volatile uint8_t *)s_keys;
        for (size_t i = 0; i < s_nkeys * sizeof *s_keys; i++) p[i] = 0;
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

// ----------------------------------------------------- saved computers ----

// Every bond is a computer: a phone's pairing is deleted once its address
// key is kept (ble_nearby.h).
static int bonded(ble_addr_t *out, int max)
{
    ble_addr_t all[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
    int count = 0;
    if (ble_store_util_bonded_peers(all, &count, MYNEWT_VAL(BLE_STORE_MAX_BONDS)) != 0) return 0;
    int n = 0;
    for (int i = 0; i < count && n < max; i++) out[n++] = all[i];
    return n;
}

// At most BLE_KEYBOARD_MAX_HOSTS computers: the oldest bonds go (the store
// lists them oldest first).
static void trim_computers(const ble_addr_t *keep)
{
    ble_addr_t pcs[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
    const int total = bonded(pcs, MYNEWT_VAL(BLE_STORE_MAX_BONDS));
    int left = total;
    for (int i = 0; i < total && left > BLE_KEYBOARD_MAX_HOSTS; i++) {
        if (ble_addr_cmp(&pcs[i], keep) == 0) continue;
        ble_store_util_delete_peer(&pcs[i]);
        ESP_LOGI(TAG, "more than %d computers saved: the oldest was forgotten", BLE_KEYBOARD_MAX_HOSTS);
        left--;
    }
}

// ---------------------------------------------------------- advertising ----

static int gap_event(struct ble_gap_event *event, void *arg);
static void choose_address(void);

// Connectable advertising whenever a link is free and wanted:
// - nobody connected: saved computers reconnect by themselves (not
//   discoverable: "Add device" lists the Sticky only in the pairing window);
// - a computer connected: only while the pairing window is open, so the new
//   device can connect beside it;
// - never while a link is still securing or a code is on screen (one
//   pairing at a time - Tom: nobody else may be offered a code).
// Quick (30-50 ms, the example's "recommended interval") in the window and
// for 30 s after start or a disconnect, then 150-200 ms.
static void advertise(void)
{
    lock();
    const bool window = s_pairing && esp_timer_get_time() < s_pair_until;
    const bool want = s_started && links_used() < LINKS_MAX && !any_unsecured() &&
                      s_pair_conn == BLE_HS_CONN_HANDLE_NONE && (window || computer_link() == NULL);
    const bool disc = window;
    const bool fast = window || esp_timer_get_time() < s_fast_adv_until;
    unlock();
    if (ble_gap_adv_active()) {
        if (want && fast == s_adv_fast && disc == s_adv_disc) return;
        ble_gap_adv_stop();
    }
    if (!want) return;
    struct ble_hs_adv_fields fields = {0};
    fields.flags = (disc ? BLE_HS_ADV_F_DISC_GEN : 0) | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.appearance = APPEARANCE_KEYBOARD;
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
        ESP_LOGW(TAG, "advertising data refused (%d)", rc);
        return;
    }
    struct ble_gap_adv_params params = {0};
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = disc ? BLE_GAP_DISC_MODE_GEN : BLE_GAP_DISC_MODE_NON;
    params.itvl_min = BLE_GAP_ADV_ITVL_MS(fast ? 30 : 150);
    params.itvl_max = BLE_GAP_ADV_ITVL_MS(fast ? 50 : 200);
    rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
    if (rc == 0) {
        s_adv_fast = fast;
        s_adv_disc = disc;
        ESP_LOGI(TAG, "advertising (%s, %s)", disc ? "pairing: visible to new devices" : "for saved computers",
                 fast ? "quick" : "slow");
    } else if (rc != BLE_HS_EALREADY) {
        ESP_LOGW(TAG, "advertising did not start (%d)", rc);
    }
}

// ------------------------------------------------------------- pairing ----

// Ends the pairing window with `why` (the first outcome counts).
static void pair_end_locked(ble_pair_result_t why)
{
    if (s_pairing && s_pair_result == BLE_PAIR_NONE) s_pair_result = why;
    s_pairing = false;
    s_pair_conn = BLE_HS_CONN_HANDLE_NONE;
    s_code_kind = BLE_CODE_NONE;
    s_answered = false;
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
    ESP_LOGI(TAG, "nearby phone %s (%s address key)", err == ESP_OK ? "added" : "not added", irk ? "with" : "no");
}

// The computer's link: a short interval so key reports go out quickly.
// Asked up to 4 times, 5 s apart (a host may refuse or be busy).
static void tune_links(int64_t now)
{
    for (int i = 0; i < LINKS_MAX; i++) {
        lock();
        link_t *l = &s_link[i];
        const uint16_t h = l->h;
        const bool due = h != BLE_HS_CONN_HANDLE_NONE && l->secure && l->computer && l->tune_tries < 4 &&
                         now >= l->tune_at;
        if (due) {
            l->tune_tries++;
            l->tune_at = now + 5 * 1000000LL;
        }
        unlock();
        if (!due) continue;
        struct ble_gap_conn_desc desc;
        if (ble_gap_conn_find(h, &desc) != 0) continue;
        if (desc.conn_itvl <= 12) {  // 15 ms or less already
            lock();
            l->tune_tries = 4;
            unlock();
            continue;
        }
        static const struct ble_gap_upd_params params = {
            .itvl_min = 9, .itvl_max = 12,  // 11.25-15 ms
            .latency = 0,
            .supervision_timeout = 500,     // 5 s
        };
        const int rc = ble_gap_update_params(h, &params);
        ESP_LOGI(TAG, "computer link: interval %u ms, asked for 11-15 ms (%d)", (unsigned)(desc.conn_itvl * 5 / 4),
                 rc);
    }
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
    case BLE_HS_ERR_HCI_BASE + 0x22: return "no answer to a link request";
    case BLE_HS_ERR_HCI_BASE + 0x3B: return "unacceptable link parameters";
    case BLE_HS_ERR_HCI_BASE + 0x3D: return "encryption check failed (MIC)";
    case BLE_HS_ERR_HCI_BASE + 0x3E: return "link never got going";
    default: return "other";
    }
}

static const char *sm_error_text(int status)
{
    switch (status & 0xFF) {
    case 3: return "authentication requirements not met";
    case 4: return "the codes did not match, or No was tapped";
    case 5: return "pairing not supported";
    case 8: return "unspecified";
    case 12: return "encryption key too short";
    case 13: return "no answer within 30 s";
    default: return "other";
    }
}

static void on_connect(const struct ble_gap_event *event)
{
    if (event->connect.status != 0) {
        ESP_LOGW(TAG, "a connection attempt failed (%d)", event->connect.status);
        return;
    }
    const uint16_t h = event->connect.conn_handle;
    lock();
    link_t *slot = NULL;
    for (int i = 0; i < LINKS_MAX && slot == NULL; i++) {
        if (s_link[i].h == BLE_HS_CONN_HANDLE_NONE) slot = &s_link[i];
    }
    if (slot != NULL) {
        memset(slot, 0, sizeof *slot);
        slot->h = h;
        slot->since = esp_timer_get_time();
    }
    unlock();
    if (slot != NULL) {
        // The saved peers as of now: encryption by one of them later is a
        // reconnect, anything else a new pairing (NimBLE's enc event doesn't
        // say which, and a phone's identity is only known after it).
        ble_addr_t known[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
        const int n = bonded(known, MYNEWT_VAL(BLE_STORE_MAX_BONDS));
        lock();
        memcpy(slot->known, known, sizeof known);
        slot->nknown = n < 0 ? 0 : n;
        unlock();
    }
    if (slot == NULL) {
        ESP_LOGW(TAG, "link %u refused: both links in use", (unsigned)h);
        ble_gap_terminate(h, BLE_ERR_CONN_LIMIT);
        return;
    }
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(h, &desc) == 0) {
        ESP_LOGI(TAG, "link %u connected (address type %u, interval %u ms)", (unsigned)h,
                 (unsigned)desc.peer_id_addr.type, (unsigned)(desc.conn_itvl * 5 / 4));
    }
}

static void on_disconnect(const struct ble_gap_event *event)
{
    const uint16_t h = event->disconnect.conn.conn_handle;
    lock();
    link_t *l = find_link(h);
    const bool was_pc = l && l->computer;
    if (l) {
        memset(l, 0, sizeof *l);
        l->h = BLE_HS_CONN_HANDLE_NONE;
    }
    // The device pairing went away before it finished (it cancelled, or
    // its own code check failed).
    if (h == s_pair_conn) pair_end_locked(BLE_PAIR_STOPPED);
    s_fast_adv_until = esp_timer_get_time() + 30 * 1000000LL;
    unlock();
    ESP_LOGI(TAG, "%s %u disconnected (%d: %s)", was_pc ? "computer link" : "link", (unsigned)h,
             event->disconnect.reason, reason_text(event->disconnect.reason));
}

static void on_enc_change(const struct ble_gap_event *event)
{
    const uint16_t h = event->enc_change.conn_handle;
    const int st = event->enc_change.status;
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(h, &desc) != 0) return;
    ESP_LOGI(TAG, "link %u security: status %d, encrypted %d, code-checked %d, saved %d, key %u bytes", (unsigned)h,
             st, desc.sec_state.encrypted, desc.sec_state.authenticated, desc.sec_state.bonded,
             (unsigned)desc.sec_state.key_size);

    if (st != 0) {
        // A failed pairing or a key the other side no longer has.
        ESP_LOGW(TAG, "link %u: %s (%s)", (unsigned)h,
                 st >= 0x500 && st < 0x600 ? "the Sticky refused the pairing" :
                 st >= 0x600 && st < 0x700 ? "the other device refused the pairing" : "security failed",
                 st >= 0x500 && st < 0x700 ? sm_error_text(st) : "");
        lock();
        if (h == s_pair_conn) {
            const int sm = st & 0xFF;
            pair_end_locked(sm == 4 ? BLE_PAIR_WRONG_PIN : sm == 13 ? BLE_PAIR_TIMEOUT : BLE_PAIR_STOPPED);
        }
        unlock();
        ble_gap_terminate(h, BLE_ERR_AUTH_FAIL);
        return;
    }
    if (!desc.sec_state.encrypted) return;
    // Computers pair with one click (Tom chose, 2026-12-19: "Just click
    // Connect on the PC" - Just Works). The gate is the Sticky's pairing
    // window: a NEW pairing counts only while the computer window is open,
    // and only the first one; any other new pairing is forgotten at once and
    // the link dropped (never typed to). Phones still need a code.
    lock();
    link_t *nl = find_link(h);
    bool fresh_pair = nl != NULL;
    for (int i = 0; nl != NULL && i < nl->nknown; i++) {
        if (ble_addr_cmp(&nl->known[i], &desc.peer_id_addr) == 0) fresh_pair = false;
    }
    const bool window = s_pairing && esp_timer_get_time() < s_pair_until;
    bool accept_new = false;
    if (fresh_pair && window && !s_pair_nearby &&
        (s_pair_conn == BLE_HS_CONN_HANDLE_NONE || s_pair_conn == h)) {
        s_pair_conn = h;
        s_answered = true;  // nothing to answer: the owner opened the window
        accept_new = true;
    }
    unlock();
    if (fresh_pair && !accept_new && !(window && s_pair_nearby)) {
        ESP_LOGW(TAG, "link %u: a new pairing outside the pairing window - forgotten", (unsigned)h);
        lock();
        if (!window) s_refused_at = esp_timer_get_time();
        unlock();
        ble_store_util_delete_peer(&desc.peer_id_addr);
        ble_gap_terminate(h, BLE_ERR_AUTH_FAIL);
        return;
    }
    const bool need_code = s_pair_nearby && window && fresh_pair;
    if (!desc.sec_state.bonded || (need_code && !desc.sec_state.authenticated)) {
        // Not saved, or a phone that paired without a code: never trusted.
        ESP_LOGW(TAG, "link %u: pairing without a code - refused and forgotten", (unsigned)h);
        lock();
        if (h == s_pair_conn || s_pairing) pair_end_locked(BLE_PAIR_NO_CODE);
        unlock();
        ble_store_util_delete_peer(&desc.peer_id_addr);
        ble_gap_terminate(h, BLE_ERR_AUTH_FAIL);
        return;
    }

    lock();
    link_t *l = find_link(h);
    const bool new_pairing = h == s_pair_conn && s_answered;
    const bool nearby = new_pairing && s_pair_nearby;
    if (new_pairing) {
        s_just_paired = !nearby;
        pair_end_locked(BLE_PAIR_OK);
        s_pair_result = BLE_PAIR_OK;
    }
    if (l != NULL && !nearby) {
        l->secure = true;
        l->computer = true;
        l->fresh = new_pairing;
        l->secure_at = esp_timer_get_time();
        l->tune_at = l->secure_at + 1000000LL;  // let the host finish setting up first
    }
    unlock();
    if (nearby) {
        nearby_capture(&desc);
        ble_gap_terminate(h, BLE_ERR_REM_USER_CONN_TERM);
        return;
    }
    if (new_pairing) trim_computers(&desc.peer_id_addr);
    ESP_LOGI(TAG, "link %u: computer ready (%s)", (unsigned)h, new_pairing ? "just paired" : "saved computer");
}

static int on_passkey(const struct ble_gap_event *event)
{
    const uint16_t h = event->passkey.conn_handle;
    const uint8_t action = event->passkey.params.action;
    struct ble_sm_io io = {0};
    lock();
    const bool window = s_pairing && esp_timer_get_time() < s_pair_until;
    const bool mine = s_pair_conn == BLE_HS_CONN_HANDLE_NONE || s_pair_conn == h;
    const bool ok = window && mine && (action == BLE_SM_IOACT_NUMCMP || action == BLE_SM_IOACT_DISP);
    if (ok) {
        s_pair_conn = h;  // from now on nobody else is offered a code
        if (action == BLE_SM_IOACT_NUMCMP) {
            s_code = event->passkey.params.numcmp % 1000000;
            s_code_kind = BLE_CODE_COMPARE;
            s_answered = false;
        } else {
            // A keyboard-only device: it types the code the Sticky shows.
            s_code = esp_random() % 1000000;
            s_code_kind = BLE_CODE_TYPE_THERE;
            s_answered = true;
            io.action = BLE_SM_IOACT_DISP;
            io.passkey = s_code;
        }
    }
    if (!ok && !window) s_refused_at = esp_timer_get_time();
    unlock();
    if (!ok) {
        ESP_LOGW(TAG, "link %u: pairing refused (%s)", (unsigned)h,
                 !window ? "pairing mode is off" : !mine ? "another device is pairing" : "no code possible");
        if (action == BLE_SM_IOACT_NUMCMP) {
            io.action = BLE_SM_IOACT_NUMCMP;
            io.numcmp_accept = 0;
            ble_sm_inject_io(h, &io);
        }
        ble_gap_terminate(h, BLE_ERR_AUTH_FAIL);
    } else if (io.action == BLE_SM_IOACT_DISP) {
        ESP_LOGI(TAG, "link %u: pairing - a code to type on the other device", (unsigned)h);
        ble_sm_inject_io(h, &io);
    } else {
        ESP_LOGI(TAG, "link %u: pairing - both show a code, waiting for the owner's answer", (unsigned)h);
        bsp_buzzer_tone(2000, 120);
    }
    advertise();  // stops: a code is up
    return 0;
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    struct ble_gap_conn_desc desc;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        on_connect(event);
        advertise();
        return 0;
    case BLE_GAP_EVENT_DISCONNECT:
        on_disconnect(event);
        advertise();
        return 0;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        return 0;
    case BLE_GAP_EVENT_ENC_CHANGE:
        on_enc_change(event);
        advertise();
        return 0;
    case BLE_GAP_EVENT_PASSKEY_ACTION:
        return on_passkey(event);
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
    case BLE_GAP_EVENT_SUBSCRIBE: {
        const uint16_t a = event->subscribe.attr_handle;
        const char *what = a == s_kbd_handle ? "keyboard" : a == s_media_handle ? "media keys" : "other";
        ESP_LOGI(TAG, "link %u: %s reports %s (%s)", (unsigned)event->subscribe.conn_handle, what,
                 event->subscribe.cur_notify ? "on" : "off",
                 event->subscribe.reason == BLE_GAP_SUBSCRIBE_REASON_RESTORE ? "remembered" :
                 event->subscribe.reason == BLE_GAP_SUBSCRIBE_REASON_WRITE ? "set by the host" : "link ended");
        if (a == s_kbd_handle) {
            lock();
            link_t *l = find_link(event->subscribe.conn_handle);
            if (l) l->kbd_on = event->subscribe.cur_notify;
            unlock();
        }
        return 0;
    }
    case BLE_GAP_EVENT_REPEAT_PAIRING:
        // A saved device pairs again (it forgot the Sticky): only in the window.
        if (!s_pairing) s_refused_at = esp_timer_get_time();
        if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0 && s_pairing) {
            ESP_LOGI(TAG, "a saved device pairs again: its old pairing is replaced");
            ble_store_util_delete_peer(&desc.peer_id_addr);
            return BLE_GAP_REPEAT_PAIRING_RETRY;
        }
        ESP_LOGW(TAG, "a saved device tried to pair again outside pairing mode: refused (open Pair with Computer)");
        return BLE_GAP_REPEAT_PAIRING_IGNORE;
    default:
        return 0;
    }
}

// Records the input reports' handles: the Report Reference descriptor of each
// report characteristic holds (report ID, type); its argument points to the
// characteristic's value handle (ble_svc_hid.c, as esp_hid reads it).
static void register_cb(struct ble_gatt_register_ctxt *ctxt, void *arg)
{
    if (s_prev_register_cb) s_prev_register_cb(ctxt, arg);
    if (ctxt->op != BLE_GATT_REGISTER_OP_DSC || ble_uuid_u16(ctxt->dsc.dsc_def->uuid) != 0x2908 ||
        ctxt->dsc.dsc_def->arg == NULL) {
        return;
    }
    struct os_mbuf *om = NULL;
    uint8_t ref[2] = {0};
    if (ble_att_svr_read_local(ctxt->dsc.handle, &om) == 0) {
        ble_hs_mbuf_to_flat(om, ref, sizeof ref, NULL);
        os_mbuf_free_chain(om);
    }
    const uint16_t val = *(const uint16_t *)ctxt->dsc.dsc_def->arg;
    if (ref[1] == ESP_HID_REPORT_TYPE_INPUT && ref[0] == REPORT_ID_KEYBOARD) s_kbd_handle = val;
    if (ref[1] == ESP_HID_REPORT_TYPE_INPUT && ref[0] == REPORT_ID_CONSUMER) s_media_handle = val;
}

static volatile bool s_host_synced;

// esp_hid's event task (4 KB stack) only flags that the host is up; the
// start-up work (NVS, logs, advertising) runs on our own task.
static void hidd_event(void *handler_args, esp_event_base_t base, int32_t id, void *event_data)
{
    (void)handler_args;
    (void)base;
    (void)event_data;
    if ((esp_hidd_event_t)id == ESP_HIDD_START_EVENT) s_host_synced = true;
}

static void host_started(void)
{
    // Phones once kept connected (v0.17 - v0.19) are listened for now: their
    // pairings go, their address keys stay.
    ble_addr_t all[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
    int count = 0;
    if (ble_store_util_bonded_peers(all, &count, MYNEWT_VAL(BLE_STORE_MAX_BONDS)) == 0) {
        for (int i = 0; i < count; i++) {
            if (ble_nearby_is_linked(all[i].val)) ble_store_util_delete_peer(&all[i]);
        }
    }
    const int changed = ble_nearby_unlink_all();
    if (changed > 0) ESP_LOGI(TAG, "%d connected phone(s) now listened for instead", changed);
    choose_address();
    ESP_LOGI(TAG, "Bluetooth ready: keyboard report at %u, media at %u, %d computer(s) saved",
             (unsigned)s_kbd_handle, (unsigned)s_media_handle, bonded(all, MYNEWT_VAL(BLE_STORE_MAX_BONDS)));
    s_started = true;
    advertise();
    ble_nearby_host_ready();
}

// Which address the Sticky uses. A wiped Sticky (flasher "Erase device")
// loses its pairings but the computer keeps its own: it then keeps trying
// the old keys, never pairs again and "Add device" no longer lists the
// Sticky until it is removed there (docs/BLUETOOTH.md, stale bonds). So a
// Sticky with no saved computers picks a new random static address, kept in
// NVS: after a wipe it is a new device to the computer and pairs at once.
// A Sticky that already has saved computers on its public address keeps it
// (their pairings stay valid).
static void choose_address(void)
{
    // Always the Sticky's own public address (v0.22.0). v0.21.0 used a new
    // random address after an erase; Tom's PC then never connected while
    // pairing was open (2026-12-19 log), while it always reached the public
    // one. A computer still holding an old pairing is told on the Bluetooth
    // page to remove "Sticky Vault" first. Forget v0.21's saved address.
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READWRITE, &nvs) == ESP_OK) {
        if (nvs_erase_key(nvs, "addr") == ESP_OK) nvs_commit(nvs);
        nvs_close(nvs);
    }
    s_own_addr_type = BLE_OWN_ADDR_PUBLIC;
    ESP_LOGI(TAG, "address: public");
}

static void host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

// Every second: close the pairing window when it runs out, drop links that
// never secured, tune the computer's link, keep advertising right.
static void tick(void)
{
    const int64_t now = esp_timer_get_time();
    uint16_t drop[LINKS_MAX];
    int ndrop = 0;
    lock();
    if (s_pairing && now >= s_pair_until) {
        const uint16_t pc = s_pair_conn;
        pair_end_locked(pc != BLE_HS_CONN_HANDLE_NONE ? BLE_PAIR_TIMEOUT : BLE_PAIR_NOTHING);
        if (pc != BLE_HS_CONN_HANDLE_NONE) drop[ndrop++] = pc;
        s_pair_nearby = false;
    }
    for (int i = 0; i < LINKS_MAX; i++) {
        const link_t *l = &s_link[i];
        if (l->h == BLE_HS_CONN_HANDLE_NONE || l->secure || l->h == s_pair_conn) continue;
        if (now - l->since > UNSECURED_DROP_US && ndrop < LINKS_MAX) drop[ndrop++] = l->h;
    }
    unlock();
    for (int i = 0; i < ndrop; i++) {
        ESP_LOGW(TAG, "link %u: never secured (or the code timed out): dropped", (unsigned)drop[i]);
        ble_gap_terminate(drop[i], BLE_ERR_AUTH_FAIL);
    }
    tune_links(now);
    advertise();
    ble_nearby_tick();
}

static void tick_task(void *arg)
{
    (void)arg;
    while (!s_host_synced) vTaskDelay(pdMS_TO_TICKS(50));
    host_started();
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        tick();
    }
}

esp_err_t ble_keyboard_start(void)
{
    if (s_mux) return ESP_OK;
    s_mux = xSemaphoreCreateMutex();
    if (s_mux == NULL) return ESP_ERR_NO_MEM;
    for (int i = 0; i < LINKS_MAX; i++) s_link[i].h = BLE_HS_CONN_HANDLE_NONE;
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
    // Security: LE Secure Connections only, MITM (a code), bonding. The IO
    // capability is set per pairing window (pairing_window).
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_DISP_YES_NO;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_sc_only = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    err = esp_hidd_dev_init(&s_config, ESP_HID_TRANSPORT_BLE, hidd_event, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HID did not start: %s", esp_err_to_name(err));
        return err;
    }
    // esp_hidd_dev_init set its own registration callback; ours wraps it.
    s_prev_register_cb = ble_hs_cfg.gatts_register_cb;
    ble_hs_cfg.gatts_register_cb = register_cb;
    ble_svc_gap_device_appearance_set(APPEARANCE_KEYBOARD);
    ble_store_config_init();
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    s_fast_adv_until = esp_timer_get_time() + 30 * 1000000LL;
    err = esp_nimble_enable(host_task);
    if (err != ESP_OK) return err;

    // Its own task, not an esp_timer callback: the work below calls into
    // NimBLE and logs, which needs more stack than the shared timer task has.
    if (xTaskCreate(tick_task, "ble_tick", 6144, NULL, 2, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    bsp_register_wipe_hook(ble_keyboard_cancel);
    return ESP_OK;
}

void ble_keyboard_status(ble_keyboard_status_t *out)
{
    memset(out, 0, sizeof *out);
    if (s_mux == NULL) return;
    lock();
    const link_t *pc = computer_link();
    out->started = s_started;
    out->secure = pc != NULL;
    out->connected = pc != NULL || (links_used() > 0 && !s_pairing);
    out->pairing = s_pairing;
    out->code_kind = s_pairing ? s_code_kind : BLE_CODE_NONE;
    out->code = s_pairing && s_code_kind != BLE_CODE_NONE ? s_code : 0;
    out->code_answered = s_pairing && s_answered;
    out->pair_result = s_pair_result;
    const int64_t left = s_pair_until - esp_timer_get_time();
    out->pairing_left_s = s_pairing && left > 0 ? (uint16_t)((left + 999999) / 1000000) : 0;
    out->just_paired = s_just_paired;
    out->pairing_nearby = s_pairing && s_pair_nearby;
    out->nearby_added = s_nearby_added;
    out->nearby_full = s_nearby_full;
    out->typing = s_keys != NULL;
    out->pair_refused_recently = !s_pairing && s_refused_at != 0 &&
                                 esp_timer_get_time() - s_refused_at < 10 * 1000000LL;
    unlock();
}

// Opens or closes a pairing window. A connected computer stays connected;
// closing the window while a code is up ends that pairing.
static esp_err_t pairing_window(bool open, bool nearby)
{
    if (!s_started) return ESP_ERR_INVALID_STATE;
    lock();
    const uint16_t pending = s_pair_conn;
    if (open) {
        s_pairing = true;
        s_pair_nearby = nearby;
        s_pair_until = esp_timer_get_time() + BLE_KEYBOARD_PAIR_SECONDS * 1000000LL;
        s_pair_conn = BLE_HS_CONN_HANDLE_NONE;
        s_code_kind = BLE_CODE_NONE;
        s_answered = false;
        s_pair_result = BLE_PAIR_NONE;
        s_just_paired = false;
        s_nearby_added = false;
        s_nearby_full = false;
    } else {
        pair_end_locked(BLE_PAIR_STOPPED);
        s_pair_nearby = false;
    }
    // Computers: no code (Just Works, Tom chose 2026-12-19: one click on
    // the PC). Phones keep Display + Yes/No with MITM (numeric comparison).
    const bool one_click = open && !nearby;
    ble_hs_cfg.sm_io_cap = one_click ? BLE_SM_IO_CAP_NO_IO : BLE_SM_IO_CAP_DISP_YES_NO;
    ble_hs_cfg.sm_mitm = one_click ? 0 : 1;
    unlock();
    if (!open && pending != BLE_HS_CONN_HANDLE_NONE) {
        ESP_LOGI(TAG, "pairing cancelled on the Sticky");
        ble_gap_terminate(pending, BLE_ERR_REM_USER_CONN_TERM);
    }
    ESP_LOGI(TAG, "pairing window %s (%s)", open ? "open" : "closed", nearby ? "phone" : "computer");
    advertise();
    return ESP_OK;
}

esp_err_t ble_keyboard_pair(bool open) { return pairing_window(open, false); }

esp_err_t ble_keyboard_pair_nearby(bool open, bool keep)
{
    (void)keep;  // phones are listened for, never kept connected (Connect Phone is paused)
    return pairing_window(open, true);
}

esp_err_t ble_keyboard_answer_code(bool yes)
{
    if (s_mux == NULL) return ESP_ERR_INVALID_STATE;
    lock();
    const bool waiting = s_pairing && s_pair_conn != BLE_HS_CONN_HANDLE_NONE && s_code_kind == BLE_CODE_COMPARE &&
                         !s_answered;
    const uint16_t h = waiting ? s_pair_conn : BLE_HS_CONN_HANDLE_NONE;
    if (waiting) {
        if (yes) {
            s_answered = true;
        } else {
            pair_end_locked(BLE_PAIR_WRONG_PIN);
        }
    }
    unlock();
    if (h == BLE_HS_CONN_HANDLE_NONE) return ESP_ERR_INVALID_STATE;
    struct ble_sm_io io = {.action = BLE_SM_IOACT_NUMCMP, .numcmp_accept = yes ? 1 : 0};
    const int rc = ble_sm_inject_io(h, &io);
    ESP_LOGI(TAG, "pairing: the owner tapped %s (%d)", yes ? "Yes, connect" : "No, don't connect", rc);
    if (!yes) ble_gap_terminate(h, BLE_ERR_AUTH_FAIL);
    if (yes && rc != 0) {
        lock();
        if (h == s_pair_conn) pair_end_locked(BLE_PAIR_STOPPED);
        unlock();
    }
    return rc == 0 ? ESP_OK : ESP_FAIL;
}

int ble_keyboard_hosts(uint8_t addr[BLE_KEYBOARD_MAX_HOSTS][6], bool connected[BLE_KEYBOARD_MAX_HOSTS])
{
    if (!s_started) return 0;
    ble_addr_t peers[BLE_KEYBOARD_MAX_HOSTS];
    const int count = bonded(peers, BLE_KEYBOARD_MAX_HOSTS);
    for (int i = 0; i < count; i++) {
        for (int b = 0; b < 6; b++) addr[i][b] = peers[i].val[5 - b];
        connected[i] = false;
    }
    for (int k = 0; k < LINKS_MAX; k++) {
        lock();
        const uint16_t h = s_link[k].secure && s_link[k].computer ? s_link[k].h : BLE_HS_CONN_HANDLE_NONE;
        unlock();
        struct ble_gap_conn_desc desc;
        if (h == BLE_HS_CONN_HANDLE_NONE || ble_gap_conn_find(h, &desc) != 0) continue;
        for (int i = 0; i < count; i++) {
            if (ble_addr_cmp(&desc.peer_id_addr, &peers[i]) == 0) connected[i] = true;
        }
    }
    return count;
}

// Forgets a bonded device and drops its link. ble_gap_unpair() also takes its
// key out of the radio's address list, but refuses while advertising or
// scanning (BLE_HS_EBUSY): both are paused around it.
esp_err_t ble_keyboard_unpair(const uint8_t addr[6], uint8_t addr_type)
{
    if (!s_started) return ESP_ERR_INVALID_STATE;
    ble_addr_t a = {.type = addr_type};
    memcpy(a.val, addr, 6);
    ble_nearby_pause_scan(true);
    if (ble_gap_adv_active()) ble_gap_adv_stop();
    int rc = ble_gap_unpair(&a);
    if (rc != 0) {
        struct ble_gap_conn_desc desc;
        if (ble_gap_conn_find_by_addr(&a, &desc) == 0) ble_gap_terminate(desc.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        const int rc2 = ble_store_util_delete_peer(&a);
        ESP_LOGW(TAG, "forget: unpair %d, deleted the saved keys instead (%d)", rc, rc2);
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
    const int count = s_started ? bonded(peers, BLE_KEYBOARD_MAX_HOSTS) : 0;
    if (index < 0 || index >= count) return ESP_ERR_NOT_FOUND;
    return ble_keyboard_unpair(peers[index].val, peers[index].type);
}

// --------------------------------------------------------------- typing ----
//
// Each key is a press report and a release report, notified on the
// computer's link only. A report the stack has no buffer for is retried (a
// release is never given up while the link lasts); every job starts and ends
// with "all keys up". The log counts reports - never which keys.

#define SETTLE_US      (300LL * 1000)    // after a saved computer's link is secure
#define WAIT_READY_US  (10000LL * 1000)  // an early tap waits this long for the computer
#define RETRY_FOR_US   (3000LL * 1000)   // keep retrying one report this long

typedef struct {
    uint32_t sent, retried, failed;
    int last_error;
} report_stats_t;

static report_stats_t s_stats;

// The computer link to type to, if it can take key reports now.
static uint16_t ready_link(bool *waiting_for_host)
{
    lock();
    const link_t *l = computer_link();
    uint16_t h = BLE_HS_CONN_HANDLE_NONE;
    bool waiting = false;
    if (l != NULL) {
        const int64_t now = esp_timer_get_time();
        if (l->kbd_on) {
            h = l->h;
        } else if (l->fresh) {
            waiting = true;  // first pairing: the host is still setting the keyboard up
        } else if (now - l->secure_at >= SETTLE_US) {
            h = l->h;        // a saved computer: it remembers the keyboard is on
        } else {
            waiting = true;
        }
    }
    unlock();
    if (waiting_for_host) *waiting_for_host = waiting;
    return h;
}

static bool link_alive(uint16_t h)
{
    lock();
    const link_t *l = find_link(h);
    const bool ok = l != NULL && l->secure && l->computer;
    unlock();
    return ok;
}

static uint32_t interval_ms(uint16_t h)
{
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(h, &desc) != 0) return 15;
    const uint32_t ms = (uint32_t)desc.conn_itvl * 5 / 4;
    return ms < 8 ? 8 : ms > 60 ? 60 : ms;
}

static bool send_report(uint16_t h, uint16_t attr, const uint8_t *data, size_t len)
{
    const int64_t give_up = esp_timer_get_time() + RETRY_FOR_US;
    bool retried = false;
    while (true) {
        if (!link_alive(h)) {
            s_stats.failed++;
            s_stats.last_error = BLE_HS_ENOTCONN;
            return false;
        }
        struct os_mbuf *om = ble_hs_mbuf_from_flat(data, len);
        const int rc = om ? ble_gatts_notify_custom(h, attr, om) : BLE_HS_ENOMEM;  // om is freed by the stack
        if (rc == 0) {
            s_stats.sent++;
            s_stats.retried += retried;
            return true;
        }
        s_stats.last_error = rc;
        if (esp_timer_get_time() > give_up || (rc != BLE_HS_ENOMEM && rc != BLE_HS_EBUSY)) {
            s_stats.failed++;
            return false;
        }
        retried = true;
        vTaskDelay(pdMS_TO_TICKS(interval_ms(h)));
    }
}

static bool send_keys(uint16_t h, uint8_t mod, uint8_t usage)
{
    uint8_t report[8] = {mod, 0, usage, 0, 0, 0, 0, 0};
    const bool ok = send_report(h, s_kbd_handle, report, sizeof report);
    memset(report, 0, sizeof report);
    return ok;
}

static bool send_media(uint16_t h, uint16_t usage)
{
    if (s_media_handle == 0) return true;
    const uint8_t report[2] = {(uint8_t)usage, (uint8_t)(usage >> 8)};
    return send_report(h, s_media_handle, report, sizeof report);
}

static void done(const char *note)
{
    if (s_done_cb) s_done_cb(note);
}

static void finish_job(const char *note)
{
    const bool cancelled = s_cancel;
    lock();
    wipe_keys_locked();
    s_cancel = false;
    unlock();
    if (!cancelled && note) done(note);
}

static void type_task(void *arg)
{
    (void)arg;
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        const int64_t asked = esp_timer_get_time();
        uint16_t h = BLE_HS_CONN_HANDLE_NONE;
        bool waiting_host = false;
        while (!s_cancel && (h = ready_link(&waiting_host)) == BLE_HS_CONN_HANDLE_NONE &&
               esp_timer_get_time() - asked < WAIT_READY_US) {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        if (s_cancel) {
            finish_job(NULL);
            continue;
        }
        if (h == BLE_HS_CONN_HANDLE_NONE) {
            // A freshly paired computer that never turned the keyboard on:
            // try anyway (some hosts subscribe silently).
            lock();
            const link_t *l = computer_link();
            h = l ? l->h : BLE_HS_CONN_HANDLE_NONE;
            unlock();
            if (h == BLE_HS_CONN_HANDLE_NONE) {
                ESP_LOGW(TAG, "typing dropped: no computer connected within 10 s");
                finish_job("Not typed: no computer connected");
                continue;
            }
            ESP_LOGW(TAG, "the computer has not turned the keyboard on yet: typing anyway");
        }
        if (s_kbd_handle == 0) {
            ESP_LOGE(TAG, "typing dropped: the keyboard report was not found in the HID service");
            finish_job("Not typed: Bluetooth keyboard error");
            continue;
        }
        ble_nearby_pause_scan(true);  // the radio is shared: no scanning while typing
        const uint32_t itvl = interval_ms(h);
        // A key = press + release, then one connection interval (2 keys per
        // interval when it is 16 ms or more); Typing Slow = 60 ms gaps.
        const TickType_t gap = pdMS_TO_TICKS(s_slow ? 60 : itvl);
        const size_t per_gap = s_slow ? 1 : itvl >= 16 ? 2 : 1;
        memset(&s_stats, 0, sizeof s_stats);
        const int64_t t0 = esp_timer_get_time();
        size_t sent = 0;
        bool ok = send_keys(h, 0, 0);  // start from all keys up
        vTaskDelay(gap);
        for (size_t i = 0; ok && !s_cancel && s_keys != NULL && i < s_nkeys; i++) {
            const keystroke_t ks = s_keys[i];
            if (ks.mod == KEY_WAIT_MOD) {
                vTaskDelay(pdMS_TO_TICKS(10 * (uint32_t)ks.usage));
                continue;
            }
            const bool media = ks.mod == KEY_MEDIA_MOD;
            ok = media ? send_media(h, ks.usage) : send_keys(h, ks.mod, ks.usage);
            if (media || s_slow) vTaskDelay(media ? pdMS_TO_TICKS(itvl > 20 ? itvl : 20) : gap);
            const bool up = media ? send_media(h, 0) : send_keys(h, 0, 0);  // always let go
            ok = ok && up;
            sent++;
            if (sent % per_gap == 0 || media) vTaskDelay(gap);
        }
        if (!ok && link_alive(h)) {
            send_keys(h, 0, 0);
            send_media(h, 0);
        }
        const uint32_t ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
        ESP_LOGI(TAG, "typed %u keys in %u ms (link interval %u ms, waited %u ms): %u reports sent, %u retried, "
                      "%u failed%s",
                 (unsigned)sent, (unsigned)ms, (unsigned)itvl, (unsigned)((t0 - asked) / 1000),
                 (unsigned)s_stats.sent, (unsigned)s_stats.retried, (unsigned)s_stats.failed,
                 s_stats.failed ? " - see the error below" : "");
        if (s_stats.failed) ESP_LOGW(TAG, "last report error: %d", s_stats.last_error);
        ble_nearby_pause_scan(false);
        finish_job(ok ? "Typed" : "Typing stopped: Bluetooth link lost");
    }
}

void ble_keyboard_on_done(ble_keyboard_done_cb_t cb) { s_done_cb = cb; }

// A computer may be about to connect: one is connected, or one is saved.
static bool pc_expected(void)
{
    lock();
    const bool linked = links_used() > 0;
    unlock();
    if (linked) return true;
    ble_addr_t peers[BLE_KEYBOARD_MAX_HOSTS];
    return bonded(peers, BLE_KEYBOARD_MAX_HOSTS) > 0;
}

esp_err_t ble_keyboard_send(const keystroke_t *keys, size_t count)
{
    if (!s_started) return ESP_ERR_INVALID_STATE;
    const bool ready = ready_link(NULL) != BLE_HS_CONN_HANDLE_NONE;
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
    ESP_LOGI(TAG, "tap: %u keys queued (computer %s)", (unsigned)count, ready ? "ready" : "not ready yet");
    xTaskNotifyGive(s_type_task);
    return ready ? ESP_OK : ESP_ERR_NOT_FINISHED;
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
    if (s_keys) {
        volatile uint8_t *p = (volatile uint8_t *)s_keys;
        for (size_t i = 0; i < s_nkeys * sizeof *s_keys; i++) p[i] = 0;  // the task may still hold it: clear only
    }
    unlock();
}

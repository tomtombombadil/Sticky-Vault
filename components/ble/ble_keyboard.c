// Sticky Vault - Bluetooth LE keyboard. See ble_keyboard.h.
// Based on ESP-IDF's esp_hid_device example (Unlicense / CC0) and its
// esp_hid component (Apache-2.0). Never logs what is typed.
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

// Two links at once (v0.17.0): the computer typed into, and a connected
// phone (ble_nearby.h) that is never typed to. A link's role is known once
// it is secure: a bonded computer, or a phone in the trusted list.
#define LINKS_MAX 2
enum { ROLE_NEW, ROLE_PC, ROLE_PHONE };
typedef struct {
    uint16_t h;
    uint8_t role;
    uint8_t tune_tries;  // connection parameter requests made (tune_link)
    bool kbd_sub;        // the host subscribed to the keyboard input report
    int64_t since;
    int64_t tune_at;     // next request not before
} link_t;
#define LINK_NONE ((link_t){BLE_HS_CONN_HANDLE_NONE, ROLE_NEW, 0, false, 0, 0})
static link_t s_links[LINKS_MAX] = {LINK_NONE, LINK_NONE};
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;  // the computer's link
static bool s_pair_keep;       // the nearby window adds a connected phone (pairing kept)
// Input report handles (found as the HID service registers): reports go
// to the computer's link only, never to the phone (esp_hid would send to
// whichever link came last).
static ble_gatt_register_fn *s_prev_register;
static uint16_t s_rpt_keyboard, s_rpt_consumer;
static int64_t s_secure_since;  // when the link last became secure
static int64_t s_sub_since;     // when the computer subscribed to the keyboard
static int64_t s_fast_adv_until; // quick advertising after start / a disconnect
static bool s_pairing;
static bool s_pair_nearby;     // the window adds a trusted nearby device, not a computer
static bool s_nearby_added;    // ...and one was added
static bool s_nearby_full;     // ...or the list was full
static int64_t s_pair_until;
// Pairing (v0.19.0): the other device and the Sticky show the same 6-digit
// code; the owner clicks Connect there and taps Yes, connect here (numeric
// comparison), each step its own page. s_pin_wanted: a code is up waiting
// for the owner's answer (s_code_kind says which kind).
static bool s_pin_wanted;
static bool s_pin_entered;     // ...answered Yes (ble_keyboard_answer_code)
static uint32_t s_code;
static ble_code_kind_t s_code_kind;
static uint16_t s_pair_conn = BLE_HS_CONN_HANDLE_NONE;  // the link being paired
static ble_pair_result_t s_pair_result;
static bool s_adv_fast;        // the advertising running is the quick kind
static bool s_adv_disc;        // ...and discoverable (a pairing window)
static bool s_adv_sparse;      // ...or the slow kind, beside a connected computer
static bool s_just_paired;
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

static int links_used(void)
{
    int n = 0;
    for (int i = 0; i < LINKS_MAX; i++) n += s_links[i].h != BLE_HS_CONN_HANDLE_NONE;
    return n;
}

static link_t *link_of(uint16_t h)
{
    for (int i = 0; i < LINKS_MAX; i++) {
        if (s_links[i].h == h && h != BLE_HS_CONN_HANDLE_NONE) return &s_links[i];
    }
    return NULL;
}

// The connected phone's link: ask for a short supervision timeout, so a
// phone that leaves is noticed within ~2 s.
static void phone_link_up(uint16_t h, const struct ble_gap_conn_desc *desc)
{
    lock();
    link_t *l = link_of(h);
    if (l) l->role = ROLE_PHONE;
    unlock();
    ble_nearby_link(desc->peer_id_addr.val, true, 0);
    ESP_LOGI(TAG, "trusted phone connected");
}

// Computers kept: at most BLE_KEYBOARD_MAX_HOSTS (the oldest goes); the
// connected phones' pairings don't count.
static int pc_peers(ble_addr_t *out, int max)
{
    ble_addr_t all[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
    int count = 0, n = 0;
    if (ble_store_util_bonded_peers(all, &count, MYNEWT_VAL(BLE_STORE_MAX_BONDS)) != 0) return 0;
    for (int i = 0; i < count && n < max; i++) {
        if (!ble_nearby_is_linked(all[i].val)) out[n++] = all[i];
    }
    return n;
}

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

static bool link_settling(void)
{
    for (int i = 0; i < LINKS_MAX; i++) {
        if (s_links[i].h != BLE_HS_CONN_HANDLE_NONE && s_links[i].role == ROLE_NEW) return true;
    }
    return false;
}

// A connected phone in the trusted list that is not connected now.
static bool phone_missing(void)
{
    const int n = ble_nearby_count();
    for (int i = 0; i < n; i++) {
        ble_nearby_info_t info;
        if (ble_nearby_get(i, &info) && info.linked && !info.connected) return true;
    }
    return false;
}

// Advertise only when a link is wanted (v0.18.2). v0.17.0-v0.18.1 kept
// advertising while the computer was connected, so a second link could
// come in at any time; Tom's Windows PC then dropped its own link ~12-15 s
// after connecting, again and again (the log's "disconnected (520)"), so
// taps typed nothing until it came back. Now, with a computer connected,
// the Sticky advertises only while a pairing window is open or a trusted
// Connect Phone is away. Never while a new link is still pairing (v0.17.0:
// that broke Windows pairing).
static bool adv_wanted(bool missing)
{
    if (!s_started || links_used() >= LINKS_MAX || link_settling()) return false;
    // A code is up: nobody else may even connect until that pairing ends.
    if (s_pair_conn != BLE_HS_CONN_HANDLE_NONE) return false;
    if (s_conn == BLE_HS_CONN_HANDLE_NONE || s_pairing) return true;
    return missing;
}

static void advertise(void)
{
    const bool missing = phone_missing();
    lock();
    const bool want = adv_wanted(missing);
    // Discoverable (limited) only while a pairing window is open: Windows
    // and Android list a discoverable keyboard as "ready to pair", and with
    // the window closed that pairing can only fail (docs/BLUETOOTH.md).
    // Otherwise connectable but not discoverable: saved computers and a
    // connected phone reconnect by address. Quick (20-30 ms) while pairing
    // and for 30 s after start or a disconnect, so reconnecting is fast.
    const bool disc = s_pairing;
    const bool pc_up = s_conn != BLE_HS_CONN_HANDLE_NONE;
    const bool fast = s_pairing || (!pc_up && esp_timer_get_time() < s_fast_adv_until);
    // With the computer connected (only a Connect Phone is called back),
    // advertise sparingly: the radio's time goes to the computer's link.
    const bool sparse = !s_pairing && pc_up;
    unlock();
    if (ble_gap_adv_active()) {
        if (want && fast == s_adv_fast && disc == s_adv_disc && sparse == s_adv_sparse) return;
        ble_gap_adv_stop();
    }
    if (!want) return;
    struct ble_hs_adv_fields fields = {0};
    fields.flags = (disc ? BLE_HS_ADV_F_DISC_LTD : 0) | BLE_HS_ADV_F_BREDR_UNSUP;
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
    params.disc_mode = disc ? BLE_GAP_DISC_MODE_LTD : BLE_GAP_DISC_MODE_NON;
    params.itvl_min = BLE_GAP_ADV_ITVL_MS(fast ? 20 : sparse ? 500 : 100);
    params.itvl_max = BLE_GAP_ADV_ITVL_MS(fast ? 30 : sparse ? 700 : 150);
    rc = ble_gap_adv_start(BLE_OWN_ADDR_PUBLIC, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
    if (rc == 0) {
        s_adv_fast = fast;
        s_adv_disc = disc;
        s_adv_sparse = sparse;
    }
    if (rc != 0 && rc != BLE_HS_EALREADY) ESP_LOGW(TAG, "advertising: %d", rc);
}

// Connection parameters, asked for once a link's role is known and retried
// (the stack runs one request at a time, a host may refuse): the computer
// gets a short interval so key reports go out at once and typing is quick
// (Tom, v0.18.1: "like watching paint dry"); a connected phone a 2 s
// supervision timeout so the Sticky notices within ~2 s that it left.
#define TUNE_TRIES 4
static void tune_link(link_t *l, int64_t now)
{
    if (l->role == ROLE_NEW || l->tune_tries >= TUNE_TRIES || now < l->tune_at) return;
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(l->h, &desc) != 0) return;
    const bool pc = l->role == ROLE_PC;
    if (pc ? desc.conn_itvl <= 12 : desc.supervision_timeout <= 200) {
        l->tune_tries = TUNE_TRIES;  // already fine
        return;
    }
    const struct ble_gap_upd_params pc_params = {
        .itvl_min = 9, .itvl_max = 12,   // 11.25-15 ms (Apple's HID minimum; Windows takes it)
        .latency = 0,
        .supervision_timeout = 500,      // 5 s
    };
    const struct ble_gap_upd_params phone_params = {
        .itvl_min = 24, .itvl_max = 40,  // 30-50 ms
        .latency = 4,
        .supervision_timeout = 200,      // 2 s
    };
    const int rc = ble_gap_update_params(l->h, pc ? &pc_params : &phone_params);
    l->tune_tries++;
    l->tune_at = now + 5 * 1000000LL;
    ESP_LOGI(TAG, "%s link: interval %u ms, asking for %s (%d)", pc ? "computer" : "phone",
             (unsigned)(desc.conn_itvl * 5 / 4), pc ? "11.25-15 ms" : "a 2 s timeout", rc);
}

// A phone (or other device) paired in the nearby window: keep its address
// and Identity Resolving Key in the trusted list, then forget the pairing
// itself - it is not a keyboard computer.
static void nearby_capture(const struct ble_gap_conn_desc *desc, bool keep)
{
    struct ble_store_key_sec key = {0};
    struct ble_store_value_sec value = {0};
    key.peer_addr = desc->peer_id_addr;
    const bool have = ble_store_read_peer_sec(&key, &value) == 0;
    const uint8_t *irk = have && value.irk_present ? value.irk : NULL;
    char name[BLE_NEARBY_NAME_MAX + 1];
    snprintf(name, sizeof name, "Phone %d", ble_nearby_count() + 1);
    const esp_err_t err = ble_nearby_add(desc->peer_id_addr.val, desc->peer_id_addr.type, irk, name, keep);
    memset(&value, 0, sizeof value);
    // A listened-for phone's pairing goes; a connected phone keeps it.
    if (!keep || err != ESP_OK) ble_store_util_delete_peer(&desc->peer_id_addr);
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

static int gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    struct ble_gap_conn_desc desc;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            lock();
            link_t *l = NULL;
            for (int i = 0; i < LINKS_MAX && l == NULL; i++) {
                if (s_links[i].h == BLE_HS_CONN_HANDLE_NONE) l = &s_links[i];
            }
            if (l) {
                *l = LINK_NONE;
                l->h = event->connect.conn_handle;
                l->since = esp_timer_get_time();
            }
            unlock();
            if (l == NULL) {
                ble_gap_terminate(event->connect.conn_handle, BLE_ERR_CONN_LIMIT);
                return 0;
            }
            ESP_LOGI(TAG, "connected (link %u)", (unsigned)event->connect.conn_handle);
            if (event->connect.conn_handle > MYNEWT_VAL(BLE_MAX_CONNECTIONS)) {
                ESP_LOGE(TAG, "link number past the stack's tables: raise BT_NIMBLE_MAX_CONNECTIONS");
            }
        }
        advertise();  // a link is still free: stay findable
        return 0;
    case BLE_GAP_EVENT_DISCONNECT: {
        const uint16_t h = event->disconnect.conn.conn_handle;
        lock();
        link_t *l = link_of(h);
        const bool phone = l && l->role == ROLE_PHONE;
        if (l) *l = LINK_NONE;
        if (h == s_conn) s_conn = BLE_HS_CONN_HANDLE_NONE;
        s_fast_adv_until = esp_timer_get_time() + 30 * 1000000LL;
        if (h == s_pair_conn) {
            // A pairing that broke off before it finished.
            if (s_pairing && s_pair_result == BLE_PAIR_NONE) {
                s_pair_result = s_pin_entered ? BLE_PAIR_WRONG_PIN : BLE_PAIR_STOPPED;
                s_pairing = false;
            }
            s_pin_wanted = false;
            s_pin_entered = false;
            s_pair_conn = BLE_HS_CONN_HANDLE_NONE;
        }
        unlock();
        if (phone) ble_nearby_link(event->disconnect.conn.peer_id_addr.val, false, 0);
        ESP_LOGI(TAG, "%s disconnected (%d: %s)", phone ? "trusted phone" : "link", event->disconnect.reason,
                 reason_text(event->disconnect.reason));
        advertise();
        return 0;
    }
    case BLE_GAP_EVENT_ADV_COMPLETE:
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
    case BLE_GAP_EVENT_ENC_CHANGE:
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
        if (event->enc_change.status == 0 && ble_gap_conn_find(event->enc_change.conn_handle, &desc) == 0 &&
            desc.sec_state.bonded && desc.sec_state.authenticated) {
            const uint16_t h = event->enc_change.conn_handle;
            lock();
            // Only the link the PIN was typed for: a saved computer coming
            // back meanwhile is not the new device.
            const bool new_pairing = s_pairing && s_pin_entered && s_pair_conn == h;
            const bool nearby = s_pairing && s_pair_nearby;
            const bool keep = s_pair_keep;
            if (new_pairing) {
                s_just_paired = !nearby;
                s_pairing = false;
                s_pin_wanted = false;
                s_pin_entered = false;
                s_pair_conn = BLE_HS_CONN_HANDLE_NONE;
                s_pair_result = BLE_PAIR_OK;
            }
            unlock();
            if (nearby && new_pairing) {
                nearby_capture(&desc, keep);
                // A connected phone stays; a listened-for one goes.
                if (keep && ble_nearby_is_linked(desc.peer_id_addr.val)) {
                    phone_link_up(h, &desc);
                    advertise();
                } else {
                    ble_gap_terminate(h, BLE_ERR_REM_USER_CONN_TERM);
                }
                return 0;
            }
            if (ble_nearby_is_linked(desc.peer_id_addr.val)) {
                phone_link_up(h, &desc);  // a connected phone back: never typed to
                advertise();
                return 0;
            }
            // A computer. A saved one coming back while the phone's window
            // is open keeps its link if the other one is still free for the
            // phone (v0.18.1 always dropped it, and Tom's PC came back every
            // second or two, crowding out the phone).
            lock();
            const uint16_t old = s_conn != BLE_HS_CONN_HANDLE_NONE && s_conn != h ? s_conn : BLE_HS_CONN_HANDLE_NONE;
            const bool room_for_phone = !nearby || links_used() < LINKS_MAX;
            // One computer at a time: a newly paired one takes over.
            const bool take = (old == BLE_HS_CONN_HANDLE_NONE && room_for_phone) || new_pairing;
            link_t *l = link_of(h);
            if (take) {
                s_conn = h;
                if (l) l->role = ROLE_PC;
                s_secure_since = esp_timer_get_time();
            }
            unlock();
            if (!take) {
                ESP_LOGI(TAG, "%s: dropping this computer for now",
                         room_for_phone ? "another computer is connected" : "the phone's window is open");
                ble_gap_terminate(h, BLE_ERR_REM_USER_CONN_TERM);
                return 0;
            }
            if (old != BLE_HS_CONN_HANDLE_NONE) {
                ESP_LOGI(TAG, "the new computer takes over from the connected one");
                ble_gap_terminate(old, BLE_ERR_REM_USER_CONN_TERM);
            }
            if (new_pairing) trim_computers(&desc.peer_id_addr);
            ESP_LOGI(TAG, "secure link");
            advertise();  // the other link (a phone) may connect now
        } else if (event->enc_change.status == 0 &&
                   ble_gap_conn_find(event->enc_change.conn_handle, &desc) == 0) {
            // Encrypted without a passkey (a "Just Works" pairing from a
            // computer with no keyboard or screen): never keep that bond.
            ESP_LOGW(TAG, "unauthenticated pairing (no code): forgetting it and disconnecting");
            lock();
            if (s_pairing && s_pair_result == BLE_PAIR_NONE) {
                s_pair_result = BLE_PAIR_NO_CODE;
                s_pairing = false;
            }
            unlock();
            ble_store_util_delete_peer(&desc.peer_id_addr);
            ble_gap_terminate(event->enc_change.conn_handle, BLE_ERR_AUTH_FAIL);
        } else {
            // E.g. a phone added as a nearby device, whose pairing the
            // Sticky has forgotten: free the one connection at once.
            ESP_LOGW(TAG, "link not secured (%d)", event->enc_change.status);
            lock();
            if (s_pairing && s_pair_conn == event->enc_change.conn_handle && s_pair_result == BLE_PAIR_NONE) {
                // SM error 4 (confirm value failed) = the codes differed or
                // were typed wrong; 13 = nobody answered within 30 s.
                const int st = event->enc_change.status & 0xFF;
                s_pair_result = st == 4 ? BLE_PAIR_WRONG_PIN
                              : st == 13             ? BLE_PAIR_TIMEOUT
                                                     : BLE_PAIR_STOPPED;
                s_pairing = false;
            }
            unlock();
            ble_gap_terminate(event->enc_change.conn_handle, BLE_ERR_AUTH_FAIL);
        }
        return 0;
    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        // A device pairs: only while the owner's pairing window is open, and
        // only with a code (MITM protection): numeric comparison with
        // Windows and Android (both show the code; nothing is typed), or -
        // from a device that only has a keyboard - the Sticky shows a code
        // to type there. Nothing is sent until the owner answers on the
        // Sticky (never auto-accepted: that answer is what stops a stranger
        // pairing in the window).
        struct ble_sm_io io = {0};
        lock();
        const bool open = s_pairing && esp_timer_get_time() < s_pair_until;
        const uint8_t action = event->passkey.params.action;
        // One pairing per window, on one link (Tom, 2026-12-17: "Make sure
        // the same code is not offered to other nearby devices ... Another
        // device connecting would be catastrophic"). Once a code is up for
        // one link, every other pairing is refused, other new links are
        // dropped and advertising stops (adv_wanted); the window closes
        // after this one pairing, whatever its outcome. Each code comes
        // from this link's own key exchange (numeric comparison), so no
        // other device could show it anyway.
        const bool busy = s_pair_conn != BLE_HS_CONN_HANDLE_NONE && s_pair_conn != event->passkey.conn_handle;
        const bool ok = open && !busy && (action == BLE_SM_IOACT_NUMCMP || action == BLE_SM_IOACT_DISP);
        uint16_t drop[LINKS_MAX];
        int ndrop = 0;
        if (ok) {
            for (int i = 0; i < LINKS_MAX; i++) {
                if (s_links[i].h != BLE_HS_CONN_HANDLE_NONE && s_links[i].h != event->passkey.conn_handle &&
                    s_links[i].role == ROLE_NEW) {
                    drop[ndrop++] = s_links[i].h;
                }
            }
        }
        if (ok) {
            s_pin_wanted = true;
            s_pin_entered = false;
            s_pair_conn = event->passkey.conn_handle;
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
        for (int i = 0; i < ndrop; i++) {
            ESP_LOGW(TAG, "another new link (%u) while pairing: dropped", (unsigned)drop[i]);
            ble_gap_terminate(drop[i], BLE_ERR_REM_USER_CONN_TERM);
        }
        if (ok) advertise();  // stops: nobody else connects while the code is up
        if (!ok) {
            ESP_LOGW(TAG, "pairing refused (%s, action %d)",
                     busy ? "another device is pairing" : open ? "no code" : "pairing mode off", action);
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
        // Windows drops key reports until it has subscribed to the keyboard
        // report (ble_gatts_notify_custom sends regardless): typing waits for
        // this - on a reconnect it comes as RESTORE right after encryption.
        if (event->subscribe.attr_handle == s_rpt_keyboard && s_rpt_keyboard != 0) {
            lock();
            link_t *l = link_of(event->subscribe.conn_handle);
            if (l) l->kbd_sub = event->subscribe.cur_notify;
            if (event->subscribe.cur_notify) s_sub_since = esp_timer_get_time();
            unlock();
            ESP_LOGI(TAG, "keyboard reports %s (reason %d)", event->subscribe.cur_notify ? "on" : "off",
                     event->subscribe.reason);
        }
        return 0;
    case BLE_GAP_EVENT_REPEAT_PAIRING:
        // A saved computer pairs again (it forgot us): allowed while pairing.
        if (s_pairing && ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0) {
            ble_store_util_delete_peer(&desc.peer_id_addr);
            return BLE_GAP_REPEAT_PAIRING_RETRY;
        }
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
        s_started = true;
        advertise();
        ble_nearby_host_ready();
    }
}

// Notes the input reports' handles from their Report Reference descriptors
// (report ID, type 1 = input), after esp_hid's own bookkeeping.
static void gatt_registered(struct ble_gatt_register_ctxt *ctxt, void *arg)
{
    if (s_prev_register) s_prev_register(ctxt, arg);
    if (ctxt->op != BLE_GATT_REGISTER_OP_DSC || ble_uuid_u16(ctxt->dsc.dsc_def->uuid) != 0x2908 ||
        ctxt->dsc.dsc_def->arg == NULL) {
        return;
    }
    struct os_mbuf *om = NULL;
    uint8_t ref[2] = {0};
    if (ble_att_svr_read_local(ctxt->dsc.handle, &om) != 0) return;
    ble_hs_mbuf_to_flat(om, ref, sizeof ref, NULL);
    os_mbuf_free_chain(om);
    const uint16_t handle = *(const uint16_t *)ctxt->dsc.dsc_def->arg;
    if (ref[1] != 1) return;
    if (ref[0] == REPORT_ID_KEYBOARD) s_rpt_keyboard = handle;
    if (ref[0] == REPORT_ID_CONSUMER) s_rpt_consumer = handle;
}

static void host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

// Housekeeping every second: close the pairing window when it runs out and
// drop a link that never became secure (only bonded computers may stay).
static void tick(void *arg)
{
    (void)arg;
    lock();
    const int64_t now = esp_timer_get_time();
    uint16_t refuse = BLE_HS_CONN_HANDLE_NONE;
    if (s_pairing && now >= s_pair_until) {
        s_pairing = false;
        s_pair_nearby = false;
        if (s_pair_result == BLE_PAIR_NONE) s_pair_result = s_pin_wanted ? BLE_PAIR_TIMEOUT : BLE_PAIR_NOTHING;
        if (s_pin_wanted) refuse = s_pair_conn;
        s_pin_wanted = false;
        s_pin_entered = false;
    }
    link_t links[LINKS_MAX];
    memcpy(links, s_links, sizeof links);
    const bool showing = s_pairing && (s_pin_wanted || s_pin_entered);
    unlock();
    // Connection parameters for links whose role is known (outside our
    // lock: NimBLE takes its own).
    for (int i = 0; i < LINKS_MAX; i++) {
        if (links[i].h == BLE_HS_CONN_HANDLE_NONE) continue;
        tune_link(&links[i], now);
        lock();
        link_t *l = link_of(links[i].h);
        if (l) {
            l->tune_tries = links[i].tune_tries;
            l->tune_at = links[i].tune_at;
        }
        unlock();
    }
    if (refuse != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(refuse, BLE_ERR_AUTH_FAIL);
    advertise();  // starts / stops / changes speed as needed
    for (int i = 0; i < LINKS_MAX; i++) {
        const link_t *l = &links[i];
        if (l->h == BLE_HS_CONN_HANDLE_NONE) continue;
        // A link that never secured goes after 20 s - also while the window
        // is open (it kept the Sticky from advertising), unless a code is
        // on screen for the owner.
        if (l->role == ROLE_NEW && !showing && now - l->since > SECURE_WITHIN_US && !link_secure(l->h)) {
            ESP_LOGW(TAG, "dropping a link that never secured");
            ble_gap_terminate(l->h, BLE_ERR_REM_USER_CONN_TERM);
        } else if (l->role == ROLE_PHONE) {
            // Still here: note it (and its signal) every second.
            struct ble_gap_conn_desc desc;
            int8_t rssi = 0;
            if (ble_gap_conn_find(l->h, &desc) == 0) {
                ble_gap_conn_rssi(l->h, &rssi);
                ble_nearby_link(desc.peer_id_addr.val, true, rssi);
            }
        }
    }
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
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_DISP_YES_NO;  // see pairing_window()
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_sc_only = 1;  // LE Secure Connections with 128-bit keys only
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    err = esp_hidd_dev_init(&s_config, ESP_HID_TRANSPORT_BLE, hidd_event, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HID did not start: %s", esp_err_to_name(err));
        return err;
    }
    s_prev_register = ble_hs_cfg.gatts_register_cb;
    ble_hs_cfg.gatts_register_cb = gatt_registered;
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
    out->connected = conn != BLE_HS_CONN_HANDLE_NONE;
    out->pairing = s_pairing;
    out->code_kind = s_pairing && s_pin_wanted ? s_code_kind : BLE_CODE_NONE;
    out->code = s_pairing && s_pin_wanted ? s_code : 0;
    out->code_answered = s_pairing && s_pin_entered;
    out->pair_result = s_pair_result;
    const int64_t left = s_pair_until - esp_timer_get_time();
    out->pairing_left_s = s_pairing && left > 0 ? (uint16_t)((left + 999999) / 1000000) : 0;
    out->just_paired = s_just_paired;
    out->pairing_nearby = s_pairing && s_pair_nearby;
    out->pairing_keep = s_pairing && s_pair_nearby && s_pair_keep;
    out->nearby_added = s_nearby_added;
    out->nearby_full = s_nearby_full;
    out->typing = s_keys != NULL;
    unlock();
    out->secure = link_secure(conn);
}

// Opens or closes a pairing window (for a computer, or a trusted nearby
// phone). Closing it while a pairing is under way drops that link.
static esp_err_t pairing_window(bool open, bool nearby, bool keep)
{
    if (!s_started) return ESP_ERR_INVALID_STATE;
    lock();
    const uint16_t pairing_conn = !open && s_pairing ? s_pair_conn : BLE_HS_CONN_HANDLE_NONE;
    s_pairing = open;
    s_pair_nearby = open && nearby;
    s_pair_keep = open && nearby && keep;
    // Display + Yes/No: Windows and Android show the same code as the
    // Sticky (numeric comparison) - no typing anywhere (Tom, 2026-12-17:
    // "even better if there were no typing at all"; he refused typing on the
    // Sticky). Display Only (v0.18.5) gave a code-less pairing with Windows,
    // which is refused ("Try again" at once). NimBLE's method tables are in
    // ble_sm_sc.c.
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_DISP_YES_NO;
    s_pair_until = esp_timer_get_time() + BLE_KEYBOARD_PAIR_SECONDS * 1000000LL;
    s_pin_wanted = false;
    s_pin_entered = false;
    s_pair_conn = BLE_HS_CONN_HANDLE_NONE;
    if (open) {
        s_pair_result = BLE_PAIR_NONE;
        s_just_paired = false;
        s_nearby_added = false;
        s_nearby_full = false;
    }
    const uint16_t conn = s_conn;
    const int used = links_used();
    unlock();
    if (pairing_conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(pairing_conn, BLE_ERR_REM_USER_CONN_TERM);
    // A phone with both links busy: the computer steps aside while it pairs
    // (it reconnects once the window closes).
    if (open && nearby && used >= LINKS_MAX && conn != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    }
    advertise();  // discoverable and quick while open
    return ESP_OK;
}

esp_err_t ble_keyboard_pair(bool open)
{
    return pairing_window(open, false, false);
}

esp_err_t ble_keyboard_pair_nearby(bool open, bool keep)
{
    return pairing_window(open, true, keep);
}

esp_err_t ble_keyboard_answer_code(bool yes)
{
    if (s_mux == NULL) return ESP_ERR_INVALID_STATE;
    lock();
    const bool waiting = s_pairing && s_pin_wanted && !s_pin_entered && s_code_kind == BLE_CODE_COMPARE;
    const uint16_t conn = waiting ? s_pair_conn : BLE_HS_CONN_HANDLE_NONE;
    if (waiting) {
        s_pin_entered = yes;
        if (!yes) {
            s_pair_result = BLE_PAIR_WRONG_PIN;
            s_pairing = false;
        }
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
    const bool have = s_conn != BLE_HS_CONN_HANDLE_NONE && ble_gap_conn_find(s_conn, &desc) == 0;
    for (int i = 0; i < count; i++) {
        for (int b = 0; b < 6; b++) addr[i][b] = peers[i].val[5 - b];
        connected[i] = have && ble_addr_cmp(&desc.peer_id_addr, &peers[i]) == 0;
    }
    return count;
}

// Forgets a bonded device and drops its link. ble_gap_unpair also takes
// the device's key out of the radio's resolving list (otherwise a phone
// forgotten from "Listen For Phone" stays resolved by the radio until a
// restart - docs/BLUETOOTH.md), but refuses (BLE_HS_EBUSY) while the Sticky
// advertises or scans (v0.18.2's Forget left the computer saved): both are
// stopped around it, and the store records are deleted directly if it
// still fails.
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
    if (index < 0 || index >= count) {
        return ESP_ERR_NOT_FOUND;
    }
    return ble_keyboard_unpair(peers[index].val, peers[index].type);
}

// --------------------------------------------------------------- typing ----

// Tom's first hardware test (v0.15): the first Type sent a key press whose
// release was lost - the computer auto-repeated the last letter ~100 times
// and the keyboard hung for a while. Reports were sent every 15 ms whatever
// the connection's pace; when NimBLE ran out of buffers the release failed
// and typing just stopped. Now each report waits at least one connection
// interval, a failed report is retried (a release is never given up while
// the link lasts), every job starts and ends with "all keys up", and typing
// waits until a fresh secure link has settled.

#define SETTLE_US      (300LL * 1000)    // after the computer subscribed
#define WAIT_READY_US  (10000LL * 1000)  // an early tap waits this long for the computer
#define RETRY_FOR_US   (3000LL * 1000)  // keep retrying a report this long

// The connection interval in ms (at least 8): reports go no faster.
static uint32_t conn_interval_ms(void)
{
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(s_conn, &desc) != 0) return 15;
    const uint32_t ms = (uint32_t)desc.conn_itvl * 5 / 4;  // 1.25 ms units
    return ms < 8 ? 8 : ms > 60 ? 60 : ms;
}

// One report, retried while the link lasts (NimBLE out of buffers).
static bool send_report(uint8_t id, uint8_t *data, size_t len)
{
    const int64_t give_up = esp_timer_get_time() + RETRY_FOR_US;
    while (true) {
        const uint16_t conn = s_conn;
        if (!link_secure(conn)) return false;
        const uint16_t handle = id == REPORT_ID_KEYBOARD ? s_rpt_keyboard : s_rpt_consumer;
        if (handle == 0) return false;
        struct os_mbuf *om = ble_hs_mbuf_from_flat(data, len);
        // The stack frees om, sent or not.
        if (om != NULL && ble_gatts_notify_custom(conn, handle, om) == 0) return true;
        if (esp_timer_get_time() > give_up) return false;
        vTaskDelay(pdMS_TO_TICKS(conn_interval_ms()));
    }
}

static bool send_keys(uint8_t mod, uint8_t usage)
{
    uint8_t report[8] = {mod, 0, usage, 0, 0, 0, 0, 0};
    return send_report(REPORT_ID_KEYBOARD, report, sizeof report);
}

static bool send_consumer(uint16_t usage)
{
    uint8_t report[2] = {(uint8_t)usage, (uint8_t)(usage >> 8)};
    return send_report(REPORT_ID_CONSUMER, report, sizeof report);
}

static bool pc_ready(void);

static void type_task(void *arg)
{
    (void)arg;
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        // Typing starts once the computer is ready: a secure link whose
        // host subscribed to the keyboard report (v0.18.4; a fixed 1.5 s
        // after encryption sent the first taps into the void while Windows
        // was still setting up). A tap made while the computer reconnects
        // waits up to 10 s for it.
        const int64_t give_up = esp_timer_get_time() + WAIT_READY_US;
        while (!pc_ready() && !s_cancel && esp_timer_get_time() < give_up) vTaskDelay(pdMS_TO_TICKS(50));
        if (!pc_ready() || s_cancel) {
            ESP_LOGW(TAG, "typing dropped: no computer ready within 10 s");
            lock();
            wipe_keys();
            s_cancel = false;
            unlock();
            continue;
        }
        lock();
        const int64_t settle = s_sub_since + SETTLE_US - esp_timer_get_time();
        unlock();
        if (settle > 0) vTaskDelay(pdMS_TO_TICKS((uint32_t)(settle / 1000) + 1));
        ble_nearby_pause_scan(true);  // the scan shares the radio: not while typing
        // v0.18.2 (Tom: v0.18.1 typed "like watching paint dry"): each
        // report used to wait at least 15 ms or a whole connection interval
        // (the PC's was often 30-50 ms or more), twice per key. Now a key's
        // press and release are queued together - the radio sends several
        // reports in one connection event, in order, and a report the stack
        // has no room for is retried (send_report), so a release is never
        // lost - then one connection interval passes (7.5-15 ms asked for by
        // tune_link): ~65-130 keys a second. If the computer keeps a longer
        // interval, up to 4 keys go per interval (8 reports, well inside
        // NimBLE's 24 buffers). Typing Slow keeps 60 ms gaps for remote
        // desktops and virtual machines.
        const uint32_t itvl = conn_interval_ms();
        const TickType_t gap = pdMS_TO_TICKS(s_slow ? 60 : itvl);
        // v0.18.6: two keys (4 reports) per interval even at 15 ms - the
        // radio sends several reports per connection event; a report with
        // no buffer free is retried, so nothing is lost by queueing more.
        const size_t per_gap = s_slow ? 1 : itvl >= 32 ? 6 : itvl >= 16 ? 4 : 2;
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
            // Media keys and Slow typing: let the press register first.
            if (media || s_slow) vTaskDelay(media ? pdMS_TO_TICKS(itvl > 20 ? itvl : 20) : gap);
            // Always let go, even after a failed press.
            const bool up = media ? send_consumer(0) : send_keys(0, 0);
            ok = ok && up;
            sent++;
            if (sent % per_gap == 0 || media) vTaskDelay(gap);
        }
        // Counts and times only - never what was typed.
        const uint32_t ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
        ESP_LOGI(TAG, "typed %u keys in %u ms (%u a second, link interval %u ms)", (unsigned)sent, (unsigned)ms,
                 (unsigned)(ms ? sent * 1000 / ms : 0), (unsigned)itvl);
        if (!ok) {
            ESP_LOGW(TAG, "typing stopped: the link went away");
            send_keys(0, 0);  // one more try at "all up"
            send_consumer(0);
        }
        ble_nearby_pause_scan(false);
        lock();
        wipe_keys();
        s_cancel = false;
        unlock();
    }
}

// The computer can take key reports: secure, and subscribed to the keyboard.
static bool pc_ready(void)
{
    lock();
    const uint16_t conn = s_conn;
    const link_t *l = link_of(conn);
    const bool sub = l != NULL && l->kbd_sub;
    unlock();
    return sub && link_secure(conn);
}

// A computer may be about to be ready: one is connected, or one is saved
// (it reconnects on its own when it sees the Sticky).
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
    if (!ready && !pc_expected()) return ESP_ERR_INVALID_STATE;
    if (count == 0 || count > KEYS_MAX) return ESP_ERR_INVALID_ARG;
    lock();
    if (s_keys != NULL) {
        unlock();
        return ESP_ERR_INVALID_SIZE;
    }
    if (s_type_task == NULL && xTaskCreate(type_task, "type", 3072, NULL, 3, &s_type_task) != pdPASS) {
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

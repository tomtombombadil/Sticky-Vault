// Sticky Vault - Bluetooth LE keyboard. See ble_keyboard.h.
//
// - The HID database is ESP-IDF's (esp_hidd_dev_init -> NimBLE's
//   ble_svc_hid). Changing its attribute layout breaks saved pairings: raise
//   GATT_LAYOUT then (last: v0.24.0, battery level notifications).
// - Pairing is the standard keyboard way (Tom, 2026-12-31): the Sticky is
//   Keyboard Only, so the computer shows a 6-digit code and the owner types it
//   on the Sticky (LE Secure Connections passkey entry, MITM, bonding). The
//   Sticky's holder completes the pairing; nothing to confirm on the
//   computer. Only inside the owner's pairing window; a pairing without a
//   code is refused.
// - Key reports go straight to the computer's own link
//   (ble_gatts_notify_custom), not through esp_hidd_dev_input_set():
//   esp_hid tracks only the link that connected last.
// - Two links: the computer stays connected while another one pairs.
// - Typing waits only for a bonded, code-checked, encrypted link. After a
//   FIRST pairing it also waits (up to 10 s) for the computer to turn the
//   keyboard report on.
// - The log says how each typing job went (log_job) - never which keys, never
//   a short job's length, and never a pairing code.
#include "ble_keyboard.h"

#include <string.h>

#include "bsp_sticky.h"
#include "macro.h"
#include "mbedtls/platform_util.h"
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

#if CONFIG_BT_NIMBLE_LOG_LEVEL < 2
#error "NimBLE would log every key report (a password's length): set CONFIG_BT_NIMBLE_LOG_LEVEL_WARNING"
#endif
#include "host/ble_store.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs.h"
#include "services/bas/ble_svc_bas.h"
#include "services/gap/ble_svc_gap.h"

static const char *TAG = "ble_kbd";

#define NVS_NS              "kbd"
#define GATT_LAYOUT         2  // see forget_old_layout
#define DEVICE_NAME         "Sticky Vault"
#define APPEARANCE_KEYBOARD 0x03C1
#define REPORT_ID_KEYBOARD  1
#define REPORT_ID_CONSUMER  2
#define LINKS_MAX           4      // the chosen device; more only while the pairing window is open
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
    bool secure;           // bonded + authenticated (code-checked) + encrypted
    ble_addr_t peer;       // ...its identity address
    bool computer;         // ...the chosen device: may be typed to
    bool closing;          // ...another one: asked to disconnect
    int64_t told;          // ...when it was told about a new service (see tell_services)
    bool app;              // ...it runs the Sticky Vault app: stays connected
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
static int64_t s_pair_until;
static uint16_t s_pair_conn = BLE_HS_CONN_HANDLE_NONE;  // the link whose code is up
static bool s_code_wanted;      // that computer shows a code: the owner types it here
static bool s_code_sent;        // ...typed, the devices are finishing
static ble_pair_result_t s_pair_result;
static bool s_just_paired;
static int64_t s_refused_at;    // a device tried to pair while the window was closed

// Our own address (see choose_address).
static uint8_t s_own_addr_type = BLE_OWN_ADDR_PUBLIC;

// Advertising as it runs now.
static bool s_adv_fast, s_adv_disc;
#define APPS_MAX BLE_PHONES_MAX
static ble_addr_t s_adv_for[APPS_MAX + 1];  // the only devices it accepts (outside the window)
static int s_adv_for_n;

// Devices running the Sticky Vault app (NVS "apps"). Their link stays, whatever
// device is typed to.
static ble_addr_t s_app[APPS_MAX];
static int s_apps;
// The app test (see app_ask).
static uint16_t s_ask_handle;
static struct {
    uint16_t h;              // the link asked last
    uint8_t ask[16];
    bool waiting;
    int64_t asked, last, dropped, connected;
    unsigned answers, missed, late_ms, total_ms, back, back_total_ms, back_worst_ms;
} s_pt = {.h = BLE_HS_CONN_HANDLE_NONE};
static int64_t s_fast_adv_until;

// The device typed to (Tom, 2026-12-31: choose which pairing is the keyboard).
// Nothing but the owner changes it: no "whoever connected last".
static ble_addr_t s_target;
static bool s_has_target;

// Settings.
static keymap_t s_layout = KEYMAP_US_ANSI;
static ble_speed_t s_speed = BLE_SPEED_NORMAL;

// Typing jobs, oldest first; [0] is the one being typed. Every tap clicks, so
// every tap has to type (Tom, 2026-12-31): quick ones wait their turn here.
#define JOBS_MAX 8
typedef struct {
    keystroke_t *keys;
    size_t n;
} job_t;
static job_t s_job[JOBS_MAX];
static volatile int s_jobs;
static volatile bool s_cancel;  // set under the lock: all jobs go
static TaskHandle_t s_type_task;
static ble_keyboard_done_cb_t s_done_cb;

// Battery level (ble_keyboard_set_battery).
static uint16_t s_battery_handle;
static int s_battery = -1;       // last reading, -1 = none yet
static int s_battery_told = -1;  // what computers were given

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

// The link to type to: the chosen device's, once secure.
static link_t *computer_link(void)
{
    for (int i = 0; i < LINKS_MAX; i++) {
        link_t *l = &s_link[i];
        if (l->h != BLE_HS_CONN_HANDLE_NONE && l->secure && l->computer) return l;
    }
    return NULL;
}

// After s_target changed: which link may be typed to.
static void mark_links_locked(void)
{
    for (int i = 0; i < LINKS_MAX; i++) {
        link_t *l = &s_link[i];
        l->computer = l->h != BLE_HS_CONN_HANDLE_NONE && l->secure && s_has_target &&
                      ble_addr_cmp(&l->peer, &s_target) == 0;
        l->app = false;
        for (int k = 0; k < s_apps; k++) {
            l->app = l->app || (l->h != BLE_HS_CONN_HANDLE_NONE && l->secure && ble_addr_cmp(&l->peer, &s_app[k]) == 0);
        }
    }
}

// Disconnects saved devices that aren't the chosen one: their own on-screen
// keyboards come back, and nothing can be typed there.
static void close_others(void)
{
    uint16_t drop[LINKS_MAX];
    int n = 0;
    lock();
    for (int i = 0; i < LINKS_MAX; i++) {
        link_t *l = &s_link[i];
        if (l->h == BLE_HS_CONN_HANDLE_NONE || !l->secure || l->computer || l->app || l->closing) continue;
        l->closing = true;
        drop[n++] = l->h;
    }
    unlock();
    for (int i = 0; i < n; i++) {
        ESP_LOGI(TAG, "link %u: not the chosen device: disconnecting", (unsigned)drop[i]);
        ble_gap_terminate(drop[i], BLE_ERR_REM_USER_CONN_TERM);
    }
}

static bool any_unsecured(void)
{
    for (int i = 0; i < LINKS_MAX; i++) {
        if (s_link[i].h != BLE_HS_CONN_HANDLE_NONE && !s_link[i].secure) return true;
    }
    return false;
}

static void clear_job(const job_t *j)
{
    volatile uint8_t *p = (volatile uint8_t *)j->keys;
    for (size_t i = 0; i < j->n * sizeof *j->keys; i++) p[i] = 0;
}

// Wipes and removes the oldest job, or all of them.
static void drop_jobs_locked(bool all)
{
    while (s_jobs > 0) {
        clear_job(&s_job[0]);
        free(s_job[0].keys);
        memmove(&s_job[0], &s_job[1], (JOBS_MAX - 1) * sizeof s_job[0]);
        memset(&s_job[JOBS_MAX - 1], 0, sizeof s_job[0]);
        s_jobs--;
        if (!all) break;
    }
}

// ------------------------------------------------------------- settings ----

static void load_settings(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READONLY, &nvs) != ESP_OK) return;
    uint8_t v;
    if (nvs_get_u8(nvs, "layout", &v) == ESP_OK && v < KEYMAP_COUNT) s_layout = (keymap_t)v;
    if (nvs_get_u8(nvs, "speed", &v) == ESP_OK && v < BLE_SPEED_COUNT) {
        s_speed = (ble_speed_t)v;
    } else if (nvs_get_u8(nvs, "slow", &v) == ESP_OK && v != 0) {  // before v0.24.2
        s_speed = BLE_SPEED_SLOW;
    }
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
ble_speed_t ble_keyboard_speed(void) { return s_speed; }

const char *ble_keyboard_speed_name(ble_speed_t speed)
{
    static const char *const names[BLE_SPEED_COUNT] = {"Slow", "Normal", "Fast", "Fastest"};
    return speed < BLE_SPEED_COUNT ? names[speed] : "";
}

void ble_keyboard_set_layout(keymap_t map)
{
    if (map >= KEYMAP_COUNT) return;
    s_layout = map;
    save_u8("layout", (uint8_t)map);
}

void ble_keyboard_set_speed(ble_speed_t speed)
{
    if (speed >= BLE_SPEED_COUNT) return;
    s_speed = speed;
    save_u8("speed", (uint8_t)speed);
}

// ----------------------------------------------------- saved computers ----

// Every bond is a computer.
static int bonded(ble_addr_t *out, int max)
{
    ble_addr_t all[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
    int count = 0;
    if (ble_store_util_bonded_peers(all, &count, MYNEWT_VAL(BLE_STORE_MAX_BONDS)) != 0) return 0;
    int n = 0;
    for (int i = 0; i < count && n < max; i++) out[n++] = all[i];
    return n;
}

// NVS "target": the chosen device (address type + 6 bytes); one byte = none.
static void save_target(void)
{
    uint8_t v[7];
    lock();
    const bool has = s_has_target;
    v[0] = s_target.type;
    memcpy(v + 1, s_target.val, 6);
    unlock();
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READWRITE, &nvs) != ESP_OK) return;
    if (!has) v[0] = 0;
    if (nvs_set_blob(nvs, "target", v, has ? sizeof v : 1) == ESP_OK) nvs_commit(nvs);
    nvs_close(nvs);
}

static void save_apps(void)
{
    uint8_t v[7 * APPS_MAX];
    lock();
    const int n = s_apps;
    for (int i = 0; i < n; i++) {
        v[7 * i] = s_app[i].type;
        memcpy(v + 7 * i + 1, s_app[i].val, 6);
    }
    unlock();
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READWRITE, &nvs) != ESP_OK) return;
    if (n > 0) nvs_set_blob(nvs, "apps", v, 7 * (size_t)n);
    else nvs_erase_key(nvs, "apps");
    nvs_commit(nvs);
    nvs_close(nvs);
}

static void load_apps(void)
{
    uint8_t v[7 * APPS_MAX];
    size_t len = sizeof v;
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READONLY, &nvs) != ESP_OK) return;
    const bool ok = nvs_get_blob(nvs, "apps", v, &len) == ESP_OK;
    nvs_close(nvs);
    if (!ok) return;
    ble_addr_t peers[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
    const int n = bonded(peers, MYNEWT_VAL(BLE_STORE_MAX_BONDS));
    for (size_t k = 0; k + 7 <= len; k += 7) {
        ble_addr_t a = {.type = v[k]};
        memcpy(a.val, v + k + 1, 6);
        for (int i = 0; i < n; i++) {
            if (ble_addr_cmp(&peers[i], &a) == 0) s_app[s_apps++] = a;  // still paired
        }
    }
}

static void load_target(void)
{
    uint8_t v[7];
    size_t len = sizeof v;
    esp_err_t err = ESP_ERR_NVS_NOT_FOUND;
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READONLY, &nvs) == ESP_OK) {
        err = nvs_get_blob(nvs, "target", v, &len);
        nvs_close(nvs);
    }
    ble_addr_t peers[MYNEWT_VAL(BLE_STORE_MAX_BONDS)], want = {0};
    const int n = bonded(peers, MYNEWT_VAL(BLE_STORE_MAX_BONDS));
    bool found = false;
    if (err == ESP_OK && len == sizeof v) {
        want.type = v[0];
        memcpy(want.val, v + 1, 6);
        for (int i = 0; i < n; i++) found = found || ble_addr_cmp(&peers[i], &want) == 0;
    } else if (err == ESP_ERR_NVS_NOT_FOUND && n == 1) {
        want = peers[0];  // from before v0.25.0, when there was nothing to choose
        found = true;
    }
    lock();
    s_target = want;
    s_has_target = found;
    unlock();
    if (found && err != ESP_OK) save_target();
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
// - the chosen device isn't connected: it reconnects by itself (not
//   discoverable: "Add device" lists the Sticky only in the pairing window).
//   The radio's accept list holds only that device, so the other saved ones
//   don't keep connecting and being sent away;
// - it is connected: only while the pairing window is open, so a new
//   device can connect beside it;
// - never while a link is still securing or a code is on screen (one
//   pairing at a time - Tom: nobody else may be offered a code).
// Quick (30-50 ms, the example's "recommended interval") in the window and
// for 30 s after start or a disconnect, then 150-200 ms.
static void advertise(void)
{
    lock();
    const bool window = s_pairing && esp_timer_get_time() < s_pair_until;
    const bool can = s_started && links_used() < LINKS_MAX && !any_unsecured() &&
                      s_pair_conn == BLE_HS_CONN_HANDLE_NONE;
    // Who may connect: the chosen device and the app's, those not here yet.
    ble_addr_t wanted[APPS_MAX + 1];
    int nwanted = 0;
    for (int k = -1; k < s_apps; k++) {
        if (k < 0 && !s_has_target) continue;
        const ble_addr_t *a = k < 0 ? &s_target : &s_app[k];
        bool skip = k >= 0 && s_has_target && ble_addr_cmp(a, &s_target) == 0;
        for (int i = 0; i < LINKS_MAX; i++) {
            skip = skip || (s_link[i].h != BLE_HS_CONN_HANDLE_NONE && s_link[i].secure &&
                            ble_addr_cmp(&s_link[i].peer, a) == 0);
        }
        if (!skip) wanted[nwanted++] = *a;
    }
    const bool want = can && (window || nwanted > 0);
    const bool disc = window;
    const bool fast = window || esp_timer_get_time() < s_fast_adv_until;
    unlock();
    if (ble_gap_adv_active()) {
        if (want && fast == s_adv_fast && disc == s_adv_disc && (disc || (nwanted == s_adv_for_n &&
                     memcmp(wanted, s_adv_for, (size_t)nwanted * sizeof wanted[0]) == 0))) {
            return;
        }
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
    if (!window) {
        rc = ble_gap_wl_set(wanted, (uint8_t)nwanted);
        if (rc == 0) params.filter_policy = BLE_HCI_ADV_FILT_CONN;
        else ESP_LOGW(TAG, "accept list refused (%d): other devices are sent away instead", rc);
    }
    params.itvl_min = BLE_GAP_ADV_ITVL_MS(fast ? 30 : 150);
    params.itvl_max = BLE_GAP_ADV_ITVL_MS(fast ? 50 : 200);
    rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
    if (rc == 0) {
        s_adv_fast = fast;
        s_adv_disc = disc;
        memcpy(s_adv_for, wanted, (size_t)nwanted * sizeof wanted[0]);
        s_adv_for_n = disc ? 0 : nwanted;
        ESP_LOGI(TAG, "advertising (%s, %s)", disc ? "pairing: visible to new devices" : "for the chosen device",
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
    s_code_wanted = false;
    s_code_sent = false;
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
    case 4: return "the code was wrong";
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
        s_pt.connected = slot->since;
    }
    unlock();
    if (slot == NULL) {
        ESP_LOGW(TAG, "link %u refused: all links in use", (unsigned)h);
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
    if (!desc.sec_state.authenticated || !desc.sec_state.bonded) {
        // Encrypted without a code (Just Works) or not saved: never trusted.
        ESP_LOGW(TAG, "link %u: pairing without a code - refused and forgotten", (unsigned)h);
        lock();
        // Another device must not end a pairing that is waiting for its code.
        if (h == s_pair_conn || s_pair_conn == BLE_HS_CONN_HANDLE_NONE) pair_end_locked(BLE_PAIR_NO_CODE);
        unlock();
        ble_store_util_delete_peer(&desc.peer_id_addr);
        ble_gap_terminate(h, BLE_ERR_AUTH_FAIL);
        return;
    }

    lock();
    link_t *l = find_link(h);
    const bool new_pairing = h == s_pair_conn && s_code_sent;
    if (new_pairing) {
        s_just_paired = true;
        pair_end_locked(BLE_PAIR_OK);
        s_pair_result = BLE_PAIR_OK;
        // Typing stays with the device the owner chose: pairing the phone for its app once
        // sent a code to the phone instead of the PC (Tom, 2027-01-01).
        if (!s_has_target) {
            s_target = desc.peer_id_addr;
            s_has_target = true;
        }
    }
    const bool window = s_pairing;
    bool chosen = false;
    if (l != NULL) {
        l->secure = true;
        l->peer = desc.peer_id_addr;
        mark_links_locked();
        chosen = l->computer;
        l->fresh = new_pairing;
        l->secure_at = esp_timer_get_time();
        l->tune_at = l->secure_at + 1000000LL;  // let the host finish setting up first
    }
    unlock();
    if (new_pairing) {
        save_target();
        trim_computers(&desc.peer_id_addr);
    }
    ESP_LOGI(TAG, "link %u: %s", (unsigned)h,
             new_pairing ? "ready (just paired)" : chosen ? "ready (the chosen device)" : "a saved device, not chosen");
    // In the pairing window others may stay: sent away they would be back at once
    // and in the way of the new device. tick() closes them afterwards.
    if (!window) close_others();
}

// The computer shows a code and waits for the owner to type it here.
static int on_passkey(const struct ble_gap_event *event)
{
    const uint16_t h = event->passkey.conn_handle;
    lock();
    const bool window = s_pairing && esp_timer_get_time() < s_pair_until;
    const bool mine = s_pair_conn == BLE_HS_CONN_HANDLE_NONE || s_pair_conn == h;
    const bool ok = window && mine && event->passkey.params.action == BLE_SM_IOACT_INPUT;
    if (ok) {
        s_pair_conn = h;  // from now on no other device can pair
        s_code_wanted = true;
        s_code_sent = false;
    }
    if (!window) s_refused_at = esp_timer_get_time();
    unlock();
    if (!ok) {
        ESP_LOGW(TAG, "link %u: pairing refused (%s)", (unsigned)h,
                 !window ? "pairing mode is off" : !mine ? "another device is pairing" : "no code possible");
        ble_gap_terminate(h, BLE_ERR_AUTH_FAIL);
    } else {
        ESP_LOGI(TAG, "link %u: pairing - the computer shows a code, waiting for it to be typed here", (unsigned)h);
        bsp_buzzer_tone(2000, 120);
    }
    advertise();  // stops while a code is wanted
    return 0;
}

// ------------------------------------------------------------- battery ----
// A computer hears the level when it connects, then only when it passes one
// of these (Tom, 2026-12-31), up or down.
static int battery_band(int percent)
{
    static const uint8_t marks[] = {75, 50, 25, 10, 5};
    int band = 0;
    for (size_t i = 0; i < sizeof marks; i++) band += percent <= marks[i];
    return band;
}

// Hands the newest level to the battery service, which notifies the
// computers that asked for it if it changed.
static void battery_tell(void)
{
    if (s_battery < 0) return;
    s_battery_told = s_battery;
    ble_svc_bas_battery_level_set((uint8_t)s_battery);
}

void ble_keyboard_set_battery(uint8_t percent)
{
    s_battery = percent > 100 ? 100 : percent;
    if (s_started && (s_battery_told < 0 || battery_band(s_battery) != battery_band(s_battery_told))) {
        ESP_LOGI(TAG, "battery %d%%: telling the computer", s_battery);
        battery_tell();
    }
}

// The computer turned battery notifications on (or the Sticky remembered that
// it had): Windows shows its old value until it is told, so always send one.
static void battery_send(uint16_t h)
{
    if (s_battery_told < 0) return;
    const uint8_t level = (uint8_t)s_battery_told;
    struct os_mbuf *om = ble_hs_mbuf_from_flat(&level, sizeof level);
    if (om != NULL) ble_gatts_notify_custom(h, s_battery_handle, om);  // frees om
}

// ------------------------------------------- the app's service (a test) ----
// Measures how fast and how reliably a phone answers (docs/SPEC.md, step 2).
// The app writes one byte 1 to "answer" when it listens; "ask" then notifies 16
// random bytes, which it writes back to "answer". Only
// over a paired, code-checked, encrypted link. The Phone Key uses the same two (KEY_ASK).
// Registered after the keyboard's services, so their handles don't move.
// 5f7a0001-6c1e-4b0e-9a55-53746963 6b79: service, ...0002 ask, ...0003 answer.
#define APP_UUID(n) BLE_UUID128_INIT(0x79, 0x6b, 0x63, 0x69, 0x74, 0x53, 0x55, 0x9a, 0x0e, 0x4b, 0x1e, 0x6c, n, 0x00, 0x7a, 0x5f)
#define ASK_EVERY_US    (5 * 60 * 1000000LL)
#define NO_ANSWER_US    (30 * 1000000LL)
static const ble_uuid128_t k_app_svc = APP_UUID(1), k_app_ask = APP_UUID(2), k_app_answer = APP_UUID(3);

static void app_ask(uint16_t h)
{
    uint8_t ask[16];
    esp_fill_random(ask, sizeof ask);
    lock();
    memcpy(s_pt.ask, ask, sizeof ask);
    s_pt.h = h;
    s_pt.waiting = true;
    s_pt.asked = s_pt.last = esp_timer_get_time();
    unlock();
    struct os_mbuf *om = ble_hs_mbuf_from_flat(ask, sizeof ask);
    if (om != NULL) ble_gatts_notify_custom(h, s_ask_handle, om);
}

static void app_ready(uint16_t h);
static void app_key_status(uint16_t h);
static void app_scan_status(uint16_t h);

// Two bytes on the ask characteristic: "status", then 1 = locked, 0 = unlocked. (A
// question is 16 bytes.) Only to devices that run the app.
#define APP_STATUS 0x10
static volatile bool s_locked = true;

static void app_status(uint16_t h)
{
    const uint8_t v[2] = {APP_STATUS, s_locked};
    struct os_mbuf *om = ble_hs_mbuf_from_flat(v, sizeof v);
    if (om != NULL) ble_gatts_notify_custom(h, s_ask_handle, om);
}

void ble_keyboard_tell_locked(bool locked)
{
    if (!s_started || locked == s_locked) {
        s_locked = locked;
        return;
    }
    s_locked = locked;
    uint16_t to[LINKS_MAX];
    int n = 0;
    lock();
    for (int i = 0; i < LINKS_MAX; i++) {
        if (s_link[i].h != BLE_HS_CONN_HANDLE_NONE && s_link[i].secure && s_link[i].app) to[n++] = s_link[i].h;
    }
    unlock();
    for (int i = 0; i < n; i++) app_status(to[i]);
}

static ble_keyboard_lock_cb_t s_lock_cb;
void ble_keyboard_on_lock(ble_keyboard_lock_cb_t cb) { s_lock_cb = cb; }

// Phone Key: 0x20 + 16 bytes asks for the phone's answer, 0x23 + 16 also lets it make its
// key. Back: 0x21 + 16, or the one byte 3 = "I have no key". 17 bytes fit the smallest
// Bluetooth packet. An app from before 0.5 sends the question back as it came.
#define KEY_ASK      0x20
#define KEY_ANSWER   0x21
#define KEY_ASK_MAKE 0x23
#define KEY_LEN      (1 + 16)
static struct {
    size_t n;  // 0 = nobody is asked
    bool make;
    struct {
        ble_phone_question_t q;
        uint16_t h;  // asked on this link...
        int64_t at;  // ...at
        bool no_key, old_app;
    } to[BLE_PHONES_MAX];
    int which;  // who answered, -1 = nobody yet
    uint8_t answer[16];
} s_key;

static bool same_id(const ble_addr_t *a, const uint8_t id[7])
{
    bool same = a->type == id[0];
    for (int b = 0; b < 6; b++) same = same && a->val[5 - b] == id[1 + b];
    return same;
}

// A phone's message. True if it was expected from this link.
static bool key_message(uint16_t h, const uint8_t *got, size_t len)
{
    bool ok = false;
    lock();
    const link_t *l = find_link(h);
    for (size_t i = 0; i < s_key.n && l != NULL && l->secure && l->app; i++) {
        if (s_key.to[i].h != h || !same_id(&l->peer, s_key.to[i].q.id)) continue;
        ok = true;
        if (len == 1) {
            s_key.to[i].no_key = true;
        } else if (got[0] == KEY_ANSWER) {
            if (s_key.which < 0) {
                memcpy(s_key.answer, got + 1, sizeof s_key.answer);
                s_key.which = (int)i;
            }
        } else {
            s_key.to[i].old_app = true;
        }
    }
    unlock();
    return ok;
}

// Two bytes, 0x11 and 1 = this phone is a key, 0 = it isn't: what the app shows.
#define KEY_STATUS 0x11
static uint8_t s_key_id[BLE_PHONES_MAX][7];
static int s_keys;

static void app_key_status(uint16_t h)
{
    uint8_t v[2] = {KEY_STATUS, 0};
    lock();
    const link_t *l = find_link(h);
    const bool app = l != NULL && l->secure && l->app;
    for (int i = 0; i < s_keys && app; i++) {
        if (same_id(&l->peer, s_key_id[i])) v[1] = 1;
    }
    unlock();
    struct os_mbuf *om = app ? ble_hs_mbuf_from_flat(v, sizeof v) : NULL;
    if (om != NULL) ble_gatts_notify_custom(h, s_ask_handle, om);
}

void ble_keyboard_tell_keys(const uint8_t id[][7], int n)
{
    if (n > BLE_PHONES_MAX) n = BLE_PHONES_MAX;
    uint16_t to[LINKS_MAX];
    int links = 0;
    if (s_mux != NULL) lock();  // before the start: nobody else is here yet
    const bool same = n == s_keys && memcmp(s_key_id, id, (size_t)n * sizeof s_key_id[0]) == 0;
    memcpy(s_key_id, id, (size_t)n * sizeof s_key_id[0]);
    s_keys = n;
    for (int i = 0; i < LINKS_MAX && s_started && !same; i++) {
        if (s_link[i].h != BLE_HS_CONN_HANDLE_NONE && s_link[i].secure && s_link[i].app) to[links++] = s_link[i].h;
    }
    if (s_mux != NULL) unlock();
    for (int i = 0; i < links; i++) app_key_status(to[i]);
}

// A scanned code. To the app: 0x12 and 1 = scan now, 0 = not any more; 0x13 and the result.
// Back, in order: 0x30, offset (2 bytes, low first), total (2), then the text's bytes.
#define SCAN_WANTED 0x12
#define SCAN_RESULT 0x13
#define SCAN_PART   0x30
#define SCAN_HEAD   5
static struct {
    ble_scan_cb_t cb;  // NULL = not wanted
    bool told;         // the apps still think so: a code came, and nobody told them it is over
    uint16_t h;        // who sends
    size_t got, total;
    char text[BLE_SCAN_MAX];
} s_scan;

static int tell_apps(uint8_t what, uint8_t value)
{
    uint16_t to[LINKS_MAX];
    int n = 0;
    if (!s_started) return 0;
    lock();
    for (int i = 0; i < LINKS_MAX; i++) {
        if (s_link[i].h != BLE_HS_CONN_HANDLE_NONE && s_link[i].secure && s_link[i].app) to[n++] = s_link[i].h;
    }
    unlock();
    for (int i = 0; i < n; i++) {
        const uint8_t v[2] = {what, value};
        struct os_mbuf *om = ble_hs_mbuf_from_flat(v, sizeof v);
        if (om != NULL) ble_gatts_notify_custom(to[i], s_ask_handle, om);
    }
    return n;
}

static void scan_clear(void)  // under lock()
{
    mbedtls_platform_zeroize(s_scan.text, sizeof s_scan.text);
    s_scan.got = s_scan.total = 0;
    s_scan.h = BLE_HS_CONN_HANDLE_NONE;
}

// An app that connects. Also "not wanted": it may remember a wait from before a restart.
static void app_scan_status(uint16_t h)
{
    lock();
    const uint8_t v[2] = {SCAN_WANTED, s_scan.cb != NULL};
    unlock();
    struct os_mbuf *om = ble_hs_mbuf_from_flat(v, sizeof v);
    if (om != NULL) ble_gatts_notify_custom(h, s_ask_handle, om);
}

int ble_keyboard_want_scan(ble_scan_cb_t cb)
{
    if (!s_started) return 0;
    lock();
    scan_clear();
    s_scan.cb = cb;
    s_scan.told = true;
    unlock();
    return tell_apps(SCAN_WANTED, 1);
}

void ble_keyboard_end_scan(void)
{
    if (!s_started) return;
    lock();
    const bool was = s_scan.told;
    s_scan.told = false;
    s_scan.cb = NULL;
    scan_clear();
    unlock();
    if (was) tell_apps(SCAN_WANTED, 0);
}

void ble_keyboard_scan_result(uint8_t why) { tell_apps(SCAN_RESULT, why); }

// One part. False: not wanted, not from the app, or not in order.
static bool scan_part(uint16_t h, const uint8_t *p, size_t len)
{
    const size_t at = p[1] | (size_t)p[2] << 8, total = p[3] | (size_t)p[4] << 8, n = len - SCAN_HEAD;
    static char text[BLE_SCAN_MAX];  // Bluetooth task only
    ble_scan_cb_t cb = NULL;
    lock();
    const link_t *l = find_link(h);
    bool ok = s_scan.cb != NULL && l != NULL && l->secure && l->app && n > 0 && total < BLE_SCAN_MAX;
    if (ok && at == 0) {  // also when it starts again
        scan_clear();
        s_scan.h = h;
        s_scan.total = total;
    }
    ok = ok && s_scan.h == h && s_scan.total == total && at == s_scan.got && n <= total - at &&
         memchr(p + SCAN_HEAD, 0, n) == NULL;
    if (ok) {
        memcpy(s_scan.text + at, p + SCAN_HEAD, n);
        s_scan.got += n;
        if (s_scan.got == total) {
            memcpy(text, s_scan.text, total);
            text[total] = 0;
            cb = s_scan.cb;
            s_scan.cb = NULL;  // one code each time
            scan_clear();
        }
    }
    unlock();
    if (cb != NULL) {
        cb(text);
        mbedtls_platform_zeroize(text, sizeof text);
    }
    return ok;
}

// The owner tapped Done or Cancel in the app.
static bool scan_left(uint16_t h)
{
    ble_scan_cb_t cb = NULL;
    lock();
    const link_t *l = find_link(h);
    if (l != NULL && l->secure && l->app && s_scan.cb != NULL) {
        cb = s_scan.cb;
        s_scan.cb = NULL;
        scan_clear();
    }
    unlock();
    if (cb != NULL) cb(NULL);
    return cb != NULL;
}

// A security key's question and answer, in parts like a scanned code: what, offset (2), total (2),
// bytes. Never 16 bytes long (that is "are you there?"), nor 17 on the way back. 0x14: it is over.
// The one byte 5 from the app: the owner tapped Cancel.
#define RELAY_PART 0x40
#define RELAY_BACK 0x41
#define RELAY_OVER 0x14
static struct {
    bool open, left;
    uint16_t h;  // who answers
    size_t got, total;
    uint8_t data[BLE_RELAY_MAX];
} s_relay;

static void relay_clear(bool open)  // under lock()
{
    mbedtls_platform_zeroize(&s_relay, sizeof s_relay);
    s_relay.h = BLE_HS_CONN_HANDLE_NONE;
    s_relay.open = open;
}

static bool relay_send(uint16_t h, const uint8_t *data, size_t len)
{
    const size_t mtu = ble_att_mtu(h), room = mtu <= 23 ? 15 : (mtu > 203 ? 200 : mtu - 3) - SCAN_HEAD;
    uint8_t part[200];
    for (size_t at = 0, n; at < len; at += n) {
        n = len - at < room ? len - at : room;
        if (n == 11) n = 10;
        part[0] = RELAY_PART;
        part[1] = (uint8_t)at;
        part[2] = (uint8_t)(at >> 8);
        part[3] = (uint8_t)len;
        part[4] = (uint8_t)(len >> 8);
        memcpy(part + SCAN_HEAD, data + at, n);
        for (int tries = 0;; tries++) {  // the queue is short: it empties at every connection interval
            struct os_mbuf *om = ble_hs_mbuf_from_flat(part, SCAN_HEAD + n);
            const int rc = om != NULL ? ble_gatts_notify_custom(h, s_ask_handle, om) : BLE_HS_ENOMEM;
            if (rc == 0) break;
            if (rc != BLE_HS_ENOMEM || tries >= 100) return false;
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return true;
}

static bool relay_part(uint16_t h, const uint8_t *p, size_t len)
{
    const size_t at = p[1] | (size_t)p[2] << 8, total = p[3] | (size_t)p[4] << 8, n = len - SCAN_HEAD;
    lock();
    const link_t *l = find_link(h);
    bool ok = s_relay.open && l != NULL && l->secure && l->app && total > 0 && total <= sizeof s_relay.data &&
              (s_relay.total == 0 || s_relay.got < s_relay.total);  // one answer
    if (ok && at == 0) {
        relay_clear(true);
        s_relay.h = h;
        s_relay.total = total;
    }
    ok = ok && s_relay.h == h && s_relay.total == total && at == s_relay.got && n <= total - at;
    if (ok) {
        memcpy(s_relay.data + at, p + SCAN_HEAD, n);
        s_relay.got += n;
    }
    unlock();
    return ok;
}

static bool relay_left(uint16_t h)
{
    lock();
    const link_t *l = find_link(h);
    const bool ok = s_relay.open && l != NULL && l->secure && l->app;
    if (ok) s_relay.left = true;
    unlock();
    return ok;
}

size_t ble_keyboard_relay(const uint8_t *ask, size_t len, uint32_t ms, const volatile bool *stop, uint8_t *answer, size_t max)
{
    const int64_t start = esp_timer_get_time();
    uint16_t told[LINKS_MAX];
    for (int i = 0; i < LINKS_MAX; i++) told[i] = BLE_HS_CONN_HANDLE_NONE;
    if (s_mux == NULL) return 0;
    lock();
    relay_clear(true);
    unlock();
    size_t got = 0;
    while (!*stop && esp_timer_get_time() - start < ms * 1000LL) {
        uint16_t to[LINKS_MAX];
        int n = 0;
        lock();
        if (s_relay.total > 0 && s_relay.got == s_relay.total && s_relay.total <= max) {
            got = s_relay.total;
            memcpy(answer, s_relay.data, got);
        }
        const bool left = s_relay.left;
        for (int i = 0; i < LINKS_MAX; i++) {
            const bool app = s_link[i].h != BLE_HS_CONN_HANDLE_NONE && s_link[i].secure && s_link[i].app;
            if (app && told[i] != s_link[i].h) to[n++] = s_link[i].h;
            told[i] = app ? s_link[i].h : BLE_HS_CONN_HANDLE_NONE;
        }
        unlock();
        if (got > 0 || left) break;
        for (int i = 0; i < n; i++) {
            if (!relay_send(to[i], ask, len)) ESP_LOGW(TAG, "link %u: the security key's question was not sent", (unsigned)to[i]);
        }
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    lock();
    relay_clear(false);
    unlock();
    if (got == 0) ble_keyboard_relay_over(0);
    ESP_LOGI(TAG, "security key: %s after %u ms", got > 0 ? "answered" : "no answer",
             (unsigned)((esp_timer_get_time() - start) / 1000));
    return got;
}

void ble_keyboard_relay_over(uint8_t how) { tell_apps(RELAY_OVER, how); }

int ble_keyboard_apps(uint8_t id[BLE_PHONES_MAX][7])
{
    int n = 0;
    if (!s_started) return 0;
    lock();
    for (int i = 0; i < LINKS_MAX && n < BLE_PHONES_MAX; i++) {
        const link_t *l = &s_link[i];
        if (l->h == BLE_HS_CONN_HANDLE_NONE || !l->secure || !l->app) continue;
        id[n][0] = l->peer.type;
        for (int b = 0; b < 6; b++) id[n][1 + b] = l->peer.val[5 - b];
        n++;
    }
    unlock();
    return n;
}

ble_phone_result_t ble_keyboard_phone_ask(const ble_phone_question_t *q, size_t n, bool make, uint32_t timeout_ms,
                                          size_t *which, uint8_t answer[16])
{
    const int64_t start = esp_timer_get_time();
    if (n == 0 || n > BLE_PHONES_MAX) return BLE_PHONE_ABSENT;
    while (!s_started) {  // right after the start
        if (esp_timer_get_time() - start > timeout_ms * 1000LL) return BLE_PHONE_ABSENT;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    lock();
    memset(&s_key, 0, sizeof s_key);
    for (size_t i = 0; i < n; i++) {
        s_key.to[i].q = q[i];
        s_key.to[i].h = BLE_HS_CONN_HANDLE_NONE;
    }
    s_key.which = -1;
    s_key.make = make;
    s_key.n = n;
    unlock();
    ble_phone_result_t result = BLE_PHONE_ABSENT;
    for (;;) {
        const int64_t now = esp_timer_get_time();
        uint16_t send_h[BLE_PHONES_MAX];
        uint8_t send[BLE_PHONES_MAX][KEY_LEN];
        size_t sends = 0, no = 0;
        bool no_key = false, old_app = false;
        lock();
        const bool got = s_key.which >= 0;
        if (got) {
            *which = (size_t)s_key.which;
            memcpy(answer, s_key.answer, sizeof s_key.answer);
        }
        for (size_t i = 0; i < n && !got; i++) {
            no_key = no_key || s_key.to[i].no_key;
            old_app = old_app || s_key.to[i].old_app;
            if (s_key.to[i].no_key || s_key.to[i].old_app) {
                no++;
                continue;
            }
            for (int k = 0; k < LINKS_MAX; k++) {
                const link_t *l = &s_link[k];
                if (l->h == BLE_HS_CONN_HANDLE_NONE || !l->secure || !l->app || !same_id(&l->peer, q[i].id)) continue;
                // Again after a while: the app may not have listened yet.
                if (s_key.to[i].h == l->h && now - s_key.to[i].at < 1500 * 1000LL) continue;
                s_key.to[i].h = send_h[sends] = l->h;
                s_key.to[i].at = now;
                send[sends][0] = make ? KEY_ASK_MAKE : KEY_ASK;
                memcpy(send[sends] + 1, q[i].question, 16);
                sends++;
            }
        }
        unlock();
        if (got) {
            result = BLE_PHONE_OK;
            break;
        }
        result = no_key ? BLE_PHONE_NO_KEY : old_app ? BLE_PHONE_OLD_APP : BLE_PHONE_ABSENT;
        if (no == n || now - start > timeout_ms * 1000LL) break;
        for (size_t i = 0; i < sends; i++) {
            struct os_mbuf *om = ble_hs_mbuf_from_flat(send[i], KEY_LEN);
            if (om != NULL) ble_gatts_notify_custom(send_h[i], s_ask_handle, om);
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    lock();
    memset(&s_key, 0, sizeof s_key);
    unlock();
    ESP_LOGI(TAG, "phone key: %s after %u ms",
             result == BLE_PHONE_OK        ? "answered"
             : result == BLE_PHONE_NO_KEY  ? "the phone has no key"
             : result == BLE_PHONE_OLD_APP ? "the app is too old"
                                           : "no answer",
             (unsigned)((esp_timer_get_time() - start) / 1000));
    return result;
}

static int app_access(uint16_t h, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)attr;
    (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_READ_NOT_PERMITTED;
    uint8_t got[KEY_LEN];
    uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
    if (len > SCAN_HEAD && len <= 256 && len != sizeof s_pt.ask && len != KEY_LEN) {
        uint8_t part[256];
        uint16_t n = 0;
        const bool ok = ble_hs_mbuf_to_flat(ctxt->om, part, sizeof part, &n) == 0 &&
                        (part[0] == SCAN_PART ? scan_part(h, part, n) : part[0] == RELAY_BACK && relay_part(h, part, n));
        mbedtls_platform_zeroize(part, sizeof part);
        return ok ? 0 : BLE_ATT_ERR_UNLIKELY;
    }
    const int rc = ble_hs_mbuf_to_flat(ctxt->om, got, sizeof got, &len);
    if (rc == 0 && len == 1 && got[0] == 1) {  // "ready": the app listens now
        app_ready(h);
        return 0;
    }
    if (rc == 0 && len == 1 && got[0] == 2) {  // "lock": only from a device known to run the app
        lock();
        const link_t *l = find_link(h);
        const bool app = l != NULL && l->secure && l->app;
        unlock();
        if (!app || s_lock_cb == NULL) return BLE_ATT_ERR_UNLIKELY;
        ESP_LOGI(TAG, "link %u: the app asks to lock", (unsigned)h);
        s_lock_cb();
        return 0;
    }
    if (rc == 0 && len == 1 && got[0] == 4) return scan_left(h) ? 0 : BLE_ATT_ERR_UNLIKELY;
    if (rc == 0 && len == 1 && got[0] == 5) return relay_left(h) ? 0 : BLE_ATT_ERR_UNLIKELY;
    if (rc == 0 && ((len == 1 && got[0] == 3) || len == KEY_LEN)) {
        const bool expected = key_message(h, got, len);
        memset(got, 0, sizeof got);
        return expected ? 0 : BLE_ATT_ERR_UNLIKELY;
    }
    if (rc != 0 || len != sizeof s_pt.ask) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }
    const int64_t now = esp_timer_get_time();
    lock();
    const bool ok = s_pt.waiting && s_pt.h == h && memcmp(got, s_pt.ask, sizeof s_pt.ask) == 0;
    if (!ok) {
        unlock();
        return BLE_ATT_ERR_UNLIKELY;
    }
    s_pt.waiting = false;
    const unsigned ms = (unsigned)((now - s_pt.asked) / 1000);
    s_pt.answers++;
    s_pt.total_ms += ms;
    if (ms > s_pt.late_ms) s_pt.late_ms = ms;
    unsigned back = 0, link = 0;
    if (s_pt.dropped != 0) {
        back = (unsigned)((now - s_pt.dropped) / 1000);
        link = (unsigned)((s_pt.connected - s_pt.dropped) / 1000);
        s_pt.back++;
        s_pt.back_total_ms += back;
        if (back > s_pt.back_worst_ms) s_pt.back_worst_ms = back;
        s_pt.dropped = 0;
    }
    unlock();
    if (back) ESP_LOGI(TAG, "app test: back and answered %u ms after a disconnect (connected after %u ms)", back, link);
    else ESP_LOGI(TAG, "app test: answered in %u ms", ms);
    return 0;
}

void ble_app_test_report(void)
{
    lock();
    const unsigned n = s_pt.answers, m = s_pt.missed, avg = n ? s_pt.total_ms / n : 0, worst = s_pt.late_ms;
    const unsigned b = s_pt.back, bavg = b ? s_pt.back_total_ms / b : 0, bworst = s_pt.back_worst_ms;
    const int apps = s_apps;
    unlock();
    ESP_LOGI(TAG, "app test so far: %d device(s), %u answers (average %u ms, slowest %u ms), %u missed; "
             "%u reconnects (average %u ms, slowest %u ms)", apps, n, avg, worst, m, b, bavg, bworst);
}

void ble_app_test_reset(void)
{
    lock();
    s_apps = 0;
    mark_links_locked();
    s_pt.waiting = false;
    s_pt.dropped = 0;
    s_pt.h = BLE_HS_CONN_HANDLE_NONE;
    unlock();
    save_apps();
}

// The app says it is ready, at every connection (a remembered switch comes back on
// before the app listens, so that is no sign): remember its device and ask at once.
static void app_ready(uint16_t h)
{
    lock();
    link_t *l = find_link(h);
    const bool trusted = l != NULL && l->secure;
    bool added = false;
    if (trusted && !l->app && s_apps < APPS_MAX) {
        s_app[s_apps++] = l->peer;
        mark_links_locked();
        added = true;
    }
    unlock();
    if (!trusted) return;
    if (added) {
        save_apps();
        ESP_LOGI(TAG, "app test: a new device runs the app");
    }
    app_ask(h);
    app_status(h);
    app_key_status(h);
    app_scan_status(h);
}

// How strong the phone's signal is here, for locking when it leaves: the link itself
// held from the 2nd floor to the basement (Tom, 2027-01-01). Averaged over about 5 s;
// a log line when it moved by 4 dB, at most every 5 s.
static volatile int s_signal;
int ble_keyboard_phone_signal(void) { return s_signal; }

static void signal_tick(int64_t now)
{
    static uint16_t was = BLE_HS_CONN_HANDLE_NONE;
    static int avg16, told;  // sixteenths of a dBm
    static int64_t told_at;
    uint16_t h = BLE_HS_CONN_HANDLE_NONE;
    lock();
    for (int i = 0; i < LINKS_MAX; i++) {
        if (s_link[i].h != BLE_HS_CONN_HANDLE_NONE && s_link[i].secure && s_link[i].app) h = s_link[i].h;
    }
    unlock();
    int8_t rssi;
    if (h == BLE_HS_CONN_HANDLE_NONE || ble_gap_conn_rssi(h, &rssi) != 0 || rssi == 127) {
        was = BLE_HS_CONN_HANDLE_NONE;
        s_signal = 0;
        return;
    }
    const bool fresh = h != was;
    was = h;
    avg16 = fresh ? rssi * 16 : avg16 + (rssi * 16 - avg16) / 4;
    s_signal = avg16 / 16;
    const int moved = avg16 > told ? avg16 - told : told - avg16;
    if (fresh || (moved >= 4 * 16 && now - told_at >= 5 * 1000000LL)) {
        told = avg16;
        told_at = now;
        ESP_LOGI(TAG, "phone signal %d dBm (%s)", avg16 / 16, s_locked ? "locked" : "unlocked");
    }
}

// Every second: ask now and then.
static void app_tick(int64_t now)
{
    static int64_t report_at;
    uint16_t ask = BLE_HS_CONN_HANDLE_NONE;
    bool missed = false;
    lock();
    if (s_pt.waiting && now - s_pt.asked > NO_ANSWER_US) {
        s_pt.waiting = false;
        s_pt.missed++;
        missed = true;
    }
    const link_t *l = find_link(s_pt.h);
    if (l != NULL && l->app && !s_pt.waiting && s_pt.dropped == 0) {
        if (now - s_pt.last > ASK_EVERY_US) ask = l->h;
    }
    unlock();
    if (missed) ESP_LOGW(TAG, "app test: no answer within 30 s");
    signal_tick(now);
    if (ask != BLE_HS_CONN_HANDLE_NONE) app_ask(ask);
    if (s_apps > 0 && now > report_at) {
        report_at = now + 3600 * 1000000LL;
        ble_app_test_report();
    }
}

static const struct ble_gatt_svc_def k_app_svcs[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY,
     .uuid = &k_app_svc.u,
     .characteristics = (struct ble_gatt_chr_def[]){
         {.uuid = &k_app_ask.u, .access_cb = app_access, .val_handle = &s_ask_handle, .flags = BLE_GATT_CHR_F_NOTIFY},
         {.uuid = &k_app_answer.u, .access_cb = app_access,
          .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN},
         {0}}},
    {0}};

// Saved devices remember which services the Sticky has and don't look again, so
// one that paired before the app's service existed is told once that there is
// something new ("Service Changed", only the new handles: the keyboard's stay).
// NVS "told": SERVICES_VERSION, then the addresses (7 bytes each) that know.
// (ble_svc_gatt_changed() forgets the range at a restart, so not that.)
#define SERVICES_VERSION 1
#define TOLD_MAX MYNEWT_VAL(BLE_STORE_MAX_BONDS)
static uint16_t s_changed_handle, s_app_svc_handle;

// Does this device know the services? With add: it does now.
static bool knows_services(uint16_t h, bool add)
{
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(h, &desc) != 0) return true;
    uint8_t who[7] = {desc.peer_id_addr.type};
    memcpy(who + 1, desc.peer_id_addr.val, 6);
    uint8_t v[1 + 7 * TOLD_MAX];
    size_t len = sizeof v;
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READWRITE, &nvs) != ESP_OK) return true;
    if (nvs_get_blob(nvs, "told", v, &len) != ESP_OK || len < 1 || v[0] != SERVICES_VERSION) {
        v[0] = SERVICES_VERSION;
        len = 1;
    }
    bool known = false;
    for (size_t k = 1; k + 7 <= len; k += 7) known = known || memcmp(v + k, who, 7) == 0;
    if (add && !known) {
        if (len + 7 > sizeof v) {  // full: the oldest goes
            memmove(v + 1, v + 8, len - 8);
            len -= 7;
        }
        memcpy(v + len, who, 7);
        nvs_set_blob(nvs, "told", v, len + 7);
        nvs_commit(nvs);
    }
    nvs_close(nvs);
    return known;
}

static void tell_services(uint16_t h)
{
    if (s_app_svc_handle == 0 || knows_services(h, false)) return;
    const uint16_t last = s_app_svc_handle + 5;  // the service, ask (2) + its switch, answer (2)
    const uint8_t range[4] = {(uint8_t)s_app_svc_handle, (uint8_t)(s_app_svc_handle >> 8), (uint8_t)last, (uint8_t)(last >> 8)};
    struct os_mbuf *om = ble_hs_mbuf_from_flat(range, sizeof range);
    if (om != NULL) {
        const int rc = ble_gatts_indicate_custom(h, s_changed_handle, om);
        ESP_LOGI(TAG, "link %u: told about the new service, handles %u to %u (%d)", (unsigned)h,
                 (unsigned)s_app_svc_handle, (unsigned)last, rc);
        lock();
        link_t *l = find_link(h);
        if (l != NULL && rc == 0) l->told = esp_timer_get_time();
        unlock();
    }
}

// NimBLE reports a confirmation only with its client code built in (it is not):
// a device whose link is still up 3 s later has it.
static void told_tick(int64_t now)
{
    uint16_t h = BLE_HS_CONN_HANDLE_NONE;
    lock();
    for (int i = 0; i < LINKS_MAX; i++) {
        link_t *l = &s_link[i];
        if (l->h == BLE_HS_CONN_HANDLE_NONE || l->told == 0 || now - l->told < 3000000) continue;
        l->told = 0;
        h = l->h;
        break;
    }
    unlock();
    if (h != BLE_HS_CONN_HANDLE_NONE) knows_services(h, true);
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    struct ble_gap_conn_desc desc;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        battery_tell();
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
        const char *what = a == s_kbd_handle ? "keyboard" : a == s_media_handle ? "media keys" :
                           a == s_battery_handle ? "battery" : a == s_ask_handle ? "app" : "other";
        ESP_LOGI(TAG, "link %u: %s reports %s (%s)", (unsigned)event->subscribe.conn_handle, what,
                 event->subscribe.cur_notify ? "on" : "off",
                 event->subscribe.reason == BLE_GAP_SUBSCRIBE_REASON_RESTORE ? "remembered" :
                 event->subscribe.reason == BLE_GAP_SUBSCRIBE_REASON_WRITE ? "set by the host" : "link ended");
        if (a == s_changed_handle && event->subscribe.cur_indicate) {
            // Switched on just now = it has just read the whole list.
            if (event->subscribe.reason == BLE_GAP_SUBSCRIBE_REASON_RESTORE) tell_services(event->subscribe.conn_handle);
            else knows_services(event->subscribe.conn_handle, true);
        }
        if (a == s_battery_handle && event->subscribe.cur_notify) battery_send(event->subscribe.conn_handle);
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
        ESP_LOGW(TAG, "a saved device tried to pair again outside pairing mode: refused (open Pair New Device)");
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

// Computers remember where each attribute is. When an update moved them, an
// old pairing would connect but lose what is typed, so it is forgotten and
// the Sticky gets a new address: a new device to the computer (which should
// have its old "Sticky Vault" removed).
static void forget_old_layout(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READWRITE, &nvs) != ESP_OK) return;
    uint8_t layout = 0;  // key "gatt": "layout" is the keyboard layout
    if (nvs_get_u8(nvs, "gatt", &layout) != ESP_OK || layout != GATT_LAYOUT) {
        const int rc = ble_store_clear();
        const esp_err_t err = nvs_erase_key(nvs, "addr");
        nvs_erase_key(nvs, "target");
        if (rc == 0 && (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND) &&
            nvs_set_u8(nvs, "gatt", GATT_LAYOUT) == ESP_OK) {
            nvs_commit(nvs);
        }
        ESP_LOGW(TAG, "updated: computers must pair again (%d)", rc);
    }
    nvs_close(nvs);
}

static void host_started(void)
{
    ble_addr_t all[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
    forget_old_layout();
    static const ble_uuid16_t bas = BLE_UUID16_INIT(0x180F), level = BLE_UUID16_INIT(0x2A19);
    ble_gatts_find_chr(&bas.u, &level.u, NULL, &s_battery_handle);
    static const ble_uuid16_t gatt = BLE_UUID16_INIT(0x1801), changed = BLE_UUID16_INIT(0x2A05);
    ble_gatts_find_chr(&gatt.u, &changed.u, NULL, &s_changed_handle);
    ble_gatts_find_svc(&k_app_svc.u, &s_app_svc_handle);
    battery_tell();
    choose_address();
    load_target();
    load_apps();
    ESP_LOGI(TAG, "Bluetooth ready: keyboard report at %u, media at %u, %d computer(s) saved",
             (unsigned)s_kbd_handle, (unsigned)s_media_handle, bonded(all, MYNEWT_VAL(BLE_STORE_MAX_BONDS)));
    ESP_LOGI(TAG, "typing speed: %s", ble_keyboard_speed_name(s_speed));
    s_started = true;
    advertise();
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
    nvs_handle_t nvs;
    uint8_t addr[6];
    size_t len = sizeof addr;
    bool have = false;
    if (nvs_open(NVS_NS, NVS_READONLY, &nvs) == ESP_OK) {
        have = nvs_get_blob(nvs, "addr", addr, &len) == ESP_OK && len == sizeof addr;
        nvs_close(nvs);
    }
    if (!have) {
        ble_addr_t peers[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
        if (bonded(peers, MYNEWT_VAL(BLE_STORE_MAX_BONDS)) > 0) {
            ESP_LOGI(TAG, "address: public (saved computers use it)");
            return;
        }
        ble_addr_t fresh;
        if (ble_hs_id_gen_rnd(0, &fresh) != 0) return;  // 0 = static random
        memcpy(addr, fresh.val, sizeof addr);
        if (nvs_open(NVS_NS, NVS_READWRITE, &nvs) == ESP_OK) {
            nvs_set_blob(nvs, "addr", addr, sizeof addr);
            nvs_commit(nvs);
            nvs_close(nvs);
        }
        ESP_LOGI(TAG, "address: a new one (no saved computers)");
    }
    if (ble_hs_id_set_rnd(addr) == 0) {
        s_own_addr_type = BLE_OWN_ADDR_RANDOM;
        ESP_LOGI(TAG, "address: ...%02X:%02X (random static)", addr[1], addr[0]);
    }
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
    if (!s_pairing) close_others();
    told_tick(now);
    app_tick(now);
    tune_links(now);
    advertise();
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
    // Security: LE Secure Connections only, MITM (a code), bonding. Keyboard
    // Only: the computer has to show the code and the Sticky types it.
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_KEYBOARD_ONLY;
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
    if (ble_gatts_count_cfg(k_app_svcs) != 0 || ble_gatts_add_svcs(k_app_svcs) != 0) {
        ESP_LOGE(TAG, "the app's service was not added");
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
    bsp_register_wipe_hook(ble_keyboard_end_scan);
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
    out->chosen = s_has_target;
    out->connected = pc != NULL || (any_unsecured() && !s_pairing);
    out->pairing = s_pairing;
    out->code_wanted = s_pairing && s_code_wanted;
    out->code_sent = s_pairing && s_code_sent;
    out->pair_result = s_pair_result;
    const int64_t left = s_pair_until - esp_timer_get_time();
    out->pairing_left_s = s_pairing && left > 0 ? (uint16_t)((left + 999999) / 1000000) : 0;
    out->just_paired = s_just_paired;
    out->typing = s_jobs > 0;
    out->pair_refused_recently = !s_pairing && s_refused_at != 0 &&
                                 esp_timer_get_time() - s_refused_at < 10 * 1000000LL;
    unlock();
}

// Opens or closes the pairing window. A connected computer stays connected;
// closing the window while a code is wanted ends that pairing.
esp_err_t ble_keyboard_pair(bool open)
{
    if (!s_started) return ESP_ERR_INVALID_STATE;
    lock();
    const uint16_t pending = s_pair_conn;
    if (open) {
        s_pairing = true;
        s_pair_until = esp_timer_get_time() + BLE_KEYBOARD_PAIR_SECONDS * 1000000LL;
        s_pair_conn = BLE_HS_CONN_HANDLE_NONE;
        s_code_wanted = false;
        s_code_sent = false;
        s_pair_result = BLE_PAIR_NONE;
        s_just_paired = false;
    } else {
        pair_end_locked(BLE_PAIR_STOPPED);
    }
    unlock();
    if (pending != BLE_HS_CONN_HANDLE_NONE) {
        ESP_LOGI(TAG, "pairing cancelled on the Sticky");
        ble_gap_terminate(pending, BLE_ERR_REM_USER_CONN_TERM);
    }
    ESP_LOGI(TAG, "pairing window %s", open ? "open" : "closed");
    advertise();
    return ESP_OK;
}

esp_err_t ble_keyboard_enter_code(uint32_t code)
{
    if (s_mux == NULL) return ESP_ERR_INVALID_STATE;
    if (code > 999999) return ESP_ERR_INVALID_ARG;
    lock();
    const uint16_t h = s_pairing && s_code_wanted && !s_code_sent ? s_pair_conn : BLE_HS_CONN_HANDLE_NONE;
    if (h != BLE_HS_CONN_HANDLE_NONE) s_code_sent = true;
    unlock();
    if (h == BLE_HS_CONN_HANDLE_NONE) return ESP_ERR_INVALID_STATE;
    struct ble_sm_io io = {.action = BLE_SM_IOACT_INPUT, .passkey = code};
    const int rc = ble_sm_inject_io(h, &io);
    io.passkey = 0;
    ESP_LOGI(TAG, "pairing: a code was typed on the Sticky (%d)", rc);
    if (rc != 0) {
        lock();
        if (h == s_pair_conn) pair_end_locked(BLE_PAIR_STOPPED);
        unlock();
        ble_gap_terminate(h, BLE_ERR_AUTH_FAIL);
        return ESP_FAIL;
    }
    return ESP_OK;
}

int ble_keyboard_hosts(uint8_t addr[BLE_KEYBOARD_MAX_HOSTS][6], int *chosen)
{
    *chosen = -1;
    if (!s_started) return 0;
    ble_addr_t peers[BLE_KEYBOARD_MAX_HOSTS];
    const int count = bonded(peers, BLE_KEYBOARD_MAX_HOSTS);
    for (int i = 0; i < count; i++) {
        for (int b = 0; b < 6; b++) addr[i][b] = peers[i].val[5 - b];
    }
    lock();
    for (int i = 0; i < count; i++) {
        if (s_has_target && ble_addr_cmp(&peers[i], &s_target) == 0) *chosen = i;
    }
    unlock();
    return count;
}

esp_err_t ble_keyboard_choose(int index)
{
    ble_addr_t peers[BLE_KEYBOARD_MAX_HOSTS];
    const int count = s_started ? bonded(peers, BLE_KEYBOARD_MAX_HOSTS) : 0;
    if (index < 0 || index >= count) return ESP_ERR_NOT_FOUND;
    lock();
    const bool same = s_has_target && ble_addr_cmp(&peers[index], &s_target) == 0;
    if (!same) {
        s_cancel = s_jobs > 0;  // meant for the device before
        s_target = peers[index];
        s_has_target = true;
        mark_links_locked();
    }
    s_fast_adv_until = esp_timer_get_time() + 30 * 1000000LL;
    unlock();
    if (!same) {
        save_target();
        ESP_LOGI(TAG, "another device was chosen for the keyboard");
        close_others();
    }
    advertise();
    return ESP_OK;
}

// Forgets a bonded device and drops its link. ble_gap_unpair() also takes its
// key out of the radio's address list, but refuses while advertising
// (BLE_HS_EBUSY): it is stopped around it.
static esp_err_t unpair(ble_addr_t a)
{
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
    advertise();
    return rc == 0 ? ESP_OK : ESP_FAIL;
}

esp_err_t ble_keyboard_forget(int index)
{
    ble_addr_t peers[BLE_KEYBOARD_MAX_HOSTS];
    const int count = s_started ? bonded(peers, BLE_KEYBOARD_MAX_HOSTS) : 0;
    if (index < 0 || index >= count) return ESP_ERR_NOT_FOUND;
    lock();
    const bool chosen = s_has_target && ble_addr_cmp(&peers[index], &s_target) == 0;
    if (chosen) {
        s_has_target = false;  // the owner chooses the next one
        s_cancel = s_jobs > 0;
        mark_links_locked();
    }
    bool app = false;  // it no longer runs the app, as far as the Sticky knows
    for (int i = 0; i < s_apps; i++) {
        if (ble_addr_cmp(&s_app[i], &peers[index]) != 0) continue;
        s_app[i--] = s_app[--s_apps];
        app = true;
    }
    if (app) mark_links_locked();
    unlock();
    if (chosen) save_target();
    if (app) save_apps();
    return unpair(peers[index]);
}

// --------------------------------------------------------------- typing ----
//
// Each key is a press report and a release report, notified on the
// computer's link only. A report the stack has no buffer for is retried (a
// release is never given up while the link lasts); every job starts and ends
// with "all keys up".

#define SETTLE_US      (300LL * 1000)    // after a saved computer's link is secure
#define WAIT_READY_US  (10000LL * 1000)  // an early tap waits this long for the computer
#define RETRY_FOR_US   (3000LL * 1000)   // keep retrying one report this long

typedef struct {
    uint32_t retried, failed;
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

// The oldest job is over. After a failure the waiting ones go too: they must
// not turn up later, when something else may be in front on the computer.
static void finish_job(bool ok, const char *note)
{
    lock();
    const bool cancelled = s_cancel;
    drop_jobs_locked(cancelled || !ok);
    const bool more = s_jobs > 0;
    s_cancel = false;
    unlock();
    if (!cancelled && !more) done(note);
}

// The pause after a report: every s_burst reports (the speed setting). Only
// the typing task uses these.
static TickType_t s_gap;
static unsigned s_burst, s_in_burst;

static void pace(void)
{
    if (++s_in_burst < s_burst) return;
    s_in_burst = 0;
    vTaskDelay(s_gap);
}

// One key in two reports: its Shift (Ctrl...) down with no key, which also
// lets the key before go, then the key. So the computer always gets Shift
// before its key and the key up before Shift changes, in that order, at every
// speed (Bluetooth keeps the order), and a capital takes no longer than a
// small letter. The caller lets everything go after the last key.
static bool press_key(uint16_t h, keystroke_t ks)
{
    bool ok = send_keys(h, ks.mod, 0);
    pace();
    ok = ok && send_keys(h, ks.mod, ks.usage);
    pace();
    return ok;
}

// How a job went, without giving a password's length away (Tom, 2026-12-31;
// the log is also kept unencrypted on the card). LOG_SHORT_KEYS or fewer: no
// count, time or number of reports - each of them tells the length - and no
// line when the job starts either (the time between the two would). Longer
// jobs (macros, long text): a size range and the speed. A short job that
// waited in the queue gets no line of its own, as it began when the one before
// ended: the next job that didn't wait says how many there were.
#define LOG_SHORT_KEYS 64
#define LOG_LONG_KEYS  512

static void log_job(size_t keys, uint32_t ms, uint32_t itvl, bool waited, bool queued)
{
    static unsigned unlogged;
    if (queued && keys <= LOG_SHORT_KEYS && !s_stats.failed) {
        unlogged++;
        return;
    }
    if (!queued && unlogged > 0) {
        ESP_LOGI(TAG, "before this: %u more typed from the queue", unlogged);
        unlogged = 0;
    }
    const char *how = s_stats.failed ? "typing failed" : "typed";
    const char *wait = waited ? ", waited for the computer" : "";
    if (keys <= LOG_SHORT_KEYS) {
        ESP_LOGI(TAG, "%s: up to %d keys (link interval %u ms%s), %u retried, %u failed", how, LOG_SHORT_KEYS,
                 (unsigned)itvl, wait, (unsigned)s_stats.retried, (unsigned)s_stats.failed);
    } else {
        ESP_LOGI(TAG, "%s: %s keys, about %u a second (link interval %u ms%s), %u retried, %u failed", how,
                 keys <= LOG_LONG_KEYS ? "65 to 512" : "over 512", (unsigned)(keys * 1000 / (ms ? ms : 1)),
                 (unsigned)itvl, wait, (unsigned)s_stats.retried, (unsigned)s_stats.failed);
    }
}

// Types the oldest job. `queued` = it waited for another one.
static void run_job(bool queued)
{
    const int64_t asked = esp_timer_get_time();
    uint16_t h = BLE_HS_CONN_HANDLE_NONE;
    bool waiting_host = false;
    // A queued job doesn't wait for a reconnect: it is dropped.
    while (!s_cancel && (h = ready_link(&waiting_host)) == BLE_HS_CONN_HANDLE_NONE && !queued &&
           esp_timer_get_time() - asked < WAIT_READY_US) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (s_cancel) {
        finish_job(false, NULL);
        return;
    }
    if (h == BLE_HS_CONN_HANDLE_NONE) {
        // A freshly paired computer that never turned the keyboard on:
        // try anyway (some hosts subscribe silently).
        lock();
        const link_t *l = computer_link();
        h = l ? l->h : BLE_HS_CONN_HANDLE_NONE;
        unlock();
        if (h == BLE_HS_CONN_HANDLE_NONE) {
            ESP_LOGW(TAG, "typing dropped: the chosen device did not connect within 10 s");
            finish_job(false, "Not typed: not connected");
            return;
        }
        ESP_LOGW(TAG, "the computer has not turned the keyboard on yet: typing anyway");
    }
    if (s_kbd_handle == 0) {
        ESP_LOGE(TAG, "typing dropped: the keyboard report was not found in the HID service");
        finish_job(false, "Not typed: Bluetooth keyboard error");
        return;
    }
    const uint32_t itvl = interval_ms(h);
    const ble_speed_t speed = s_speed;
    const TickType_t gap = pdMS_TO_TICKS(speed == BLE_SPEED_SLOW ? 60 : itvl);
    s_gap = gap;
    s_burst = speed == BLE_SPEED_FASTEST ? 4 : speed == BLE_SPEED_FAST ? 2 : 1;
    s_in_burst = 0;
    memset(&s_stats, 0, sizeof s_stats);
    const int64_t t0 = esp_timer_get_time();
    size_t sent = 0;
    const job_t job = s_job[0];  // stays until finish_job()
    bool ok = send_keys(h, 0, 0);  // start from all keys up
    bool held = false;             // the last key is still down
    vTaskDelay(gap);
    for (size_t i = 0; ok && !s_cancel && i < job.n; i++) {
        const keystroke_t ks = job.keys[i];
        if (held && (ks.mod == KEY_WAIT_MOD || ks.mod == KEY_MEDIA_MOD)) {
            ok = send_keys(h, 0, 0);
            vTaskDelay(gap);
            held = false;
            if (!ok) break;
        }
        if (ks.mod == KEY_WAIT_MOD) {
            vTaskDelay(pdMS_TO_TICKS(10 * (uint32_t)ks.usage));
            continue;
        }
        if (ks.mod == KEY_MEDIA_MOD) {
            ok = send_media(h, ks.usage);
            vTaskDelay(gap);
            ok = send_media(h, 0) && ok;  // always let go
            vTaskDelay(gap);
        } else {
            ok = press_key(h, ks);
            held = true;
        }
        sent++;
    }
    // Every key up, also after a failure or a cancel.
    if (link_alive(h)) {
        ok = send_keys(h, 0, 0) && ok;
        if (!ok) send_media(h, 0);
        vTaskDelay(gap);
    }
    log_job(sent, (uint32_t)((esp_timer_get_time() - t0) / 1000), itvl, t0 - asked > 100 * 1000, queued);
    if (s_stats.failed) ESP_LOGW(TAG, "last report error: %d", s_stats.last_error);
    finish_job(ok, ok ? "Typed" : "Typing stopped: Bluetooth link lost");
}

static void type_task(void *arg)
{
    (void)arg;
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        for (bool queued = false; s_jobs > 0; queued = true) run_job(queued);
    }
}

void ble_keyboard_on_done(ble_keyboard_done_cb_t cb) { s_done_cb = cb; }

// A device is chosen, so it may be about to connect.
static bool pc_expected(void)
{
    lock();
    const bool chosen = s_has_target;
    unlock();
    return chosen;
}

esp_err_t ble_keyboard_send(const keystroke_t *keys, size_t count)
{
    if (!s_started) return ESP_ERR_INVALID_STATE;
    const bool ready = ready_link(NULL) != BLE_HS_CONN_HANDLE_NONE;
    if (!ready && !pc_expected()) {
        ESP_LOGW(TAG, "tap: no device chosen");
        return ESP_ERR_INVALID_STATE;
    }
    if (count == 0 || count > KEYS_MAX) return ESP_ERR_INVALID_ARG;
    lock();
    // Without a computer only one tap waits: no pile of text when it connects.
    if (s_jobs >= JOBS_MAX || (s_jobs > 0 && (s_cancel || !ready))) {
        unlock();
        return ESP_ERR_INVALID_SIZE;
    }
    if (s_type_task == NULL && xTaskCreate(type_task, "type", 6144, NULL, 3, &s_type_task) != pdPASS) {
        s_type_task = NULL;
        unlock();
        return ESP_ERR_NO_MEM;
    }
    keystroke_t *copy = malloc(count * sizeof *copy);
    if (copy == NULL) {
        unlock();
        return ESP_ERR_NO_MEM;
    }
    memcpy(copy, keys, count * sizeof *copy);
    s_job[s_jobs] = (job_t){copy, count};
    s_jobs++;
    s_cancel = false;
    unlock();
    if (!ready) ESP_LOGI(TAG, "tap: waiting for the computer to connect");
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
    lock();
    s_cancel = s_jobs > 0;  // the typing task stops at the next key and wipes all jobs
    unlock();
    // Wipe hooks run right before sleep: give the task a moment to let go of
    // the keys and wipe; if it doesn't, clear the copy here anyway.
    for (int i = 0; i < 20 && s_jobs > 0; i++) vTaskDelay(pdMS_TO_TICKS(10));
    lock();
    for (int i = 0; i < s_jobs; i++) clear_job(&s_job[i]);  // the task may still hold one: clear only
    unlock();
}

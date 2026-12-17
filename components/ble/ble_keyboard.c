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
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static int64_t s_conn_since;
static int64_t s_secure_since;  // when the link last became secure
static bool s_pairing;
static bool s_pair_nearby;     // the window adds a trusted nearby device, not a computer
static bool s_nearby_added;    // ...and one was added
static bool s_nearby_full;     // ...or the list was full
static int64_t s_pair_until;
static uint32_t s_passkey;
static bool s_passkey_shown;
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

static void advertise(void)
{
    if (!s_started || s_conn != BLE_HS_CONN_HANDLE_NONE || ble_gap_adv_active()) return;
    struct ble_hs_adv_fields fields = {0};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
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
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    // Quick while pairing; slower otherwise (saved computers still find it).
    params.itvl_min = BLE_GAP_ADV_ITVL_MS(s_pairing ? 30 : 100);
    params.itvl_max = BLE_GAP_ADV_ITVL_MS(s_pairing ? 50 : 150);
    rc = ble_gap_adv_start(BLE_OWN_ADDR_PUBLIC, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) ESP_LOGW(TAG, "advertising: %d", rc);
}

static void restart_advertising(void)
{
    if (ble_gap_adv_active()) ble_gap_adv_stop();
    advertise();
}

// A phone (or other device) paired in the nearby window: keep its address
// and Identity Resolving Key in the trusted list, then forget the pairing
// itself - it is not a keyboard computer.
static void nearby_capture(const struct ble_gap_conn_desc *desc)
{
    struct ble_store_key_sec key = {0};
    struct ble_store_value_sec value = {0};
    key.peer_addr = desc->peer_id_addr;
    const bool have = ble_store_read_peer_sec(&key, &value) == 0;
    const uint8_t *irk = have && value.irk_present ? value.irk : NULL;
    char name[BLE_NEARBY_NAME_MAX + 1];
    snprintf(name, sizeof name, "Phone %d", ble_nearby_count() + 1);
    const esp_err_t err = ble_nearby_add(desc->peer_id_addr.val, desc->peer_id_addr.type, irk, name);
    memset(&value, 0, sizeof value);
    ble_store_util_delete_peer(&desc->peer_id_addr);
    lock();
    s_nearby_added = err == ESP_OK;
    s_nearby_full = err == ESP_ERR_NO_MEM;
    unlock();
    ESP_LOGI(TAG, "nearby device %s (%s key)", err == ESP_OK ? "added" : "not added", irk ? "with" : "no");
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    struct ble_gap_conn_desc desc;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            lock();
            s_conn = event->connect.conn_handle;
            s_conn_since = esp_timer_get_time();
            unlock();
            ESP_LOGI(TAG, "connected");
        } else {
            advertise();
        }
        return 0;
    case BLE_GAP_EVENT_DISCONNECT:
        lock();
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        s_passkey_shown = false;
        unlock();
        ESP_LOGI(TAG, "disconnected (%d)", event->disconnect.reason);
        advertise();
        return 0;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        return 0;
    case BLE_GAP_EVENT_ENC_CHANGE:
        if (event->enc_change.status == 0 && ble_gap_conn_find(event->enc_change.conn_handle, &desc) == 0 &&
            desc.sec_state.bonded && desc.sec_state.authenticated) {
            lock();
            const bool new_pairing = s_pairing && s_passkey_shown;
            const bool nearby = s_pairing && s_pair_nearby;
            if (new_pairing) {
                s_just_paired = !nearby;
                s_pairing = false;
                s_passkey = 0;
                s_passkey_shown = false;
            }
            s_secure_since = esp_timer_get_time();
            unlock();
            if (nearby) {
                if (new_pairing) nearby_capture(&desc);
                // A trusted nearby device never stays connected (and a saved
                // computer waits until the window closes).
                ble_gap_terminate(event->enc_change.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
                return 0;
            }
            ESP_LOGI(TAG, "secure link");
        } else if (event->enc_change.status == 0 &&
                   ble_gap_conn_find(event->enc_change.conn_handle, &desc) == 0) {
            // Encrypted without a passkey (a "Just Works" pairing from a
            // computer with no keyboard or screen): never keep that bond.
            ESP_LOGW(TAG, "unauthenticated pairing: forgetting it and disconnecting");
            ble_store_util_delete_peer(&desc.peer_id_addr);
            ble_gap_terminate(event->enc_change.conn_handle, BLE_ERR_AUTH_FAIL);
        } else {
            // E.g. a phone added as a nearby device, whose pairing the
            // Sticky has forgotten: free the one connection at once.
            ESP_LOGW(TAG, "link not secured (%d)", event->enc_change.status);
            ble_gap_terminate(event->enc_change.conn_handle, BLE_ERR_AUTH_FAIL);
        }
        return 0;
    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        // A new computer wants to pair: only while the window is open, and
        // only with a code the owner reads off the Sticky.
        struct ble_sm_io io = {0};
        lock();
        const bool open = s_pairing && esp_timer_get_time() < s_pair_until;
        if (open && event->passkey.params.action == BLE_SM_IOACT_DISP) {
            s_passkey = esp_random() % 1000000;
            s_passkey_shown = true;
            io.action = BLE_SM_IOACT_DISP;
            io.passkey = s_passkey;
        }
        unlock();
        if (io.action == BLE_SM_IOACT_DISP) {
            ble_sm_inject_io(event->passkey.conn_handle, &io);
        } else {
            ESP_LOGW(TAG, "pairing refused (window closed or not a passkey pairing)");
            ble_gap_terminate(event->passkey.conn_handle, BLE_ERR_AUTH_FAIL);
        }
        return 0;
    }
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
    if (s_pairing && now >= s_pair_until) {
        s_pairing = false;
        s_pair_nearby = false;
        s_passkey = 0;
        s_passkey_shown = false;
    }
    const uint16_t conn = s_conn;
    const bool stale = conn != BLE_HS_CONN_HANDLE_NONE && !s_pairing && now - s_conn_since > SECURE_WITHIN_US;
    unlock();
    if (stale && !link_secure(conn)) {
        ESP_LOGW(TAG, "dropping a link that never secured");
        ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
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
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_DISP_ONLY;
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
    ble_store_config_init();
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;  // full: the oldest computer goes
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
    out->passkey = s_passkey;
    out->passkey_shown = s_passkey_shown;
    const int64_t left = s_pair_until - esp_timer_get_time();
    out->pairing_left_s = s_pairing && left > 0 ? (uint16_t)((left + 999999) / 1000000) : 0;
    out->just_paired = s_just_paired;
    out->pairing_nearby = s_pairing && s_pair_nearby;
    out->nearby_added = s_nearby_added;
    out->nearby_full = s_nearby_full;
    out->typing = s_keys != NULL;
    unlock();
    out->secure = link_secure(conn);
}

esp_err_t ble_keyboard_pair(bool open)
{
    if (!s_started) return ESP_ERR_INVALID_STATE;
    lock();
    s_pairing = open;
    s_pair_nearby = false;
    s_pair_until = esp_timer_get_time() + BLE_KEYBOARD_PAIR_SECONDS * 1000000LL;
    s_passkey = 0;
    s_passkey_shown = false;
    s_just_paired = false;
    const uint16_t conn = s_conn;
    unlock();
    // A computer already connected (secure or not) is left alone; another
    // one can only pair once it disconnects (one link at a time).
    if (conn == BLE_HS_CONN_HANDLE_NONE) restart_advertising();
    return ESP_OK;
}

esp_err_t ble_keyboard_pair_nearby(bool open)
{
    if (!s_started) return ESP_ERR_INVALID_STATE;
    lock();
    s_pairing = open;
    s_pair_nearby = open;
    s_pair_until = esp_timer_get_time() + BLE_KEYBOARD_PAIR_SECONDS * 1000000LL;
    s_passkey = 0;
    s_passkey_shown = false;
    s_just_paired = false;
    s_nearby_added = false;
    s_nearby_full = false;
    const uint16_t conn = s_conn;
    unlock();
    // One link at a time: a connected computer steps aside while the phone
    // pairs (it reconnects once the window closes).
    if (open && conn != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    } else if (conn == BLE_HS_CONN_HANDLE_NONE) {
        restart_advertising();
    }
    return ESP_OK;
}

int ble_keyboard_hosts(uint8_t addr[BLE_KEYBOARD_MAX_HOSTS][6], bool connected[BLE_KEYBOARD_MAX_HOSTS])
{
    if (!s_started) return 0;
    ble_addr_t peers[BLE_KEYBOARD_MAX_HOSTS];
    int count = 0;
    if (ble_store_util_bonded_peers(peers, &count, BLE_KEYBOARD_MAX_HOSTS) != 0) return 0;
    struct ble_gap_conn_desc desc;
    const bool have = s_conn != BLE_HS_CONN_HANDLE_NONE && ble_gap_conn_find(s_conn, &desc) == 0;
    for (int i = 0; i < count; i++) {
        for (int b = 0; b < 6; b++) addr[i][b] = peers[i].val[5 - b];
        connected[i] = have && ble_addr_cmp(&desc.peer_id_addr, &peers[i]) == 0;
    }
    return count;
}

esp_err_t ble_keyboard_forget(int index)
{
    ble_addr_t peers[BLE_KEYBOARD_MAX_HOSTS];
    int count = 0;
    if (!s_started || ble_store_util_bonded_peers(peers, &count, BLE_KEYBOARD_MAX_HOSTS) != 0 || index < 0 ||
        index >= count) {
        return ESP_ERR_NOT_FOUND;
    }
    return ble_gap_unpair(&peers[index]) == 0 ? ESP_OK : ESP_FAIL;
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

#define SETTLE_US      (1500LL * 1000)  // after a link becomes secure
#define RETRY_FOR_US   (3000LL * 1000)  // keep retrying a report this long

// The connection interval in ms (at least 8): reports go no faster.
static uint32_t conn_interval_ms(void)
{
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(s_conn, &desc) != 0) return 15;
    const uint32_t ms = (uint32_t)desc.conn_itvl * 5 / 4;  // 1.25 ms units
    return ms < 8 ? 8 : ms;
}

// One report, retried while the link lasts (NimBLE out of buffers).
static bool send_report(uint8_t id, uint8_t *data, size_t len)
{
    const int64_t give_up = esp_timer_get_time() + RETRY_FOR_US;
    while (true) {
        if (!link_secure(s_conn)) return false;
        if (esp_hidd_dev_input_set(s_dev, 0, id, data, len) == ESP_OK) return true;
        if (esp_timer_get_time() > give_up) return false;
        vTaskDelay(pdMS_TO_TICKS(conn_interval_ms() + 10));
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

static void type_task(void *arg)
{
    (void)arg;
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        // A link that just became secure: let the computer finish setting
        // up (subscribing to the keyboard) before the first key.
        lock();
        const int64_t settle = s_secure_since + SETTLE_US - esp_timer_get_time();
        unlock();
        if (settle > 0) vTaskDelay(pdMS_TO_TICKS((uint32_t)(settle / 1000) + 1));
        const uint32_t user_ms = s_slow ? 60 : 15;
        const uint32_t itvl = conn_interval_ms();
        const TickType_t pause = pdMS_TO_TICKS(user_ms > itvl ? user_ms : itvl);
        bool ok = send_keys(0, 0);  // start from all keys up
        vTaskDelay(pause);
        for (size_t i = 0; ok && !s_cancel && s_keys != NULL && i < s_nkeys; i++) {
            const keystroke_t ks = s_keys[i];
            if (ks.mod == KEY_WAIT_MOD) {
                vTaskDelay(pdMS_TO_TICKS(10 * (uint32_t)ks.usage));
                continue;
            }
            const bool media = ks.mod == KEY_MEDIA_MOD;
            ok = media ? send_consumer(ks.usage) : send_keys(ks.mod, ks.usage);
            vTaskDelay(pause);
            // Always let go, even after a failed press.
            const bool up = media ? send_consumer(0) : send_keys(0, 0);
            ok = ok && up;
            vTaskDelay(pause);
        }
        if (!ok) {
            ESP_LOGW(TAG, "typing stopped: the link went away");
            send_keys(0, 0);  // one more try at "all up"
            send_consumer(0);
        }
        lock();
        wipe_keys();
        s_cancel = false;
        unlock();
    }
}

esp_err_t ble_keyboard_send(const keystroke_t *keys, size_t count)
{
    if (!s_started) return ESP_ERR_INVALID_STATE;
    if (!link_secure(s_conn)) return ESP_ERR_INVALID_STATE;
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
    return ESP_OK;
}

esp_err_t ble_keyboard_type(const char *text)
{
    if (!s_started || !link_secure(s_conn)) return ESP_ERR_INVALID_STATE;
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

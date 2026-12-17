// Sticky Vault - trusted nearby devices (see ble_nearby.h). Nothing here is
// secret; a phone's IRK only tells its addresses apart from others.
#include "ble_nearby.h"

#include <stdio.h>
#include <string.h>

#include "ble_keyboard.h"
#include "ble_rpa.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "nvs.h"

static const char *TAG = "nearby";

#define NVS_NS        "nearby"
#define NVS_KEY       "list"
#define FOUND_KEEP_US (30LL * 1000 * 1000)

typedef struct {
    char name[BLE_NEARBY_NAME_MAX + 1];
    uint8_t addr[6];    // identity / fixed address, least significant first
    uint8_t addr_type;
    uint8_t has_irk;
    uint8_t irk[16];
    uint8_t linked;     // a connected phone (v0.17.0; older lists lack it)
} entry_t;

#define OLD_ENTRY_SIZE (sizeof(entry_t) - 1)  // v0.16 entries

typedef struct {
    ble_nearby_found_t d;
    int64_t at;
} found_t;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static entry_t s_list[BLE_NEARBY_MAX];
static int s_count;
static int64_t s_seen[BLE_NEARBY_MAX];  // 0 = not heard
static volatile bool s_paused;           // scan paused (typing, forgetting)
static int64_t s_paused_at;
static int8_t s_rssi[BLE_NEARBY_MAX];
static bool s_linked_now[BLE_NEARBY_MAX];  // a connected phone's link is up
static found_t s_found[BLE_NEARBY_FOUND_MAX];
static bool s_ready, s_want, s_scanning;
#define SCAN_SESSION_US (5LL * 1000000)
static int64_t s_scan_started;  // the scan session's start (duplicate filter)

static void save(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READWRITE, &nvs) != ESP_OK) return;
    entry_t copy[BLE_NEARBY_MAX];
    portENTER_CRITICAL(&s_lock);
    const int n = s_count;
    memcpy(copy, s_list, sizeof copy);
    portEXIT_CRITICAL(&s_lock);
    if (n > 0) {
        nvs_set_blob(nvs, NVS_KEY, copy, (size_t)n * sizeof(entry_t));
    } else {
        nvs_erase_key(nvs, NVS_KEY);
    }
    nvs_commit(nvs);
    nvs_close(nvs);
}

void ble_nearby_init(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READONLY, &nvs) != ESP_OK) return;
    entry_t list[BLE_NEARBY_MAX];
    size_t len = sizeof list;
    if (nvs_get_blob(nvs, NVS_KEY, list, &len) == ESP_OK) {
        portENTER_CRITICAL(&s_lock);
        if (len % sizeof(entry_t) == 0) {
            memcpy(s_list, list, len);
            s_count = (int)(len / sizeof(entry_t));
        } else if (len % OLD_ENTRY_SIZE == 0 && len / OLD_ENTRY_SIZE <= BLE_NEARBY_MAX) {
            // A v0.16 list: the same entries without `linked`.
            s_count = (int)(len / OLD_ENTRY_SIZE);
            const uint8_t *raw = (const uint8_t *)list;
            entry_t moved[BLE_NEARBY_MAX] = {0};
            for (int i = 0; i < s_count; i++) memcpy(&moved[i], raw + i * OLD_ENTRY_SIZE, OLD_ENTRY_SIZE);
            memcpy(s_list, moved, sizeof moved);
        }
        for (int i = 0; i < s_count; i++) s_list[i].name[BLE_NEARBY_NAME_MAX] = 0;
        portEXIT_CRITICAL(&s_lock);
    }
    nvs_close(nvs);
}

int ble_nearby_count(void)
{
    return s_count;
}

bool ble_nearby_get(int index, ble_nearby_info_t *out)
{
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    const bool ok = index >= 0 && index < s_count;
    if (ok) {
        memcpy(out->name, s_list[index].name, sizeof out->name);
        out->seen_ago_s = s_seen[index] ? (int32_t)((now - s_seen[index]) / 1000000) : -1;
        out->rssi = s_rssi[index];
        out->linked = s_list[index].linked != 0;
        out->connected = s_linked_now[index];
    }
    portEXIT_CRITICAL(&s_lock);
    return ok;
}

esp_err_t ble_nearby_forget(int index)
{
    entry_t gone = {0};
    portENTER_CRITICAL(&s_lock);
    const bool ok = index >= 0 && index < s_count;
    if (ok) {
        gone = s_list[index];
        for (int i = index; i + 1 < s_count; i++) {
            s_list[i] = s_list[i + 1];
            s_seen[i] = s_seen[i + 1];
            s_rssi[i] = s_rssi[i + 1];
            s_linked_now[i] = s_linked_now[i + 1];
        }
        s_count--;
        memset(&s_list[s_count], 0, sizeof s_list[0]);
        s_seen[s_count] = 0;
        s_linked_now[s_count] = false;
    }
    portEXIT_CRITICAL(&s_lock);
    if (!ok) return ESP_ERR_INVALID_ARG;
    save();
    if (gone.linked) {
        // A connected phone: drop its pairing (and the link) too.
        ble_keyboard_unpair(gone.addr, gone.addr_type);
    }
    return ESP_OK;
}

esp_err_t ble_nearby_rename(int index, const char *name)
{
    portENTER_CRITICAL(&s_lock);
    const bool ok = index >= 0 && index < s_count && name != NULL && name[0];
    if (ok) {
        strncpy(s_list[index].name, name, BLE_NEARBY_NAME_MAX);
        s_list[index].name[BLE_NEARBY_NAME_MAX] = 0;
    }
    portEXIT_CRITICAL(&s_lock);
    if (!ok) return ESP_ERR_INVALID_ARG;
    save();
    return ESP_OK;
}

esp_err_t ble_nearby_add(const uint8_t addr[6], uint8_t addr_type, const uint8_t *irk, const char *name,
                         bool linked)
{
    esp_err_t err = ESP_OK;
    portENTER_CRITICAL(&s_lock);
    int at = -1;
    for (int i = 0; i < s_count; i++) {
        if (memcmp(s_list[i].addr, addr, 6) == 0) at = i;
    }
    if (at < 0) {
        if (s_count >= BLE_NEARBY_MAX) {
            err = ESP_ERR_NO_MEM;
        } else {
            at = s_count++;
            memset(&s_list[at], 0, sizeof s_list[at]);
            s_seen[at] = esp_timer_get_time();  // it is right here now
        }
    }
    if (at >= 0) {
        entry_t *e = &s_list[at];
        memcpy(e->addr, addr, 6);
        e->addr_type = addr_type;
        e->has_irk = irk != NULL;
        if (irk != NULL) memcpy(e->irk, irk, 16);
        e->linked = linked;
        if (name != NULL && name[0]) {
            strncpy(e->name, name, BLE_NEARBY_NAME_MAX);
            e->name[BLE_NEARBY_NAME_MAX] = 0;
        }
    }
    portEXIT_CRITICAL(&s_lock);
    if (err == ESP_OK) save();
    return err;
}

int ble_nearby_unlink_all(void)
{
    int n = 0;
    portENTER_CRITICAL(&s_lock);
    for (int i = 0; i < s_count; i++) {
        if (s_list[i].linked) {
            s_list[i].linked = 0;
            s_linked_now[i] = false;
            n++;
        }
    }
    portEXIT_CRITICAL(&s_lock);
    if (n > 0) save();
    return n;
}

bool ble_nearby_is_linked(const uint8_t addr[6])
{
    bool linked = false;
    portENTER_CRITICAL(&s_lock);
    for (int i = 0; i < s_count; i++) {
        if (s_list[i].linked && memcmp(s_list[i].addr, addr, 6) == 0) linked = true;
    }
    portEXIT_CRITICAL(&s_lock);
    return linked;
}

void ble_nearby_link(const uint8_t addr[6], bool connected, int8_t rssi)
{
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    for (int i = 0; i < s_count; i++) {
        if (!s_list[i].linked || memcmp(s_list[i].addr, addr, 6) != 0) continue;
        s_linked_now[i] = connected;
        s_seen[i] = now;  // up now, or last up just now
        if (connected && rssi != 0) s_rssi[i] = rssi;
    }
    portEXIT_CRITICAL(&s_lock);
}

bool ble_nearby_any_seen(uint32_t seconds)
{
    const int64_t now = esp_timer_get_time();
    // While the scan is paused, listened-for devices count as of the pause.
    const int64_t since = (s_paused ? s_paused_at : now) - (int64_t)seconds * 1000000;
    // A connected phone tells at once when it goes: only a short grace.
    const uint32_t grace = seconds < BLE_NEARBY_LINK_GRACE_S ? seconds : BLE_NEARBY_LINK_GRACE_S;
    const int64_t link_since = now - (int64_t)grace * 1000000;
    bool seen = false;
    portENTER_CRITICAL(&s_lock);
    for (int i = 0; i < s_count; i++) {
        if (s_list[i].linked) {
            if (s_linked_now[i] || (s_seen[i] != 0 && s_seen[i] >= link_since)) seen = true;
        } else if (s_seen[i] != 0 && s_seen[i] >= since) {
            seen = true;
        }
    }
    portEXIT_CRITICAL(&s_lock);
    return seen;
}

int ble_nearby_found(ble_nearby_found_t *out, int max)
{
    const int64_t since = esp_timer_get_time() - FOUND_KEEP_US;
    int n = 0;
    portENTER_CRITICAL(&s_lock);
    for (int i = 0; i < BLE_NEARBY_FOUND_MAX && n < max; i++) {
        if (s_found[i].at != 0 && s_found[i].at >= since) out[n++] = s_found[i].d;
    }
    portEXIT_CRITICAL(&s_lock);
    // Strongest first.
    for (int i = 1; i < n; i++) {
        for (int j = i; j > 0 && out[j].rssi > out[j - 1].rssi; j--) {
            const ble_nearby_found_t t = out[j];
            out[j] = out[j - 1];
            out[j - 1] = t;
        }
    }
    return n;
}

// The advertised name (complete or shortened), printable ASCII only.
static void adv_name(const uint8_t *data, uint8_t len, char *out)
{
    out[0] = 0;
    for (int i = 0; i + 1 < len;) {
        const uint8_t l = data[i];
        if (l == 0 || i + 1 + l > len) break;
        const uint8_t type = data[i + 1];
        if (type == 0x09 || (type == 0x08 && out[0] == 0)) {
            int n = 0;
            for (int k = 0; k < l - 1 && n < BLE_NEARBY_NAME_MAX; k++) {
                const char c = (char)data[i + 2 + k];
                if (c >= 0x20 && c <= 0x7E) out[n++] = c;
            }
            out[n] = 0;
        }
        i += 1 + l;
    }
}

static void heard(const struct ble_gap_disc_desc *d)
{
    const uint8_t *a = d->addr.val;
    const bool rpa = d->addr.type == BLE_ADDR_RANDOM && ble_rpa_is_resolvable(a);
    const bool fixed = d->addr.type == BLE_ADDR_PUBLIC ||
                       (d->addr.type == BLE_ADDR_RANDOM && (a[5] & 0xC0) == 0xC0);
    // Types 2 / 3: the radio already resolved a private address with a key
    // in its resolving list, and reports the identity address (a phone
    // added with Listen For Phone, whose key stays there - docs/BLUETOOTH.md).
    const bool resolved = d->addr.type == BLE_ADDR_PUBLIC_ID || d->addr.type == BLE_ADDR_RANDOM_ID;
    // The trusted list: copy the keys out, resolve without the lock (AES).
    entry_t list[BLE_NEARBY_MAX];
    portENTER_CRITICAL(&s_lock);
    const int n = s_count;
    memcpy(list, s_list, sizeof list);
    portEXIT_CRITICAL(&s_lock);
    int match = -1;
    for (int i = 0; i < n && match < 0; i++) {
        if (memcmp(list[i].addr, a, 6) == 0 && (fixed || resolved || !list[i].has_irk)) {
            match = i;
        } else if (rpa && list[i].has_irk && ble_rpa_matches(list[i].irk, a)) {
            match = i;
        }
    }
    const int64_t now = esp_timer_get_time();
    if (match >= 0) {
        portENTER_CRITICAL(&s_lock);
        if (match < s_count) {
            s_seen[match] = now;
            s_rssi[match] = d->rssi;
        }
        portEXIT_CRITICAL(&s_lock);
    }
    if (!fixed) return;
    // Remember fixed-address devices for "Add From Scan".
    char name[BLE_NEARBY_NAME_MAX + 1];
    adv_name(d->data, d->length_data, name);
    portENTER_CRITICAL(&s_lock);
    int slot = -1, oldest = 0;
    for (int i = 0; i < BLE_NEARBY_FOUND_MAX; i++) {
        if (s_found[i].at != 0 && memcmp(s_found[i].d.addr, a, 6) == 0) slot = i;
        if (s_found[i].at < s_found[oldest].at) oldest = i;
    }
    if (slot < 0) {
        slot = oldest;
        memset(&s_found[slot], 0, sizeof s_found[slot]);
        memcpy(s_found[slot].d.addr, a, 6);
        s_found[slot].d.addr_type = d->addr.type == BLE_ADDR_PUBLIC ? 0 : 1;
    }
    if (name[0]) memcpy(s_found[slot].d.name, name, sizeof name);
    s_found[slot].d.rssi = d->rssi;
    s_found[slot].at = now;
    portEXIT_CRITICAL(&s_lock);
}

static int disc_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_DISC:
        heard(&event->disc);
        return 0;
    case BLE_GAP_EVENT_DISC_COMPLETE:
        s_scanning = false;  // the tick starts it again while wanted
        return 0;
    default:
        return 0;
    }
}

static void scan_update(void)
{
    if (!s_ready) return;
    const bool want = s_want && !s_paused;
    const int64_t now = esp_timer_get_time();
    // v0.18.6: the radio reports each device once per scan session (its
    // duplicate filter), and the session restarts every 5 s, so a device is
    // still heard every 5 s. v0.16-v0.18.5 passed every advertisement up
    // (filter off): in a busy room hundreds a second, each checked with AES
    // against every phone's key on the Bluetooth core - the same core the
    // touch screen was read on (Tom, v0.18.4: taps "often unresponsive").
    if (want && s_scanning && now - s_scan_started > SCAN_SESSION_US) {
        ble_gap_disc_cancel();
        s_scanning = false;
    }
    if (want && !s_scanning) {
        // Passive and light: listen 30 ms of every 100 ms.
        const struct ble_gap_disc_params params = {
            .itvl = BLE_GAP_SCAN_ITVL_MS(100),
            .window = BLE_GAP_SCAN_WIN_MS(30),
            .filter_policy = 0,
            .limited = 0,
            .passive = 1,
            .filter_duplicates = 1,
        };
        const int rc = ble_gap_disc(BLE_OWN_ADDR_PUBLIC, BLE_HS_FOREVER, &params, disc_event, NULL);
        if (rc == 0 || rc == BLE_HS_EALREADY) {
            s_scanning = true;
            s_scan_started = now;
        } else {
            ESP_LOGW(TAG, "scan did not start (%d)", rc);
        }
    } else if (!want && s_scanning) {
        ble_gap_disc_cancel();
        s_scanning = false;
    }
}

bool ble_nearby_needs_scan(void)
{
    bool any = false;
    portENTER_CRITICAL(&s_lock);
    for (int i = 0; i < s_count; i++) any = any || !s_list[i].linked;
    portEXIT_CRITICAL(&s_lock);
    return any;
}

void ble_nearby_want_scan(bool on)
{
    s_want = on;
}

void ble_nearby_pause_scan(bool pause)
{
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    if (pause && !s_paused) {
        s_paused_at = now;
    } else if (!pause && s_paused) {
        // The pause doesn't count as time unheard: listened-for devices
        // heard before it are as recent as they were when it began.
        for (int i = 0; i < s_count; i++) {
            if (s_seen[i] != 0 && !s_list[i].linked) {
                s_seen[i] += now - s_paused_at;
                if (s_seen[i] > now) s_seen[i] = now;
            }
        }
    }
    s_paused = pause;
    portEXIT_CRITICAL(&s_lock);
    scan_update();
}

void ble_nearby_host_ready(void)
{
    s_ready = true;
    scan_update();
}

void ble_nearby_tick(void)
{
    scan_update();
}

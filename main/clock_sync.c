// Sticky Vault - clock over Wi-Fi (see clock_sync.h). Never logs a network
// password; the copies made for a sync are wiped after it and by the wipe
// hook.
#include "clock_sync.h"

#include <string.h>
#include <strings.h>
#include <sys/time.h>
#include <time.h>

#include "ble_keyboard.h"
#include "bsp_sticky.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "nvs.h"
#include "ui_display.h"
#include "vault.h"

static const char *TAG = "clock";

#define NVS_NS        "clock"
#define EARLIEST      1735689600LL            // 2025-01-01: before this the clock isn't set
#define SYNC_EVERY_S  (24 * 3600LL)           // once a day is plenty: the clock chip keeps time
#define RETRY_S       3600LL                  // after a failed try (by the clock)
#define RETRY_US      (3600LL * 1000 * 1000)  // ...and within this power-up
#define FIRST_US      (5LL * 1000 * 1000)     // after the vault opens, let the screen settle
#define NETS_MAX      4
#define CONNECT_MS    12000
#define SNTP_MS       10000

typedef struct {
    char ssid[33];
    char pass[65];
} net_t;

static net_t *s_nets;  // PSRAM copy for the running sync, wiped after
static int s_nets_n;
static volatile bool s_running, s_cancel;
static int64_t s_next_us;  // esp_timer: no try before this
static bool s_was_open;
static EventGroupHandle_t s_events;
#define GOT_IP BIT0
#define FAILED BIT1

static void wipe(void *p, size_t n)
{
    volatile uint8_t *b = p;
    while (n--) *b++ = 0;
}

static void wipe_nets(void)
{
    if (s_nets) wipe(s_nets, NETS_MAX * sizeof *s_nets);
}

static void wipe_hook(void)
{
    s_cancel = true;
    wipe_nets();
}

static int64_t nvs_i64(const char *key)
{
    int64_t v = 0;
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READONLY, &nvs) == ESP_OK) {
        nvs_get_i64(nvs, key, &v);
        nvs_close(nvs);
    }
    return v;
}

static void nvs_set(const char *key, int64_t v)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READWRITE, &nvs) != ESP_OK) return;
    if (nvs_set_i64(nvs, key, v) == ESP_OK) nvs_commit(nvs);
    nvs_close(nvs);
}

int64_t clock_sync_last(void)
{
    return nvs_i64("last");
}

// The vault's "wifi:<name>" entries (the vault is open; the UI lock keeps
// it from closing meanwhile).
static int copy_networks(void)
{
    int n = 0;
    ui_lock();
    const size_t count = vault_is_unlocked() ? vault_entry_count() : 0;
    for (size_t i = 0; i < count && n < NETS_MAX; i++) {
        const kp_entry_t *e = vault_entry(i);
        if (e == NULL || e->url == NULL || strncasecmp(e->url, "wifi:", 5) != 0) continue;
        const char *ssid = e->url + 5;
        const char *pass = e->password ? e->password : "";
        if (ssid[0] == '\0' || strlen(ssid) > 32 || strlen(pass) > 64) continue;
        strcpy(s_nets[n].ssid, ssid);
        strcpy(s_nets[n].pass, pass);
        n++;
    }
    ui_unlock();
    return n;
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)data;
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) xEventGroupSetBits(s_events, GOT_IP);
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) xEventGroupSetBits(s_events, FAILED);
}

// Scan, join the strongest known network, ask a time server.
static bool sync_once(void)
{
    wifi_ap_record_t *aps = NULL;
    bool ok = false;
    uint16_t found = 0;
    if (esp_wifi_scan_start(NULL, true) == ESP_OK && esp_wifi_scan_get_ap_num(&found) == ESP_OK && found > 0) {
        if (found > 30) found = 30;
        aps = heap_caps_calloc(found, sizeof *aps, MALLOC_CAP_SPIRAM);
        if (aps && esp_wifi_scan_get_ap_records(&found, aps) != ESP_OK) found = 0;
    }
    esp_wifi_clear_ap_list();
    // Records come strongest first: take the first known one.
    int pick = -1;
    for (int a = 0; aps && a < found && pick < 0; a++) {
        for (int k = 0; k < s_nets_n; k++) {
            if (strcmp((const char *)aps[a].ssid, s_nets[k].ssid) == 0) pick = k;
        }
    }
    free(aps);
    if (pick < 0 || s_cancel) {
        ESP_LOGI(TAG, "none of the vault's Wi-Fi networks is in range");
        return false;
    }
    wifi_config_t wc = {0};
    memcpy(wc.sta.ssid, s_nets[pick].ssid, strlen(s_nets[pick].ssid));
    memcpy(wc.sta.password, s_nets[pick].pass, strlen(s_nets[pick].pass));
    wc.sta.threshold.authmode = s_nets[pick].pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    wc.sta.pmf_cfg.capable = true;
    xEventGroupClearBits(s_events, GOT_IP | FAILED);
    if (esp_wifi_set_config(WIFI_IF_STA, &wc) == ESP_OK && esp_wifi_connect() == ESP_OK) {
        const EventBits_t bits =
            xEventGroupWaitBits(s_events, GOT_IP | FAILED, pdFALSE, pdFALSE, pdMS_TO_TICKS(CONNECT_MS));
        if ((bits & GOT_IP) && !s_cancel) {
            esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(
                2, ESP_SNTP_SERVER_LIST("pool.ntp.org", "time.google.com"));
            if (esp_netif_sntp_init(&cfg) == ESP_OK) {
                ok = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(SNTP_MS)) == ESP_OK;
                esp_netif_sntp_deinit();
            }
        } else {
            ESP_LOGI(TAG, "could not join the Wi-Fi network");
        }
        esp_wifi_disconnect();
    }
    wipe(&wc, sizeof wc);
    return ok;
}

static void sync_task(void *arg)
{
    (void)arg;
    static bool netif_ready;
    if (!netif_ready) {
        esp_netif_init();
        const esp_err_t err = esp_event_loop_create_default();
        netif_ready = err == ESP_OK || err == ESP_ERR_INVALID_STATE;
    }
    if (s_events == NULL) s_events = xEventGroupCreate();
    bool ok = false;
    esp_netif_t *netif = netif_ready && s_events ? esp_netif_create_default_wifi_sta() : NULL;
    if (netif != NULL) {
        esp_event_handler_instance_t h1 = NULL, h2 = NULL;
        esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL, &h1);
        esp_event_handler_instance_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, on_event, NULL, &h2);
        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        if (esp_wifi_init(&cfg) == ESP_OK) {
            esp_wifi_set_storage(WIFI_STORAGE_RAM);  // nothing about the network is saved
            if (esp_wifi_set_mode(WIFI_MODE_STA) == ESP_OK && esp_wifi_start() == ESP_OK) {
                ok = sync_once();
                esp_wifi_stop();
            }
            esp_wifi_deinit();
        }
        esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, h1);
        esp_event_handler_instance_unregister(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, h2);
        esp_netif_destroy_default_wifi(netif);
    }
    wipe_nets();
    s_nets_n = 0;
    time_t now = time(NULL);
    if (ok && now >= EARLIEST) {
        bsp_rtc_set_utc(now);
        nvs_set("last", now);
        ESP_LOGI(TAG, "clock set over Wi-Fi");
    } else {
        if (now >= EARLIEST) nvs_set("tried", now);
        ESP_LOGI(TAG, "clock not set over Wi-Fi this time");
    }
    s_next_us = ok ? INT64_MAX : esp_timer_get_time() + RETRY_US;
    s_running = false;
    vTaskDelete(NULL);
}

void clock_sync_tick(void)
{
    const bool open = vault_is_unlocked();
    const int64_t t = esp_timer_get_time();
    if (open && !s_was_open) s_next_us = t + FIRST_US;  // each unlock looks once
    s_was_open = open;
    if (!open || s_running || t < s_next_us) return;
    // Wi-Fi and Bluetooth share the radio: never scan for Wi-Fi while a
    // pairing is going on or text is being typed. Look again in 30 s.
    ble_keyboard_status_t bt;
    ble_keyboard_status(&bt);
    if (bt.pairing || bt.code_kind != BLE_CODE_NONE || bt.typing) {
        s_next_us = t + 30LL * 1000 * 1000;
        return;
    }
    s_next_us = t + RETRY_US;  // whatever happens next, not again soon
    const time_t now = time(NULL);
    if (now >= EARLIEST) {
        if (now - clock_sync_last() < SYNC_EVERY_S || now - nvs_i64("tried") < RETRY_S) return;
    }
    if (s_nets == NULL) {
        s_nets = heap_caps_calloc(NETS_MAX, sizeof *s_nets, MALLOC_CAP_SPIRAM);
        if (s_nets == NULL) return;
        bsp_register_wipe_hook(wipe_hook);
    }
    s_cancel = false;
    s_nets_n = copy_networks();
    if (s_nets_n == 0) {
        s_next_us = INT64_MAX;  // no Wi-Fi entries: look again at the next unlock
        return;
    }
    s_running = true;
    if (xTaskCreate(sync_task, "clock", 6144, NULL, 1, NULL) != pdPASS) {
        wipe_nets();
        s_running = false;
    }
}

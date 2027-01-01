// Sticky Vault - USB lock and Dev Mode. See usb_lock.h.
#include "usb_lock.h"

#include <stdatomic.h>
#include <stdint.h>

#include "bsp_sticky.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "ui_display.h"
#include "ui_screens.h"
#include "vault.h"

static const char *TAG = "usb_lock";

#define NVS_NS "devmode"
#define NVS_KEY "start"  // UTC seconds when it was turned on
#define LENGTH_S (DEV_MODE_HOURS * 3600LL)

static atomic_bool s_on;
static int64_t s_start;  // written before s_on is set

static esp_err_t store(int64_t start)  // 0 = off
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    err = nvs_set_i64(nvs, NVS_KEY, start);
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

static bool in_time(int64_t now)
{
    return now >= s_start - 60 && now < s_start + LENGTH_S;  // a clock sync may step back a little
}

void dev_mode_init(void)
{
    nvs_handle_t nvs;
    int64_t start = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &nvs) == ESP_OK) {
        if (nvs_get_i64(nvs, NVS_KEY, &start) != ESP_OK) start = 0;
        nvs_close(nvs);
    }
    if (start == 0) return;
    int64_t now = 0;
    bool valid = false;
    for (int i = 0; i < 3 && bsp_rtc_get_utc(&now, &valid) != ESP_OK; i++) {
        valid = false;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    s_start = start;
    if (!valid || !in_time(now)) {  // no clock = no way to tell: off
        store(0);
        ESP_LOGI(TAG, "Dev Mode ended");
        return;
    }
    atomic_store(&s_on, true);
    ui_set_dev_mode(true);
    ESP_LOGW(TAG, "Dev Mode is on: USB is open while locked");
}

bool dev_mode_on(void)
{
    return atomic_load(&s_on);
}

esp_err_t dev_mode_set(bool on)
{
    if (!on) {
        atomic_store(&s_on, false);
        ui_set_dev_mode(false);
        ESP_LOGI(TAG, "Dev Mode off");
        return store(0);
    }
    int64_t now;
    bool valid = false;
    if (!vault_is_unlocked() || bsp_rtc_get_utc(&now, &valid) != ESP_OK || !valid) return ESP_ERR_INVALID_STATE;
    const esp_err_t err = store(now);
    if (err != ESP_OK) return err;
    s_start = now;
    atomic_store(&s_on, true);
    ui_set_dev_mode(true);
    ESP_LOGW(TAG, "Dev Mode on for %d hours", DEV_MODE_HOURS);
    return ESP_OK;
}

void dev_mode_tick(void)
{
    static int64_t last;
    const int64_t up = esp_timer_get_time();
    if (!dev_mode_on() || up - last < 30 * 1000000LL) return;
    last = up;
    int64_t now;
    bool valid = false;
    if (bsp_rtc_get_utc(&now, &valid) != ESP_OK) return;  // a missed read: next time
    ui_lock();  // not in the middle of a tap on the Dev Mode page
    if (dev_mode_on() && (!valid || !in_time(now))) dev_mode_set(false);
    ui_unlock();
}

bool usb_access_open(void)
{
    return vault_is_unlocked() || dev_mode_on();
}

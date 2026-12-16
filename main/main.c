// Sticky Vault - firmware entry point.
//
// For now this is a board bring-up program: it latches power, starts the
// board, reports what it finds on the serial log (115200 baud over USB-C),
// clears the screen to white, and goes to sleep safely when the AI button is
// held for 2 seconds. A short AI press wakes it again.
#include <inttypes.h>
#include <time.h>

#include "bsp_sticky.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "main";

#define HOLD_TO_SLEEP_MS  2000
#define IDLE_SLEEP_MS     (5 * 60 * 1000)

static void report_board(void)
{
    static const char *const wake_names[] = {"power on", "AI button", "timer", "other"};
    ESP_LOGI(TAG, "Sticky Vault %s, woke by %s", esp_app_get_description()->version,
             wake_names[bsp_wake_reason()]);

    int64_t now = 0;
    bool valid = false;
    if (bsp_rtc_get_utc(&now, &valid) == ESP_OK) {
        const time_t t = (time_t)now;
        struct tm tm;
        gmtime_r(&t, &tm);
        char text[32];
        strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &tm);
        ESP_LOGI(TAG, "RTC: %s UTC%s", text, valid ? "" : " (not set - needs a time sync)");
    }

    bsp_battery_t battery;
    if (bsp_battery_read(&battery) == ESP_OK) {
        ESP_LOGI(TAG, "Battery: %u%%, %u mV, %d mA%s", battery.percent, battery.millivolts,
                 battery.milliamps, bsp_charging() ? ", charging" : "");
    }

    float celsius = 0, humidity = 0;
    if (bsp_temperature_read(&celsius, &humidity) == ESP_OK) {
        ESP_LOGI(TAG, "Temperature %.1f C, humidity %.0f%%", (double)celsius, (double)humidity);
    }
    ESP_LOGI(TAG, "SD card: %s", bsp_sd_present() ? "inserted" : "none");
}

void app_main(void)
{
    // Must come first: without it the board turns off when the button is let go.
    ESP_ERROR_CHECK(bsp_power_latch());
    ESP_ERROR_CHECK(bsp_init());
    report_board();

    if (bsp_display_init() == ESP_OK) {
        bsp_display_wipe();
    }
    bsp_buzzer_tone(2000, 40);

    int64_t held_since = -1;
    int64_t last_activity = esp_timer_get_time();
    while (true) {
        const int64_t now = esp_timer_get_time();
        if (bsp_button_pressed(BSP_BUTTON_AI)) {
            last_activity = now;
            if (held_since < 0) {
                held_since = now;
            } else if (now - held_since >= HOLD_TO_SLEEP_MS * 1000LL) {
                ESP_LOGI(TAG, "AI button held: wiping and going to sleep");
                bsp_buzzer_tone(1000, 60);
                vTaskDelay(pdMS_TO_TICKS(80));
                bsp_secure_sleep();
                held_since = -1;  // Only here if sleep failed.
            }
        } else {
            held_since = -1;
        }
        if (bsp_button_pressed(BSP_BUTTON_UP) || bsp_button_pressed(BSP_BUTTON_DOWN)) {
            last_activity = now;
        }
        if (now - last_activity >= IDLE_SLEEP_MS * 1000LL && !bsp_external_power()) {
            ESP_LOGI(TAG, "Idle: wiping and going to sleep");
            bsp_secure_sleep();
            last_activity = now;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

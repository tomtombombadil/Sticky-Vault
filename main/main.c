// Sticky Vault - firmware entry point.
//
// Current stage: PIN keypad -> home page -> 2FA codes. There is no vault
// yet, so any PIN of 4-8 digits unlocks, and the 2FA page shows one demo
// account. The clock can be set over USB (console.c, from the web page).
//
// Hold the AI button 2 seconds: wipe the screen and sleep; press it to wake.
// It also sleeps after 5 minutes without a touch or button (on battery).
#include <inttypes.h>
#include <time.h>

#include "bsp_sticky.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "console.h"
#include "totp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ui_display.h"
#include "ui_screens.h"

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

static void show_pin_screen(void);
static void show_home(void);

// Demo 2FA account until the vault exists: the well-known example key
// "JBSWY3DPEHPK3PXP" (the text "Hello!" + 0xDEADBEEF) used in many guides,
// so its codes can be checked against any authenticator app.
static uint8_t s_demo_key[10];
static ui_totp_entry_t s_demo_entries[1];

static void init_demo_entry(void)
{
    size_t len = 0;
    totp_base32_decode("JBSWY3DPEHPK3PXP", s_demo_key, sizeof(s_demo_key), &len);
    s_demo_entries[0] = (ui_totp_entry_t){
        .name = "Demo (JBSWY3DPEHPK3PXP)",
        .params = {s_demo_key, len, TOTP_SHA1, 6, 30},
    };
}

static bool clock_now(int64_t *now)
{
    bool valid = false;
    if (bsp_rtc_get_utc(now, &valid) != ESP_OK) {
        return false;
    }
    return valid;
}

static void show_codes(void)
{
    ui_totp_screen_show(s_demo_entries, 1, clock_now, show_home);
}

static void show_coming_soon(void)
{
    ui_message_screen_show("Coming Soon",
                           "This part of Sticky Vault isn't built yet.\n\n"
                           "Next up: the encrypted vault on the SD card, then the "
                           "Bluetooth keyboard that types for you.",
                           "Home", show_home);
}

static void show_home(void)
{
    static const ui_home_actions_t actions = {
        .codes = show_codes,
        .passwords = show_coming_soon,
        .macros = show_coming_soon,
        .bluetooth = show_coming_soon,
        .lock = show_pin_screen,
    };
    char status[64];
    bsp_battery_t battery;
    int64_t now;
    const bool clock_ok = clock_now(&now);
    if (bsp_battery_read(&battery) == ESP_OK) {
        snprintf(status, sizeof(status), "Battery %u%%%s", battery.percent,
                 clock_ok ? "" : "  -  Clock not set");
    } else {
        snprintf(status, sizeof(status), "%s", clock_ok ? "" : "Clock not set");
    }
    ui_home_screen_show(status, &actions);
}

static void on_pin(const char *pin, size_t length)
{
    (void)pin;  // Never logged. No vault yet, so nothing to check it against.
    ESP_LOGI(TAG, "PIN entered (%u digits)", (unsigned)length);
    show_home();
}

static void show_pin_screen(void)
{
    ui_pin_screen_show("Enter your PIN", on_pin);
}

void app_main(void)
{
    // Must come first: without it the board turns off when the button is let go.
    ESP_ERROR_CHECK(bsp_power_latch());
    ESP_ERROR_CHECK(bsp_init());
    report_board();
    console_start();
    init_demo_entry();

    ui_screens_init();
    if (bsp_display_init() == ESP_OK && ui_display_start(UI_PORTRAIT) == ESP_OK) {
        ui_lock();
        show_pin_screen();
        ui_unlock();
    } else {
        ESP_LOGE(TAG, "screen did not start");
    }
    bsp_buzzer_tone(2000, 40);

    int64_t held_since = -1;
    int64_t last_button = esp_timer_get_time();
    while (true) {
        const int64_t now = esp_timer_get_time();
        if (bsp_button_pressed(BSP_BUTTON_AI)) {
            last_button = now;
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
            last_button = now;
        }
        int64_t last_activity = ui_display_last_touch_us();
        if (last_button > last_activity) {
            last_activity = last_button;
        }
        if (now - last_activity >= IDLE_SLEEP_MS * 1000LL && !bsp_external_power()) {
            ESP_LOGI(TAG, "Idle: wiping and going to sleep");
            bsp_secure_sleep();
            last_button = now;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

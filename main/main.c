// Sticky Vault - firmware entry point.
//
// Boot, then the pages in app.c: the KeePass vault on the SD card (master
// password once, then a PIN), the home page, 2FA codes and passwords. The
// clock can be set over USB (console.c, from the web page).
//
// On USB power (a desk) the Sticky never sleeps: a tap on the AI button, or turning
// it face down, wipes and locks it, and the keypad stays ready (Tom, 2027-01-01).
// It also locks after the Auto-Lock time without a tap (30 minutes, a setting).
// On battery those lock it and put it to sleep, as do 5 minutes without a tap; a tap
// on the AI button wakes it. Held 3 seconds: wipe and restart, like a phone.
#include <inttypes.h>
#include <math.h>
#include <stdatomic.h>
#include <string.h>
#include <time.h>

#include "ble_keyboard.h"
#include "bsp_sticky.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "app.h"
#include "app_bluetooth.h"
#include "clock_sync.h"
#include "owner.h"
#include "console.h"
#include "crash_note.h"
#include "esp_heap_caps.h"
#include "log_ring.h"
#include "usb_lock.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ui_display.h"
#include "ui_screens.h"
#include "vault.h"

static const char *TAG = "main";

#define TAP_MIN_MS        30    // shorter = contact bounce, not a tap
#define TAP_MAX_MS        1000  // let go between this and the restart hold: nothing
#define HOLD_RESTART_MS   3000
#define FACE_DOWN_MS      1500  // screen down this long while unlocked -> lock
#define IDLE_SLEEP_MS     (5 * 60 * 1000)

// The memory keeps its contents through a crash or the reset button, and then no wipe hook
// ran: clear what an open vault may have left. Not after deep sleep (it had no power).
static void wipe_old_memory(void)
{
    if (esp_reset_reason() == ESP_RST_DEEPSLEEP) return;
    const size_t size = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    void *all = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    if (all == NULL) return;
    memset(all, 0, size);
    heap_caps_free(all);
}

static void report_board(void)
{
    static const char *const wake_names[] = {"power on", "AI button", "timer", "other"};
    ESP_LOGI(TAG, "Sticky Vault %s, woke by %s", esp_app_get_description()->version,
             wake_names[bsp_wake_reason()]);
    // Why the last run ended: a crash shows here even when nobody watched it.
    const esp_reset_reason_t why = esp_reset_reason();
    if (why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT ||
        why == ESP_RST_BROWNOUT) {
        ESP_LOGW(TAG, "the last run ended with a %s",
                 why == ESP_RST_PANIC ? "crash" : why == ESP_RST_BROWNOUT ? "power dip" : "watchdog reset");
    }
    crash_note_report();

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

// The charge the computer shows for the Sticky: read before Bluetooth starts,
// then every 10 minutes (ble_keyboard.c decides what is worth telling).
static void battery_tick(void)
{
    static int64_t next;
    const int64_t now = esp_timer_get_time();
    if (now < next) return;
    bsp_battery_t battery;
    const bool ok = bsp_battery_read(&battery) == ESP_OK;
    if (ok) ble_keyboard_set_battery(battery.percent);
    next = now + (ok ? 600 : 5) * 1000000LL;
}

// The phone app's Lock button: the main loop does it.
static atomic_bool s_phone_lock;
static void phone_lock(void) { atomic_store(&s_phone_lock, true); }

// Locks; on battery it sleeps too.
static void lock_up(void)
{
    if (!bsp_external_power()) {
        bsp_secure_sleep();
        return;
    }
    ui_lock();
    app_lock();
    ui_unlock();
}

void app_main(void)
{
    // Must come first: without it the board turns off when the button is let go.
    ESP_ERROR_CHECK(bsp_power_latch());
    // The build starts at Warning: the chip's own start-up lines cost 0.1 s of every wake-up.
    esp_log_level_set("*", ESP_LOG_INFO);
    wipe_old_memory();
    log_ring_start();  // keep the log on the Sticky (USB command logdump)
    ESP_ERROR_CHECK(bsp_init());
    report_board();
    if (vault_init() != ESP_OK) {
        ESP_LOGE(TAG, "vault storage (NVS) did not start");
    }
    vault_on_phone_ask(app_phone_ask);
    dev_mode_init();
    console_start();
    bsp_register_wipe_hook(app_wipe);
    bsp_register_sleep_hook(log_ring_save);  // the log to the card before sleep / restart

    ui_screens_init();
    if (bsp_display_init() == ESP_OK && ui_display_start(UI_LANDSCAPE) == ESP_OK) {
        owner_init();
        ui_after_sleep();
        ui_lock();
        app_start_quick();
        ui_unlock();
    } else {
        ESP_LOGE(TAG, "screen did not start");
    }
    battery_tick();
    ble_keyboard_on_done(app_type_done);
    ble_keyboard_on_lock(phone_lock);
    if (ble_keyboard_start() != ESP_OK) {
        ESP_LOGE(TAG, "Bluetooth keyboard did not start");
    }
    bsp_buzzer_tone(2000, 40);
    // The card shares its wires with the screen: only once the keypad is up.
    ui_display_wait_page(5000);
    app_check_card();
    log_ring_load_saved();  // the card's copy, when the power was off or the Sticky slept

    // A tap = press then release. Acting on the release means the button is
    // up when the board sleeps (it wakes on the button being down), and the
    // press that woke the board is ignored until it has been let go.
    int64_t pressed_since = -1;
    bool armed = !bsp_button_pressed(BSP_BUTTON_AI);
    int64_t last_button = esp_timer_get_time();
    bool up_was = true, down_was = true;
    int64_t last_imu = 0, down_since = -1;  // a button held at start doesn't count
    bool usb_was = bsp_external_power();
    int64_t cleared = last_button;  // when the unlock page was last shown empty
    while (true) {
        const int64_t now = esp_timer_get_time();
        if (bsp_button_pressed(BSP_BUTTON_AI)) {
            last_button = now;
            if (pressed_since < 0) {
                pressed_since = now;
            } else if (armed && now - pressed_since >= HOLD_RESTART_MS * 1000LL) {
                // Still held: the button keeps the board powered through the reset.
                ESP_LOGI(TAG, "AI button held: wiping and restarting");
                bsp_buzzer_tone(1500, 120);
                ui_restart_screen_show();
                bsp_restart();
            }
        } else {
            const int64_t held = pressed_since >= 0 ? now - pressed_since : 0;
            if (armed && held >= TAP_MIN_MS * 1000LL && held < TAP_MAX_MS * 1000LL) {
                ESP_LOGI(TAG, "AI button tapped: locking");
                bsp_buzzer_tone(1000, 60);
                vTaskDelay(pdMS_TO_TICKS(80));
                lock_up();
                cleared = last_button = esp_timer_get_time();
            }
            pressed_since = -1;
            armed = true;
        }
        if (atomic_exchange(&s_phone_lock, false)) {
            ESP_LOGI(TAG, "phone: locking");
            bsp_buzzer_tone(1000, 60);
            ui_lock();
            app_lock();  // stays on, on battery too: it sleeps when idle
            ui_unlock();
            cleared = esp_timer_get_time();
        }
        if (app_restart_wanted()) {
            vTaskDelay(pdMS_TO_TICKS(4000));  // time to read why
            ui_restart_screen_show();
            bsp_restart();
        }
        // Up / Down: the page keys of a paged screen (Tom: the Sticky's own
        // buttons; acts on the press, once).
        const bool up = bsp_button_pressed(BSP_BUTTON_UP), down = bsp_button_pressed(BSP_BUTTON_DOWN);
        if ((up && !up_was) || (down && !down_was)) {
            ui_lock();
            ui_page_step(up && !up_was ? -1 : 1);
            ui_unlock();
        }
        if (up || down) {
            last_button = now;
        }
        up_was = up;
        down_was = down;
        log_ring_tick();
        clock_sync_tick();
        dev_mode_tick();
        battery_tick();

        // Face-down panic lock (spec): turned screen-down while unlocked for
        // FACE_DOWN_MS -> wipe and sleep. The IMU is read every 100 ms.
        if (now - last_imu >= 100 * 1000LL) {
            last_imu = now;
            float x, y, z;
            const bool face_down = vault_is_unlocked() && bsp_imu_read(&x, &y, &z) == ESP_OK && z < -0.7f &&
                                   z < -fabsf(x) && z < -fabsf(y);
            if (!face_down) {
                down_since = -1;
            } else if (down_since < 0) {
                down_since = now;
            } else if (now - down_since >= FACE_DOWN_MS * 1000LL) {
                ESP_LOGI(TAG, "face down: locking");
                down_since = -1;
                lock_up();
            }
        }
        int64_t last_activity = ui_display_last_touch_us();
        if (last_button > last_activity) {
            last_activity = last_button;
        }
        static int64_t phone_at;
        if (now - phone_at >= 1000 * 1000LL) {
            phone_at = now;
            if (app_phone_left()) {
                ESP_LOGI(TAG, "the phone left: locking");
                bsp_buzzer_tone(1000, 60);
                lock_up();
                cleared = esp_timer_get_time();
            }
        }
        ble_keyboard_tell_locked(!vault_is_unlocked());
        // Picked up from the desk: the 5 minutes on battery start now.
        const bool usb = bsp_external_power();
        if (usb_was && !usb) last_button = last_activity = now;
        usb_was = usb;
        // Idle. On battery: sleep. On USB: an open vault locks after the Auto-Lock time;
        // a locked one stays on, but a half-typed PIN or master password is cleared.
        const int64_t idle = now - last_activity;
        const bool open = vault_is_unlocked();
        const int64_t limit = usb && open ? app_auto_lock_us() : IDLE_SLEEP_MS * 1000LL;
        if (limit > 0 && idle >= limit && (!usb || open || last_activity > cleared)) {
            if (!usb || open) ESP_LOGI(TAG, "Idle: locking");
            lock_up();
            cleared = now;
            if (!usb) last_button = now;  // only here if sleep failed
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

// Sticky Vault - board support package for the Seeed Studio reTerminal Sticky.
//
// Owns everything that is "the board": the power latch, the shared SPI2 bus
// (e-paper + microSD) and its lock, both I2C buses, the e-paper panel handle,
// the PCF8563 clock, the fuel gauge, buttons, buzzer, and the safe sleep path
// that wipes secrets and the screen before power is cut.
//
// Call order in app_main():
//     bsp_power_latch();   // FIRST, before anything slow
//     bsp_init();
//     bsp_display_init();  // when the UI starts
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "driver/i2c_master.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

#include "bsp_pins.h"
#include "epaper_panel.h"

#ifdef __cplusplus
extern "C" {
#endif

// Panel size as mounted (landscape, the controller's native layout).
#define BSP_EPD_WIDTH  800
#define BSP_EPD_HEIGHT 480

#define BSP_SD_MOUNT_POINT "/sdcard"

// ---------------------------------------------------------------- power ----

// Latch battery power. Call as the very first line of app_main(): until
// GPIO45/46 are high the board only stays on while the button is held.
// Also releases pins that were held through deep sleep.
esp_err_t bsp_power_latch(void);

// Set up board GPIOs, the SPI2 bus and lock, both I2C buses, the clock chip,
// buttons and buzzer. The panel and touch stay off until asked for.
esp_err_t bsp_init(void);

typedef enum {
    BSP_WAKE_POWER_ON = 0,  // Cold start (battery in, reset pinhole, USB).
    BSP_WAKE_BUTTON,        // Woke from deep sleep by the AI button.
    BSP_WAKE_TIMER,         // Woke from deep sleep by a timer.
    BSP_WAKE_OTHER,
} bsp_wake_t;

bsp_wake_t bsp_wake_reason(void);

// A function that zeroes decrypted secrets (vault, TOTP keys, PIN buffers).
// Every hook runs before the screen wipe in bsp_secure_sleep() and
// bsp_power_off(). Up to 8 hooks.
typedef void (*bsp_wipe_hook_t)(void);
esp_err_t bsp_register_wipe_hook(bsp_wipe_hook_t hook);
// The same, but only before sleep, restart and power off, not when the Sticky locks
// and stays on.
esp_err_t bsp_register_sleep_hook(bsp_wipe_hook_t hook);

// Draws a non-secret screen (the lock screen) with a full refresh. Called
// after the wipe hooks in bsp_secure_sleep() / bsp_power_off(); without one,
// or if it fails, the screen is wiped to plain white.
typedef esp_err_t (*bsp_sleep_screen_t)(void);
void bsp_set_sleep_screen(bsp_sleep_screen_t draw);

// Run the wipe hooks now, without the sleep hooks: locked, but still on.
void bsp_run_wipe_hooks(void);

// The safe sleep sequence:
//   1. run every wipe hook (secrets zeroed in RAM),
//   2. full refresh to the lock screen (or plain white), then panel sleep,
//   3. unmount the SD card,
//   4. turn off the panel, touch, SD and microphone power rails,
//   5. wait for the buttons to be let go,
//   6. keep the power latch held and deep sleep; the AI button wakes it.
// Only returns if sleep could not start.
esp_err_t bsp_secure_sleep(void);

// Same wipe as bsp_secure_sleep(), then release the power latch (Seeed's
// power-off pulse). On USB power the board cannot turn off, so it restarts.
// Only returns on failure.
esp_err_t bsp_power_off(void);

// Restart the board (Tom, 2026-12-16: hold the AI button, like a phone).
// Runs every wipe hook, keeps the power latch held through the reset so
// the board stays on, and restarts. Draw a "Restarting" screen first: the
// panel keeps it until the new boot draws over it. Does not return.
void bsp_restart(void) __attribute__((noreturn));

bool bsp_external_power(void);  // USB power present.
bool bsp_charging(void);

// ------------------------------------------------------- shared SPI bus ----
// The e-paper and the microSD card share SPI2. ESP-IDF already keeps single
// SPI transactions apart, but a panel refresh or a file read is many
// transactions in a row, so every user of the bus holds this lock for the
// whole sequence. It is recursive: the same task may take it again.
esp_err_t bsp_spi_lock(TickType_t timeout);
void bsp_spi_unlock(void);

// ------------------------------------------------------------- I2C buses ---
i2c_master_bus_handle_t bsp_i2c_touch_bus(void);   // I2C0: GT911
i2c_master_bus_handle_t bsp_i2c_sensor_bus(void);  // I2C1: RTC, gauge, IMU, SHT40

// --------------------------------------------------------------- display ---

// Power the panel, detect SSD1677 / SSD2677, and set the waveform temperature
// from the SHT40. Takes the SPI lock itself.
esp_err_t bsp_display_init(void);
seeed_epaper_panel_handle_t bsp_display_panel(void);  // NULL before init
bool bsp_display_is_ssd2677(void);

// Full white refresh of the whole panel (clears ghosting and anything that
// was on screen). Takes the SPI lock itself. Used before every sleep.
esp_err_t bsp_display_wipe(void);

// ----------------------------------------------------------------- touch ---
// Power the GT911 on or off. The touch driver itself (components/drivers/
// gt911) does the reset and address select on INT/RST when the UI starts.
esp_err_t bsp_touch_power(bool on);

// ------------------------------------------------------------------- SD ----
bool bsp_sd_present(void);
esp_err_t bsp_sd_mount(void);    // Mounts FAT at BSP_SD_MOUNT_POINT.
esp_err_t bsp_sd_unmount(void);
bool bsp_sd_mounted(void);

// ------------------------------------------------------------- RTC clock ---
// The PCF8563 keeps UTC. "valid" is false when the chip lost power since it
// was last set (its VL flag) - TOTP must not trust that time.
esp_err_t bsp_rtc_get_utc(int64_t *epoch_s, bool *valid);
esp_err_t bsp_rtc_set_utc(int64_t epoch_s);

// Copy the RTC into the system clock (time(), gettimeofday()). Called by
// bsp_init(); call again after bsp_rtc_set_utc() if wanted.
esp_err_t bsp_rtc_to_system_time(void);

// --------------------------------------------------------------- sensors ---
typedef struct {
    uint8_t percent;     // State of charge, 0-100.
    uint16_t millivolts;
    int16_t milliamps;   // Positive = charging, negative = discharging.
} bsp_battery_t;

esp_err_t bsp_battery_read(bsp_battery_t *out);
esp_err_t bsp_temperature_read(float *celsius, float *humidity_pct);  // SHT40
// Acceleration in g (LSM6DS3TR-C). Seeed's calibration: z < 0 = face down.
esp_err_t bsp_imu_read(float *x_g, float *y_g, float *z_g);

// --------------------------------------------------------------- buttons ---
typedef enum {
    BSP_BUTTON_AI = 0,
    BSP_BUTTON_UP,
    BSP_BUTTON_DOWN,
    BSP_BUTTON_COUNT,
} bsp_button_t;

bool bsp_button_pressed(bsp_button_t button);  // Raw level, no debounce.

// ---------------------------------------------------------------- buzzer ---
// Start a tone and return at once; it stops by itself after duration_ms.
// frequency_hz 0 = stop now.
esp_err_t bsp_buzzer_tone(uint32_t frequency_hz, uint32_t duration_ms);

#ifdef __cplusplus
}
#endif

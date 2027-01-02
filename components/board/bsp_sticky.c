// Sticky Vault - board support package for the Seeed Studio reTerminal Sticky.
// Power, bus and panel sequences follow Seeed's official ESP-IDF examples
// (Seeed-Projects/OSHW-reTerminal-Sticky, MIT).
#include "bsp_sticky.h"

#include <string.h>
#include <sys/time.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/rtc_io.h"
#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"

static const char *TAG = "bsp";

#define I2C_SPEED_HZ        400000
#define I2C_TIMEOUT_MS      100
#define EPD_SPI_HZ          (10 * 1000 * 1000)
#define EPD_FRAME_BYTES     (BSP_EPD_WIDTH / 8 * BSP_EPD_HEIGHT)
#define SPI_LOCK_FOREVER    portMAX_DELAY
#define MAX_WIPE_HOOKS      16

#define BUZZER_TIMER        LEDC_TIMER_0
#define BUZZER_CHANNEL      LEDC_CHANNEL_0
#define BUZZER_MODE         LEDC_LOW_SPEED_MODE
#define BUZZER_RESOLUTION   LEDC_TIMER_10_BIT

#define GPIO(n) ((gpio_num_t)(n))

// Outputs that power peripherals. Off (low) before sleep or power off.
static const gpio_num_t k_rail_pins[] = {
    GPIO(BSP_PIN_TOUCH_RST), GPIO(BSP_PIN_TOUCH_EN), GPIO(BSP_PIN_MIC_EN),
    GPIO(BSP_PIN_SD_EN),     GPIO(BSP_PIN_EPD_EN),
};

// Outputs kept at their level through deep sleep (gpio_hold).
static const gpio_num_t k_held_pins[] = {
    GPIO(BSP_PIN_POWER_HOLD), GPIO(BSP_PIN_POWER_LOCK), GPIO(BSP_PIN_TOUCH_RST),
    GPIO(BSP_PIN_TOUCH_EN),   GPIO(BSP_PIN_MIC_EN),     GPIO(BSP_PIN_SD_EN),
    GPIO(BSP_PIN_EPD_EN),
};

static const gpio_num_t k_button_pins[BSP_BUTTON_COUNT] = {
    GPIO(BSP_PIN_BTN_AI), GPIO(BSP_PIN_BTN_UP), GPIO(BSP_PIN_BTN_DOWN),
};

static bool s_ready;
static SemaphoreHandle_t s_spi_lock;
static StaticSemaphore_t s_spi_lock_buf;
static i2c_master_bus_handle_t s_touch_bus;
static i2c_master_bus_handle_t s_sensor_bus;
static i2c_master_dev_handle_t s_rtc;
static i2c_master_dev_handle_t s_gauge;
static i2c_master_dev_handle_t s_sht40;
static i2c_master_dev_handle_t s_imu;
static spi_device_handle_t s_epd_spi;
static seeed_epaper_panel_handle_t s_panel;
static bool s_panel_ssd2677;
static sdmmc_card_t *s_card;
static esp_timer_handle_t s_buzzer_timer;
static bool s_buzzer_ready;
static bsp_wipe_hook_t s_wipe_hooks[MAX_WIPE_HOOKS];
static bool s_hook_sleep_only[MAX_WIPE_HOOKS];
static size_t s_wipe_hook_count;
static bsp_sleep_screen_t s_sleep_screen;

// ------------------------------------------------------------- helpers -----

static esp_err_t output(gpio_num_t pin, int level)
{
    // Set the level before switching to output so the pin never glitches.
    ESP_RETURN_ON_ERROR(gpio_set_level(pin, level), TAG, "preload gpio %d", pin);
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << pin,
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&cfg), TAG, "configure gpio %d", pin);
    return gpio_set_level(pin, level);
}

static esp_err_t input(uint64_t mask, bool pull_up)
{
    gpio_config_t cfg = {
        .pin_bit_mask = mask,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = pull_up ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
    };
    return gpio_config(&cfg);
}

static void release_holds(void)
{
    gpio_deep_sleep_hold_dis();
    for (size_t i = 0; i < sizeof(k_held_pins) / sizeof(k_held_pins[0]); i++) {
        gpio_hold_dis(k_held_pins[i]);
    }
}

static esp_err_t new_i2c_bus(i2c_port_num_t port, int sda, int scl,
                             i2c_master_bus_handle_t *bus)
{
    i2c_master_bus_config_t cfg = {
        .i2c_port = port,
        .sda_io_num = GPIO(sda),
        .scl_io_num = GPIO(scl),
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    return i2c_new_master_bus(&cfg, bus);
}

static esp_err_t add_i2c_device(i2c_master_bus_handle_t bus, uint16_t addr,
                                i2c_master_dev_handle_t *dev)
{
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = I2C_SPEED_HZ,
    };
    return i2c_master_bus_add_device(bus, &cfg, dev);
}

static esp_err_t read_regs(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *buf, size_t len)
{
    if (dev == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return i2c_master_transmit_receive(dev, &reg, 1, buf, len, I2C_TIMEOUT_MS);
}

static uint8_t bcd_to_bin(uint8_t v) { return (uint8_t)((v >> 4) * 10 + (v & 0x0F)); }
static uint8_t bin_to_bcd(uint8_t v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

// Days since 1970-01-01 for a proleptic Gregorian date (Howard Hinnant's
// days_from_civil). Avoids timegm(), which depends on the TZ setting.
static int64_t days_from_civil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

static void civil_from_days(int64_t z, int *y, unsigned *m, unsigned *d)
{
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = (unsigned)(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = (int)(yoe + era * 400) + (*m <= 2);
}

// --------------------------------------------------------------- power -----

esp_err_t bsp_power_latch(void)
{
    // Seeed's board_init drives both HOLD and LOCK high and keeps them high.
    ESP_RETURN_ON_ERROR(output(GPIO(BSP_PIN_POWER_HOLD), 1), TAG, "power hold");
    ESP_RETURN_ON_ERROR(output(GPIO(BSP_PIN_POWER_LOCK), 1), TAG, "power lock");
    // After deep sleep the rails were held; let go now that the latch is driven.
    release_holds();
    return ESP_OK;
}

static esp_err_t buzzer_init(void);
static esp_err_t sensors_init(void);

esp_err_t bsp_init(void)
{
    if (s_ready) {
        return ESP_OK;
    }
    s_spi_lock = xSemaphoreCreateRecursiveMutexStatic(&s_spi_lock_buf);

    // Inputs: buttons, SD detect, charge state (pulled up), USB power.
    ESP_RETURN_ON_ERROR(input((1ULL << BSP_PIN_BTN_AI) | (1ULL << BSP_PIN_BTN_UP) |
                              (1ULL << BSP_PIN_BTN_DOWN) | (1ULL << BSP_PIN_SD_DETECT) |
                              (1ULL << BSP_PIN_CHARGE_STATE),  // open drain
                              true), TAG, "pulled-up inputs");
    ESP_RETURN_ON_ERROR(input(1ULL << BSP_PIN_EXTERNAL_POWER, false), TAG, "USB power input");

    // Charger on, microphone off, touch off until the UI asks for it.
    ESP_RETURN_ON_ERROR(output(GPIO(BSP_PIN_BAT_CHG_EN), 0), TAG, "charger enable");
    ESP_RETURN_ON_ERROR(output(GPIO(BSP_PIN_MIC_EN), 0), TAG, "mic off");
    ESP_RETURN_ON_ERROR(output(GPIO(BSP_PIN_TOUCH_EN), 0), TAG, "touch off");
    ESP_RETURN_ON_ERROR(output(GPIO(BSP_PIN_TOUCH_RST), 0), TAG, "touch reset");

    // Deselect both SPI devices before the bus clocks. SD power on (idle,
    // deselected) as in Seeed's code: an unpowered card loads the shared lines.
    ESP_RETURN_ON_ERROR(output(GPIO(BSP_PIN_SD_CS), 1), TAG, "SD CS");
    ESP_RETURN_ON_ERROR(output(GPIO(BSP_PIN_SD_EN), 1), TAG, "SD power");
    ESP_RETURN_ON_ERROR(output(GPIO(BSP_PIN_EPD_CS), 1), TAG, "EPD CS");
    ESP_RETURN_ON_ERROR(output(GPIO(BSP_PIN_EPD_DC), 1), TAG, "EPD DC");
    ESP_RETURN_ON_ERROR(output(GPIO(BSP_PIN_EPD_RST), 1), TAG, "EPD reset");
    ESP_RETURN_ON_ERROR(output(GPIO(BSP_PIN_EPD_EN), 0), TAG, "EPD power");
    vTaskDelay(pdMS_TO_TICKS(100));  // Power latch and rails settle.

    esp_err_t err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    spi_bus_config_t bus = {
        .mosi_io_num = BSP_PIN_SPI_MOSI,
        .miso_io_num = BSP_PIN_SPI_MISO,
        .sclk_io_num = BSP_PIN_SPI_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .data4_io_num = -1,
        .data5_io_num = -1,
        .data6_io_num = -1,
        .data7_io_num = -1,
        .max_transfer_sz = EPD_FRAME_BYTES,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "SPI2 bus");

    ESP_RETURN_ON_ERROR(new_i2c_bus(I2C_NUM_0, BSP_PIN_TOUCH_SDA, BSP_PIN_TOUCH_SCL, &s_touch_bus),
                        TAG, "touch I2C bus");
    ESP_RETURN_ON_ERROR(new_i2c_bus(I2C_NUM_1, BSP_PIN_SENSOR_SDA, BSP_PIN_SENSOR_SCL, &s_sensor_bus),
                        TAG, "sensor I2C bus");

    err = sensors_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "sensor setup incomplete: %s", esp_err_to_name(err));
    }
    if (bsp_rtc_to_system_time() != ESP_OK) {
        ESP_LOGW(TAG, "RTC time not valid yet; needs a time sync");
    }
    err = buzzer_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "buzzer unavailable: %s", esp_err_to_name(err));
    }
    s_ready = true;
    return ESP_OK;
}

bsp_wake_t bsp_wake_reason(void)
{
    switch (esp_sleep_get_wakeup_cause()) {
    case ESP_SLEEP_WAKEUP_UNDEFINED:
        return BSP_WAKE_POWER_ON;
    case ESP_SLEEP_WAKEUP_EXT0:
    case ESP_SLEEP_WAKEUP_EXT1:
        return BSP_WAKE_BUTTON;
    case ESP_SLEEP_WAKEUP_TIMER:
        return BSP_WAKE_TIMER;
    default:
        return BSP_WAKE_OTHER;
    }
}

bool bsp_external_power(void) { return gpio_get_level(GPIO(BSP_PIN_EXTERNAL_POWER)) != 0; }

bool bsp_charging(void)
{
    // BQ25616 STAT is open drain: low while charging.
    return bsp_external_power() && gpio_get_level(GPIO(BSP_PIN_CHARGE_STATE)) == 0;
}

static esp_err_t add_hook(bsp_wipe_hook_t hook, bool sleep_only)
{
    ESP_RETURN_ON_FALSE(hook != NULL, ESP_ERR_INVALID_ARG, TAG, "null hook");
    ESP_RETURN_ON_FALSE(s_wipe_hook_count < MAX_WIPE_HOOKS, ESP_ERR_NO_MEM, TAG, "too many hooks");
    s_hook_sleep_only[s_wipe_hook_count] = sleep_only;
    s_wipe_hooks[s_wipe_hook_count++] = hook;
    return ESP_OK;
}

esp_err_t bsp_register_wipe_hook(bsp_wipe_hook_t hook) { return add_hook(hook, false); }

esp_err_t bsp_register_sleep_hook(bsp_wipe_hook_t hook) { return add_hook(hook, true); }

void bsp_set_sleep_screen(bsp_sleep_screen_t draw) { s_sleep_screen = draw; }

static void run_hooks(bool sleeping)
{
    for (size_t i = 0; i < s_wipe_hook_count; i++) {
        if (sleeping || !s_hook_sleep_only[i]) s_wipe_hooks[i]();
    }
}

void bsp_run_wipe_hooks(void) { run_hooks(false); }

static bool buttons_released(void)
{
    for (int i = 0; i < BSP_BUTTON_COUNT; i++) {
        if (gpio_get_level(k_button_pins[i]) == 0) {
            return false;
        }
    }
    return true;
}

static void wait_for_button_release(void)
{
    // A button still held at sleep would wake the board at once (or, for
    // power off, keep it on). Wait until all are up for 60 ms, at most 10 s.
    const int64_t give_up = esp_timer_get_time() + 10 * 1000 * 1000;
    int64_t up_since = -1;
    while (esp_timer_get_time() < give_up) {
        if (!buttons_released()) {
            up_since = -1;
        } else if (up_since < 0) {
            up_since = esp_timer_get_time();
        } else if (esp_timer_get_time() - up_since >= 60 * 1000) {
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

// Steps 1-4 of the safe sleep sequence; shared with power off.
static void imu_power_down(void);

static void wipe_and_power_down_peripherals(void)
{
    run_hooks(true);
    imu_power_down();
    if (s_panel != NULL) {
        esp_err_t err = s_sleep_screen != NULL ? s_sleep_screen() : ESP_ERR_NOT_FOUND;
        if (err != ESP_OK) {
            err = bsp_display_wipe();
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "screen wipe failed: %s", esp_err_to_name(err));
        }
        if (bsp_spi_lock(pdMS_TO_TICKS(5000)) == ESP_OK) {
            seeed_epaper_panel_sleep(s_panel);
            bsp_spi_unlock();
        }
    }
    bsp_buzzer_tone(0, 0);
    // The card shares SPI2 with the panel: unmount it under the lock.
    if (bsp_spi_lock(pdMS_TO_TICKS(5000)) == ESP_OK) {
        bsp_sd_unmount();
        bsp_spi_unlock();
    }
    for (size_t i = 0; i < sizeof(k_rail_pins) / sizeof(k_rail_pins[0]); i++) {
        gpio_set_level(k_rail_pins[i], 0);
        gpio_set_direction(k_rail_pins[i], GPIO_MODE_OUTPUT);
    }
}

esp_err_t bsp_secure_sleep(void)
{
    wipe_and_power_down_peripherals();
    wait_for_button_release();

    // Only the AI button wakes the board. Touch is powered off, so GT911 INT
    // cannot wake it, and Up/Down in a pocket shouldn't.
    const gpio_num_t ai = GPIO(BSP_PIN_BTN_AI);
    ESP_RETURN_ON_ERROR(rtc_gpio_pullup_en(ai), TAG, "wake pull-up");
    ESP_RETURN_ON_ERROR(rtc_gpio_pulldown_dis(ai), TAG, "wake pull-down");
    ESP_RETURN_ON_ERROR(esp_sleep_enable_ext1_wakeup_io(1ULL << BSP_PIN_BTN_AI,
                                                        ESP_EXT1_WAKEUP_ANY_LOW),
                        TAG, "wake source");

    // Keep the power latch high and the rails off while asleep.
    for (size_t i = 0; i < sizeof(k_held_pins) / sizeof(k_held_pins[0]); i++) {
        gpio_hold_en(k_held_pins[i]);
    }
    gpio_deep_sleep_hold_en();
    ESP_LOGI(TAG, "deep sleep");
    esp_err_t err = esp_deep_sleep_try_to_start();

    // Only reached if sleep was refused. The panel, touch and card are
    // already powered down, so carrying on would leave a dead screen:
    // start over at the lock screen instead (the latch is held).
    ESP_LOGE(TAG, "deep sleep refused (%s): restarting", esp_err_to_name(err));
    esp_restart();
    return err;
}

void bsp_restart(void)
{
    run_hooks(true);
    bsp_buzzer_tone(0, 0);
    if (bsp_spi_lock(pdMS_TO_TICKS(5000)) == ESP_OK) {
        bsp_sd_unmount();
        bsp_spi_unlock();
    }
    // A software reset sets most pins back to inputs: hold the latch high
    // through it (bsp_power_latch() releases the holds on the next boot).
    gpio_hold_en(GPIO(BSP_PIN_POWER_HOLD));
    gpio_hold_en(GPIO(BSP_PIN_POWER_LOCK));
    ESP_LOGI(TAG, "restart");
    esp_restart();
}

esp_err_t bsp_power_off(void)
{
    wipe_and_power_down_peripherals();
    wait_for_button_release();

    // Seeed's power-off sequence: HOLD low, then a short low-high-low pulse on LOCK.
    const gpio_num_t hold = GPIO(BSP_PIN_POWER_HOLD);
    const gpio_num_t lock = GPIO(BSP_PIN_POWER_LOCK);
    gpio_hold_dis(hold);
    gpio_hold_dis(lock);
    gpio_set_level(hold, 0);
    gpio_set_level(lock, 0);
    esp_rom_delay_us(10);
    gpio_set_level(lock, 1);
    esp_rom_delay_us(10);
    gpio_set_level(lock, 0);
    vTaskDelay(pdMS_TO_TICKS(250));

    // Still running: USB power keeps the board on. Start over at the lock screen.
    if (bsp_external_power()) {
        ESP_LOGI(TAG, "USB power present; restarting instead of powering off");
        esp_restart();
    }
    gpio_set_level(hold, 1);
    gpio_set_level(lock, 1);
    ESP_LOGE(TAG, "power did not turn off");
    return ESP_ERR_TIMEOUT;
}

// ------------------------------------------------------------ SPI lock -----

esp_err_t bsp_spi_lock(TickType_t timeout)
{
    if (s_spi_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return xSemaphoreTakeRecursive(s_spi_lock, timeout) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

void bsp_spi_unlock(void)
{
    if (s_spi_lock != NULL) {
        xSemaphoreGiveRecursive(s_spi_lock);
    }
}

i2c_master_bus_handle_t bsp_i2c_touch_bus(void) { return s_touch_bus; }
i2c_master_bus_handle_t bsp_i2c_sensor_bus(void) { return s_sensor_bus; }

// ------------------------------------------------------------- display -----

static esp_err_t display_create(void)
{
    ESP_RETURN_ON_ERROR(gpio_set_level(GPIO(BSP_PIN_EPD_EN), 1), TAG, "panel power");
    vTaskDelay(pdMS_TO_TICKS(100));

    spi_device_interface_config_t dev = {
        .clock_speed_hz = EPD_SPI_HZ,
        .mode = 0,
        .spics_io_num = BSP_PIN_EPD_CS,
        // The controller ID and temperature are read back over MOSI.
        .flags = SPI_DEVICE_HALFDUPLEX | SPI_DEVICE_3WIRE,
        .queue_size = 4,
    };
    ESP_RETURN_ON_ERROR(spi_bus_add_device(SPI2_HOST, &dev, &s_epd_spi), TAG, "panel SPI device");

    seeed_epaper_panel_config_t cfg = {
        .spi_handle = s_epd_spi,
        .pin_cs = GPIO(BSP_PIN_EPD_CS),
        .pin_dc = GPIO(BSP_PIN_EPD_DC),
        .pin_rst = GPIO(BSP_PIN_EPD_RST),
        .pin_busy = GPIO(BSP_PIN_EPD_BUSY),
        .pin_enable = GPIO_NUM_NC,  // EPD_EN is ours (it is a sleep rail).
        .busy_timeout_ms = 30000,
        .reset_low_ms = 20,
        .reset_high_ms = 10,
        .busy_level = 0,
        .busy_level_valid = true,
        .enable_level = 1,
        .enable_level_valid = true,
        .manual_cs = false,
        .mirror_x = true,  // Same framebuffer orientation as Seeed's examples.
    };
    // Asking for SSD1677 probes the controller: SSD2677 is picked automatically.
    ESP_RETURN_ON_ERROR(seeed_epaper_new_panel(SEEED_EPAPER_PANEL_SSD1677, &cfg, &s_panel),
                        TAG, "panel detect");
    seeed_epaper_panel_model_t model = SEEED_EPAPER_PANEL_SSD1677;
    seeed_epaper_panel_get_model(s_panel, &model);
    s_panel_ssd2677 = model == SEEED_EPAPER_PANEL_SSD2677;
    ESP_LOGI(TAG, "e-paper controller: %s", s_panel_ssd2677 ? "SSD2677" : "SSD1677");

    float celsius = 0;
    if (bsp_temperature_read(&celsius, NULL) == ESP_OK) {
        seeed_epaper_panel_set_external_temperature(s_panel, celsius);
    }
    return ESP_OK;
}

esp_err_t bsp_display_init(void)
{
    if (s_panel != NULL) {
        return ESP_OK;
    }
    ESP_RETURN_ON_FALSE(s_ready, ESP_ERR_INVALID_STATE, TAG, "bsp_init first");
    ESP_RETURN_ON_ERROR(bsp_spi_lock(SPI_LOCK_FOREVER), TAG, "SPI lock");
    esp_err_t err = display_create();
    bsp_spi_unlock();
    return err;
}

seeed_epaper_panel_handle_t bsp_display_panel(void) { return s_panel; }
bool bsp_display_is_ssd2677(void) { return s_panel_ssd2677; }

esp_err_t bsp_display_wipe(void)
{
    ESP_RETURN_ON_FALSE(s_panel != NULL, ESP_ERR_INVALID_STATE, TAG, "display not started");
    ESP_RETURN_ON_ERROR(bsp_spi_lock(pdMS_TO_TICKS(10000)), TAG, "SPI lock");
    esp_err_t err = seeed_epaper_panel_clear(s_panel, true, SEEED_EPAPER_REFRESH_FULL);
    bsp_spi_unlock();
    return err;
}

// --------------------------------------------------------------- touch -----

esp_err_t bsp_touch_power(bool on)
{
    ESP_RETURN_ON_ERROR(gpio_set_level(GPIO(BSP_PIN_TOUCH_EN), on ? 1 : 0), TAG, "touch power");
    if (on) {
        vTaskDelay(pdMS_TO_TICKS(20));
    } else {
        gpio_set_level(GPIO(BSP_PIN_TOUCH_RST), 0);
    }
    return ESP_OK;
}

// ------------------------------------------------------------------ SD -----

bool bsp_sd_present(void) { return gpio_get_level(GPIO(BSP_PIN_SD_DETECT)) == 0; }
bool bsp_sd_mounted(void) { return s_card != NULL; }

esp_err_t bsp_sd_mount(void)
{
    if (s_card != NULL) {
        return ESP_OK;
    }
    ESP_RETURN_ON_FALSE(s_ready, ESP_ERR_INVALID_STATE, TAG, "bsp_init first");
    if (!bsp_sd_present()) {
        return ESP_ERR_NOT_FOUND;
    }
    gpio_set_level(GPIO(BSP_PIN_SD_EN), 1);

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI2_HOST;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.gpio_cs = GPIO(BSP_PIN_SD_CS);
    slot.host_id = SPI2_HOST;
    esp_vfs_fat_sdmmc_mount_config_t mount = {
        .format_if_mount_failed = false,  // Never erase someone's card.
        .max_files = 4,
        .allocation_unit_size = 16 * 1024,
    };
    ESP_RETURN_ON_ERROR(bsp_spi_lock(SPI_LOCK_FOREVER), TAG, "SPI lock");
    if (s_card != NULL) {  // Another task mounted it while we waited.
        bsp_spi_unlock();
        return ESP_OK;
    }
    esp_err_t err = esp_vfs_fat_sdspi_mount(BSP_SD_MOUNT_POINT, &host, &slot, &mount, &s_card);
    bsp_spi_unlock();
    if (err != ESP_OK) {
        s_card = NULL;
        ESP_LOGW(TAG, "SD mount failed: %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t bsp_sd_unmount(void)
{
    if (s_card == NULL) {
        return ESP_OK;
    }
    ESP_RETURN_ON_ERROR(bsp_spi_lock(SPI_LOCK_FOREVER), TAG, "SPI lock");
    esp_err_t err = esp_vfs_fat_sdcard_unmount(BSP_SD_MOUNT_POINT, s_card);
    bsp_spi_unlock();
    s_card = NULL;
    return err;
}

// ----------------------------------------------------------------- RTC -----
// PCF8563 registers 0x02..0x08: seconds (bit 7 = VL, clock integrity lost),
// minutes, hours, day, weekday, month (bit 7 = century: set = 19xx, as in
// Seeed's driver), year.

#define PCF8563_REG_CONTROL1 0x00
#define PCF8563_REG_SECONDS  0x02
#define PCF8563_REG_CLKOUT   0x0D

esp_err_t bsp_rtc_get_utc(int64_t *epoch_s, bool *valid)
{
    ESP_RETURN_ON_FALSE(epoch_s != NULL, ESP_ERR_INVALID_ARG, TAG, "null epoch");
    uint8_t r[7];
    ESP_RETURN_ON_ERROR(read_regs(s_rtc, PCF8563_REG_SECONDS, r, sizeof(r)), TAG, "RTC read");
    const bool integrity_lost = (r[0] & 0x80) != 0;
    const int sec = bcd_to_bin(r[0] & 0x7F);
    const int min = bcd_to_bin(r[1] & 0x7F);
    const int hour = bcd_to_bin(r[2] & 0x3F);
    const unsigned day = bcd_to_bin(r[3] & 0x3F);
    const unsigned month = bcd_to_bin(r[5] & 0x1F);
    const int year = bcd_to_bin(r[6]) + ((r[5] & 0x80) ? 1900 : 2000);
    const bool sane = sec < 60 && min < 60 && hour < 24 && day >= 1 && day <= 31 &&
                      month >= 1 && month <= 12;
    if (!sane) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    *epoch_s = days_from_civil(year, month, day) * 86400 + hour * 3600 + min * 60 + sec;
    if (valid != NULL) {
        // Before 2025 means the clock was never set (TOTP would be wrong).
        *valid = !integrity_lost && year >= 2025;
    }
    return ESP_OK;
}

esp_err_t bsp_rtc_set_utc(int64_t epoch_s)
{
    ESP_RETURN_ON_FALSE(s_rtc != NULL, ESP_ERR_INVALID_STATE, TAG, "RTC not found");
    ESP_RETURN_ON_FALSE(epoch_s >= 946684800 && epoch_s < 4102444800LL, ESP_ERR_INVALID_ARG,
                        TAG, "time outside 2000-2099");
    const int64_t days = epoch_s / 86400;
    const int64_t secs = epoch_s % 86400;
    int year;
    unsigned month, day;
    civil_from_days(days, &year, &month, &day);
    const uint8_t weekday = (uint8_t)((days + 4) % 7);  // 1970-01-01 was a Thursday (4).
    const uint8_t w[8] = {
        PCF8563_REG_SECONDS,
        bin_to_bcd((uint8_t)(secs % 60)),  // VL cleared.
        bin_to_bcd((uint8_t)(secs / 60 % 60)),
        bin_to_bcd((uint8_t)(secs / 3600)),
        bin_to_bcd((uint8_t)day),
        weekday,
        bin_to_bcd((uint8_t)month),  // Century bit clear = 20xx.
        bin_to_bcd((uint8_t)(year - 2000)),
    };
    return i2c_master_transmit(s_rtc, w, sizeof(w), I2C_TIMEOUT_MS);
}

esp_err_t bsp_rtc_to_system_time(void)
{
    int64_t now = 0;
    bool valid = false;
    ESP_RETURN_ON_ERROR(bsp_rtc_get_utc(&now, &valid), TAG, "RTC read");
    if (!valid) {
        return ESP_ERR_INVALID_STATE;
    }
    const struct timeval tv = {.tv_sec = (time_t)now, .tv_usec = 0};
    return settimeofday(&tv, NULL) == 0 ? ESP_OK : ESP_FAIL;
}

// ------------------------------------------------------------- sensors -----

static esp_err_t sensors_init(void)
{
    esp_err_t first_err = ESP_OK;
    const struct {
        uint16_t addr;
        i2c_master_dev_handle_t *dev;
        const char *name;
    } devices[] = {
        {BSP_I2C_ADDR_RTC, &s_rtc, "PCF8563"},
        {BSP_I2C_ADDR_FUEL_GAUGE, &s_gauge, "BQ27220"},
        {BSP_I2C_ADDR_SHT40, &s_sht40, "SHT40"},
        {BSP_I2C_ADDR_IMU, &s_imu, "LSM6DS3TR-C"},
    };
    for (size_t i = 0; i < sizeof(devices) / sizeof(devices[0]); i++) {
        esp_err_t err = i2c_master_probe(s_sensor_bus, devices[i].addr, I2C_TIMEOUT_MS);
        if (err == ESP_OK) {
            err = add_i2c_device(s_sensor_bus, devices[i].addr, devices[i].dev);
        }
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "%s not found (0x%02x)", devices[i].name, devices[i].addr);
            *devices[i].dev = NULL;
            if (first_err == ESP_OK) {
                first_err = err;
            }
        }
    }
    if (s_rtc != NULL) {
        // Clock running (STOP bit clear), CLKOUT off to save battery.
        const uint8_t ctrl[2] = {PCF8563_REG_CONTROL1, 0x00};
        const uint8_t clkout[2] = {PCF8563_REG_CLKOUT, 0x00};
        i2c_master_transmit(s_rtc, ctrl, sizeof(ctrl), I2C_TIMEOUT_MS);
        i2c_master_transmit(s_rtc, clkout, sizeof(clkout), I2C_TIMEOUT_MS);
    }
    if (s_imu != NULL) {
        // As Seeed's dashboard: accelerometer 104 Hz, +-2 g; BDU + address
        // auto-increment. Polled (its interrupt pin is shared with the gauge).
        uint8_t who = 0;
        if (read_regs(s_imu, 0x0F, &who, 1) != ESP_OK || who != 0x6A) {
            ESP_LOGW(TAG, "IMU WHO_AM_I 0x%02x", who);
            s_imu = NULL;
        } else {
            const uint8_t ctrl1[2] = {0x10, 0x40}, ctrl3[2] = {0x12, 0x44};
            i2c_master_transmit(s_imu, ctrl3, sizeof ctrl3, I2C_TIMEOUT_MS);
            i2c_master_transmit(s_imu, ctrl1, sizeof ctrl1, I2C_TIMEOUT_MS);
        }
    }
    return first_err;
}

esp_err_t bsp_imu_read(float *x_g, float *y_g, float *z_g)
{
    uint8_t d[6];
    ESP_RETURN_ON_ERROR(read_regs(s_imu, 0x28, d, sizeof d), TAG, "IMU read");
    *x_g = (int16_t)(d[0] | (d[1] << 8)) * 0.000061f;
    *y_g = (int16_t)(d[2] | (d[3] << 8)) * 0.000061f;
    *z_g = (int16_t)(d[4] | (d[5] << 8)) * 0.000061f;
    return ESP_OK;
}

static void imu_power_down(void)
{
    if (s_imu != NULL) {
        const uint8_t off[2] = {0x10, 0x00};
        i2c_master_transmit(s_imu, off, sizeof off, I2C_TIMEOUT_MS);
    }
}

static esp_err_t gauge_read16(uint8_t cmd, uint16_t *out)
{
    uint8_t b[2];
    ESP_RETURN_ON_ERROR(read_regs(s_gauge, cmd, b, sizeof(b)), TAG, "gauge read");
    *out = (uint16_t)(b[0] | (b[1] << 8));
    return ESP_OK;
}

esp_err_t bsp_battery_read(bsp_battery_t *out)
{
    ESP_RETURN_ON_FALSE(out != NULL, ESP_ERR_INVALID_ARG, TAG, "null out");
    uint16_t soc, mv, ma;
    // BQ27220 standard commands: StateOfCharge 0x2C, Voltage 0x08, Current 0x0C.
    ESP_RETURN_ON_ERROR(gauge_read16(0x2C, &soc), TAG, "state of charge");
    ESP_RETURN_ON_ERROR(gauge_read16(0x08, &mv), TAG, "voltage");
    ESP_RETURN_ON_ERROR(gauge_read16(0x0C, &ma), TAG, "current");
    out->percent = soc > 100 ? 100 : (uint8_t)soc;
    out->millivolts = mv;
    out->milliamps = (int16_t)ma;
    return ESP_OK;
}

static uint8_t sht40_crc8(const uint8_t *data, size_t len)
{
    uint8_t crc = 0xFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

esp_err_t bsp_temperature_read(float *celsius, float *humidity_pct)
{
    ESP_RETURN_ON_FALSE(s_sht40 != NULL, ESP_ERR_INVALID_STATE, TAG, "SHT40 not found");
    const uint8_t measure = 0xFD;  // High precision, no heater.
    ESP_RETURN_ON_ERROR(i2c_master_transmit(s_sht40, &measure, 1, I2C_TIMEOUT_MS), TAG, "SHT40 start");
    vTaskDelay(pdMS_TO_TICKS(10));
    uint8_t d[6];
    ESP_RETURN_ON_ERROR(i2c_master_receive(s_sht40, d, sizeof(d), I2C_TIMEOUT_MS), TAG, "SHT40 read");
    if (sht40_crc8(d, 2) != d[2] || sht40_crc8(d + 3, 2) != d[5]) {
        return ESP_ERR_INVALID_CRC;
    }
    const float t_raw = (float)((d[0] << 8) | d[1]);
    const float h_raw = (float)((d[3] << 8) | d[4]);
    if (celsius != NULL) {
        *celsius = -45.0f + 175.0f * t_raw / 65535.0f;
    }
    if (humidity_pct != NULL) {
        float h = -6.0f + 125.0f * h_raw / 65535.0f;
        *humidity_pct = h < 0 ? 0 : (h > 100 ? 100 : h);
    }
    return ESP_OK;
}

// ------------------------------------------------------------- buttons -----

bool bsp_button_pressed(bsp_button_t button)
{
    if (button >= BSP_BUTTON_COUNT) {
        return false;
    }
    return gpio_get_level(k_button_pins[button]) == 0;
}

// -------------------------------------------------------------- buzzer -----

static void buzzer_stop(void *arg)
{
    (void)arg;
    ledc_set_duty(BUZZER_MODE, BUZZER_CHANNEL, 0);
    ledc_update_duty(BUZZER_MODE, BUZZER_CHANNEL);
}

static esp_err_t buzzer_init(void)
{
    ledc_timer_config_t timer = {
        .speed_mode = BUZZER_MODE,
        .duty_resolution = BUZZER_RESOLUTION,
        .timer_num = BUZZER_TIMER,
        .freq_hz = 2000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "buzzer timer");
    ledc_channel_config_t channel = {
        .gpio_num = BSP_PIN_BUZZER,
        .speed_mode = BUZZER_MODE,
        .channel = BUZZER_CHANNEL,
        .timer_sel = BUZZER_TIMER,
        .duty = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&channel), TAG, "buzzer channel");
    const esp_timer_create_args_t args = {.callback = buzzer_stop, .name = "buzzer"};
    ESP_RETURN_ON_ERROR(esp_timer_create(&args, &s_buzzer_timer), TAG, "buzzer stop timer");
    s_buzzer_ready = true;
    return ESP_OK;
}

esp_err_t bsp_buzzer_tone(uint32_t frequency_hz, uint32_t duration_ms)
{
    if (!s_buzzer_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_timer_stop(s_buzzer_timer);
    if (frequency_hz == 0 || duration_ms == 0) {
        buzzer_stop(NULL);
        return ESP_OK;
    }
    ESP_RETURN_ON_ERROR(ledc_set_freq(BUZZER_MODE, BUZZER_TIMER, frequency_hz), TAG, "tone");
    ESP_RETURN_ON_ERROR(ledc_set_duty(BUZZER_MODE, BUZZER_CHANNEL, 1 << (BUZZER_RESOLUTION - 1)),
                        TAG, "duty");
    ESP_RETURN_ON_ERROR(ledc_update_duty(BUZZER_MODE, BUZZER_CHANNEL), TAG, "duty");
    return esp_timer_start_once(s_buzzer_timer, (uint64_t)duration_ms * 1000);
}

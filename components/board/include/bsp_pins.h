// Sticky Vault - reTerminal Sticky pin map.
//
// Taken from Seeed's official ESP-IDF examples
// (Seeed-Projects/OSHW-reTerminal-Sticky, examples/esp-idf/*/main/pin_config.h)
// and checked against the board schematic. Where other notes disagree, this
// file follows Seeed's official code.
#pragma once

// --- Power ---
#define BSP_PIN_POWER_HOLD      45  // Battery power latch. High = stay on.
#define BSP_PIN_POWER_LOCK      46  // Second latch line. Held high with HOLD; a
                                    // low-high-low pulse with HOLD low = power off.
#define BSP_PIN_EXTERNAL_POWER   9  // High while USB power is present.
#define BSP_PIN_BAT_CHG_EN      39  // Charger enable, active low.
#define BSP_PIN_CHARGE_STATE    40  // Charger status input.

// --- Buttons (active low, internal pull-up) ---
#define BSP_PIN_BTN_AI           4  // AI / power / OK. Wakes from deep sleep.
#define BSP_PIN_BTN_UP           5
#define BSP_PIN_BTN_DOWN         6

// --- Buzzer (LEDC PWM) ---
#define BSP_PIN_BUZZER          48

// --- Shared SPI2 bus: e-paper + microSD ---
#define BSP_PIN_SPI_SCK         13
#define BSP_PIN_SPI_MOSI        14
#define BSP_PIN_SPI_MISO        12

// --- E-paper 800x480, SSD1677 or SSD2677 (detected at start) ---
#define BSP_PIN_EPD_CS          15
#define BSP_PIN_EPD_DC          16
#define BSP_PIN_EPD_RST         17
#define BSP_PIN_EPD_BUSY        18  // Low while the panel is busy.
#define BSP_PIN_EPD_EN          47  // Panel power, high = on.

// --- microSD (on SPI2 with the e-paper) ---
#define BSP_PIN_SD_CS            8
#define BSP_PIN_SD_EN           10  // Card power, high = on.
#define BSP_PIN_SD_DETECT       11  // Low = card inserted.

// --- I2C0: GT911 capacitive touch ---
#define BSP_PIN_TOUCH_SCL        2
#define BSP_PIN_TOUCH_SDA        3
#define BSP_PIN_TOUCH_INT       21
#define BSP_PIN_TOUCH_RST       41
#define BSP_PIN_TOUCH_EN        42  // Touch power, high = on.

// --- I2C1: sensors (SHT40 0x44, LSM6DS3TR-C 0x6A, PCF8563 0x51, BQ27220 0x55) ---
#define BSP_PIN_SENSOR_SCL       0
#define BSP_PIN_SENSOR_SDA       1
// GPIO7 is ONE net shared by the IMU interrupt and the fuel gauge interrupt.
// Seeed's own code polls the IMU instead of using it.
#define BSP_PIN_SHARED_INT       7

// --- PDM microphone (unused by Sticky Vault, kept powered off) ---
#define BSP_PIN_MIC_CLK         19
#define BSP_PIN_MIC_DATA        20
#define BSP_PIN_MIC_EN          38

// --- USB-C: CH343 USB-UART bridge on UART0 (no native USB, so no USB HID) ---
#define BSP_PIN_UART_TX         43
#define BSP_PIN_UART_RX         44

// --- I2C addresses ---
#define BSP_I2C_ADDR_SHT40      0x44
#define BSP_I2C_ADDR_IMU        0x6A
#define BSP_I2C_ADDR_RTC        0x51
#define BSP_I2C_ADDR_FUEL_GAUGE 0x55

// Sticky Vault - USB serial commands (115200 baud over the USB-C port).
//
//   time <unix seconds>   set the clock (UTC); answers "time ok <seconds>"
//
// The web flasher page's "Set the clock" button sends this. Only fixed
// commands are understood, and nothing secret is ever printed.
#include "console.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "bsp_sticky.h"
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "console";

#define CMD_MAX 64
#define EARLIEST 1735689600LL  /* 2025-01-01 */
#define LATEST   4102444799LL  /* 2099-12-31 */

static void handle_line(char *line)
{
    if (strncmp(line, "time ", 5) == 0) {
        char *end = NULL;
        const long long t = strtoll(line + 5, &end, 10);
        if (end == line + 5 || t < EARLIEST || t > LATEST) {
            printf("time bad\n");
            return;
        }
        const struct timeval tv = {.tv_sec = (time_t)t, .tv_usec = 0};
        settimeofday(&tv, NULL);
        const esp_err_t err = bsp_rtc_set_utc(t);
        printf(err == ESP_OK ? "time ok %lld\n" : "time failed %lld\n", t);
        ESP_LOGI(TAG, "clock set over USB");
    }
}

static void console_task(void *arg)
{
    (void)arg;
    char line[CMD_MAX];
    size_t len = 0;
    while (true) {
        uint8_t c;
        if (uart_read_bytes(UART_NUM_0, &c, 1, portMAX_DELAY) != 1) {
            continue;
        }
        if (c == '\n' || c == '\r') {
            line[len] = 0;
            if (len > 0) {
                handle_line(line);
            }
            len = 0;
        } else if (len < CMD_MAX - 1) {
            line[len++] = (char)c;
        } else {
            len = 0;  // too long: not a command we know
        }
    }
}

void console_start(void)
{
    if (uart_driver_install(UART_NUM_0, 512, 0, 0, NULL, 0) != ESP_OK) {
        ESP_LOGW(TAG, "no serial commands");
        return;
    }
    uart_vfs_dev_use_driver(UART_NUM_0);
    xTaskCreate(console_task, "console", 3072, NULL, 2, NULL);
}

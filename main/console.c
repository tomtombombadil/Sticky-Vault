// Sticky Vault - USB serial commands (115200 baud over the USB-C port).
//
//   time <unix seconds>   set the clock (UTC); answers "time ok <seconds>"
//   logdump               print the log kept on the Sticky (log_ring.h)
//   ls, put, data, end, cancel, rm, get   the vault folder's file manager
//                                         (files.h)
//
// The web flasher page sends these. Only fixed commands are understood,
// and nothing secret is ever printed. While the Sticky is locked only `time`
// works, plus sending the first vault (usb_lock.h, files.h).
#include "console.h"
#include "files.h"
#include "ble_keyboard.h"
#include "log_ring.h"
#include "owner.h"
#include "usb_lock.h"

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

#define CMD_MAX 4200  // A file chunk: "data " + 4096 base64 characters.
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
        fflush(stdout);
        ESP_LOGI(TAG, "clock set over USB");
        return;
    }
    // The phone app's test (docs/SPEC.md): the numbers so far, and starting over.
    if (strncmp(line, "apptest", 7) == 0 && usb_access_open()) {
        if (strcmp(line, "apptest reset") == 0) ble_app_test_reset();
        ble_app_test_report();
        return;
    }
    if (strcmp(line, "logdump") == 0) {
        if (!usb_access_open()) {
            printf("logdump fail " USB_LOCKED_TEXT "\n");
            fflush(stdout);
            return;
        }
        log_ring_dump();
        return;
    }
    if (strncmp(line, "owner", 5) == 0 && !usb_access_open()) {
        printf("owner fail " USB_LOCKED_TEXT "\n");
        fflush(stdout);
        return;
    }
    if (owner_handle(line)) return;
    files_handle(line);
}

static void console_task(void *arg)
{
    (void)arg;
    static char line[CMD_MAX];
    size_t len = 0;
    bool overflow = false;
    uint8_t in[256];
    while (true) {
        const int got = uart_read_bytes(UART_NUM_0, in, sizeof in, pdMS_TO_TICKS(1000));
        if (got <= 0) {
            files_tick();
            continue;
        }
        for (int i = 0; i < got; i++) {
            const char c = (char)in[i];
            if (c == '\n' || c == '\r') {
                line[len] = 0;
                if (len > 0 && !overflow) {
                    handle_line(line);
                }
                len = 0;
                overflow = false;
            } else if (len < CMD_MAX - 1) {
                line[len++] = c;
            } else {
                overflow = true;  // too long: not a command we know
            }
        }
    }
}

void console_start(void)
{
    if (uart_driver_install(UART_NUM_0, 8192, 0, 0, NULL, 0) != ESP_OK) {
        ESP_LOGW(TAG, "no serial commands");
        return;
    }
    uart_vfs_dev_use_driver(UART_NUM_0);
    xTaskCreate(console_task, "console", 8192, NULL, 2, NULL);
}

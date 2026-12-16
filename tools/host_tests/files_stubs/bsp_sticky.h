// Host-test stand-in for the board (tools/host_tests/test_files.c).
#pragma once
#include <stdbool.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#define BSP_SD_MOUNT_POINT "/tmp/sv-files-test"
esp_err_t bsp_spi_lock(TickType_t timeout);
void bsp_spi_unlock(void);

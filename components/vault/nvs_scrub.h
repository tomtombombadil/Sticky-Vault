// Really wipes what was deleted from the settings memory (NVS). ESP-IDF 5.4 only marks a
// deleted or replaced record; its bytes stay until that page is needed again, and an old
// PIN-only record would undo the Phone Key. Run it before nvs_flash_init(), while
// nothing else uses the memory. No hardware calls here: host-tested.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    void *ctx;
    bool (*read)(void *ctx, size_t at, void *buf, size_t n);
    bool (*write)(void *ctx, size_t at, const void *buf, size_t n);  // flash: can only clear bits
} nvs_scrub_io_t;

// Zeroes every entry marked erased. Returns how many held something, -1 on an error.
int nvs_scrub(const nvs_scrub_io_t *io, size_t size);

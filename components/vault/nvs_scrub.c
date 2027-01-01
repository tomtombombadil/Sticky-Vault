#include "nvs_scrub.h"

#include <string.h>

// NVS page (ESP-IDF nvs_constants.h): a 32-byte header that starts with the state, 32
// bytes with two bits per entry (3 empty, 2 written, 0 erased), then 126 entries of 32.
#define PAGE       4096u
#define TABLE      32u
#define DATA       64u
#define ENTRY      32u
#define ENTRIES    126u
#define ACTIVE     0xFFFFFFFEu
#define FULL       0xFFFFFFFCu
#define FREEING    0xFFFFFFF8u

int nvs_scrub(const nvs_scrub_io_t *io, size_t size)
{
    static const uint8_t zero[ENTRY];
    int wiped = 0;
    for (size_t page = 0; page + PAGE <= size; page += PAGE) {
        uint8_t head[DATA];
        if (!io->read(io->ctx, page, head, sizeof head)) return -1;
        const uint32_t state = head[0] | (uint32_t)head[1] << 8 | (uint32_t)head[2] << 16 | (uint32_t)head[3] << 24;
        if (state != ACTIVE && state != FULL && state != FREEING) continue;
        for (size_t i = 0; i < ENTRIES; i++) {
            if ((head[TABLE + i / 4] >> (i % 4 * 2) & 3) != 0) continue;
            uint8_t entry[ENTRY];
            const size_t at = page + DATA + i * ENTRY;
            if (!io->read(io->ctx, at, entry, ENTRY)) return -1;
            if (memcmp(entry, zero, ENTRY) == 0) continue;
            if (!io->write(io->ctx, at, zero, ENTRY)) return -1;
            wiped++;
        }
    }
    return wiped;
}

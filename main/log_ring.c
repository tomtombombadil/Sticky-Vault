// Sticky Vault - the log kept on the Sticky (v0.18.6). See log_ring.h.
#include "log_ring.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "bsp_sticky.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "vault.h"
#include "freertos/FreeRTOS.h"

#define RING_SIZE (32 * 1024)
#define RING_MAGIC 0x53564C47u  // "SVLG"

// In PSRAM, not cleared at start: a restart (the AI button held, a crash,
// the watchdog) keeps the lines from before it. Power off loses them.
typedef struct {
    uint32_t magic;
    uint32_t head;  // next write position
    uint32_t used;  // bytes held (<= RING_SIZE)
    uint32_t check; // magic ^ head ^ used: a torn header starts over
    char data[RING_SIZE];
} ring_t;

static EXT_RAM_NOINIT_ATTR ring_t s_ring;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static vprintf_like_t s_prev;
static uint32_t s_written;   // bytes put so far (this run)
static uint32_t s_saved_at;  // ...when the card copy was last written
static bool s_fresh;         // the ring started empty (power was off)

static void put(const char *s, size_t n)
{
    portENTER_CRITICAL(&s_mux);
    for (size_t i = 0; i < n; i++) {
        s_ring.data[s_ring.head] = s[i];
        s_ring.head = (s_ring.head + 1) % RING_SIZE;
    }
    s_ring.used = s_ring.used + n > RING_SIZE ? RING_SIZE : s_ring.used + (uint32_t)n;
    s_ring.check = s_ring.magic ^ s_ring.head ^ s_ring.used;
    s_written += (uint32_t)n;
    portEXIT_CRITICAL(&s_mux);
}

static int hook(const char *fmt, va_list args)
{
    char line[256];
    va_list copy;
    va_copy(copy, args);
    const int n = vsnprintf(line, sizeof line, fmt, copy);
    va_end(copy);
    if (n > 0) put(line, (size_t)n < sizeof line ? (size_t)n : sizeof line - 1);
    return s_prev ? s_prev(fmt, args) : vprintf(fmt, args);
}

void log_ring_start(void)
{
    if (s_ring.magic != RING_MAGIC || s_ring.head >= RING_SIZE || s_ring.used > RING_SIZE ||
        s_ring.check != (s_ring.magic ^ s_ring.head ^ s_ring.used)) {
        s_ring.magic = RING_MAGIC;
        s_ring.head = 0;
        s_ring.used = 0;
        s_ring.check = RING_MAGIC;
        s_fresh = true;
    } else {
        static const char mark[] = "\n---- restarted (earlier lines above) ----\n";
        put(mark, sizeof mark - 1);
    }
    s_prev = esp_log_set_vprintf(hook);
}

// Copies the ring out, oldest first, into PSRAM (caller frees).
static char *copy_out(uint32_t *len)
{
    char *buf = heap_caps_malloc(RING_SIZE, MALLOC_CAP_SPIRAM);
    if (buf == NULL) return NULL;
    portENTER_CRITICAL(&s_mux);
    const uint32_t used = s_ring.used;
    const uint32_t start = (s_ring.head + RING_SIZE - used) % RING_SIZE;
    const uint32_t first = RING_SIZE - start < used ? RING_SIZE - start : used;
    memcpy(buf, s_ring.data + start, first);
    memcpy(buf + first, s_ring.data, used - first);
    portEXIT_CRITICAL(&s_mux);
    *len = used;
    return buf;
}

#define LOG_FILE "log.txt"

// Once (v0.24.0, again v0.24.3): drops everything logged before, as older
// versions wrote how many keys they typed, and the Bluetooth library a line for
// each key report - a password's length. Marked done only once the
// card's copy is gone.
static void drop_old_log(void)
{
    nvs_handle_t nvs;
    if (nvs_open("log", NVS_READWRITE, &nvs) != ESP_OK) return;
    uint8_t done = 0;
    if (nvs_get_u8(nvs, "no_reports", &done) != ESP_OK || done == 0) {
        portENTER_CRITICAL(&s_mux);
        memset(s_ring.data, 0, RING_SIZE);
        s_ring.head = 0;
        s_ring.used = 0;
        s_ring.check = RING_MAGIC;
        portEXIT_CRITICAL(&s_mux);
        bool saved = false;
        // Waits as long as it takes: the first screen is being drawn on the same bus.
        if (vault_card_ready() && bsp_spi_lock(portMAX_DELAY) == ESP_OK) {
            static const char *const old[] = {"log.txt", "log.part"};
            bool gone = true;
            for (int i = 0; i < 2; i++) {
                char path[300];
                snprintf(path, sizeof path, "%s/%s/%s", BSP_SD_MOUNT_POINT, VAULT_DIR, old[i]);
                FILE *f = fopen(path, "rb");
                if (f == NULL) continue;
                fclose(f);
                gone = remove(path) == 0 && gone;
            }
            bsp_spi_unlock();
            saved = gone && nvs_set_u8(nvs, "no_reports", 1) == ESP_OK && nvs_commit(nvs) == ESP_OK;
        }
        if (saved) {
            ESP_LOGI("log", "older log lines cleared");
        } else {
            ESP_LOGW("log", "older log lines not cleared from the card: again at the next start");
        }
    }
    nvs_close(nvs);
}

void log_ring_load_saved(void)
{
    drop_old_log();
    if (!s_fresh) return;  // a restart: the ring already holds the earlier lines
    s_fresh = false;
    char *saved = vault_read_text(LOG_FILE, 4 * RING_SIZE);
    if (saved == NULL) return;
    uint32_t now_len = 0;
    char *now = copy_out(&now_len);
    if (now == NULL) {
        free(saved);
        return;
    }
    const size_t n = strlen(saved);
    const size_t keep = n > RING_SIZE / 2 ? RING_SIZE / 2 : n;  // the newest half
    portENTER_CRITICAL(&s_mux);
    s_ring.head = 0;
    s_ring.used = 0;
    s_ring.check = RING_MAGIC;
    portEXIT_CRITICAL(&s_mux);
    put(saved + n - keep, keep);
    static const char mark[] = "\n---- power was off or the Sticky slept (lines above from the card) ----\n";
    put(mark, sizeof mark - 1);
    put(now, now_len);
    free(saved);
    free(now);
}

// To the card (vault/log.txt): written whole as log.part, then swapped in.
void log_ring_save(void)
{
    if (s_written == s_saved_at || !vault_card_ready()) return;
    uint32_t len = 0;
    char *buf = copy_out(&len);
    if (buf == NULL) return;
    char part[300], path[300];
    snprintf(part, sizeof part, "%s/%s/log.part", BSP_SD_MOUNT_POINT, VAULT_DIR);
    snprintf(path, sizeof path, "%s/%s/%s", BSP_SD_MOUNT_POINT, VAULT_DIR, LOG_FILE);
    const uint32_t mark = s_written;
    if (bsp_spi_lock(pdMS_TO_TICKS(3000)) == ESP_OK) {
        FILE *f = fopen(part, "wb");
        bool ok = f != NULL && fwrite(buf, 1, len, f) == len;
        if (f != NULL) ok = fclose(f) == 0 && ok;
        if (ok) {
            remove(path);
            ok = rename(part, path) == 0;
        }
        bsp_spi_unlock();
        if (ok) s_saved_at = mark;
    }
    free(buf);
}

void log_ring_tick(void)
{
    static int64_t last;
    const int64_t now = esp_timer_get_time();
    if (now - last < 60 * 1000000LL) return;
    last = now;
    log_ring_save();
}

void log_ring_dump(void)
{
    static char chunk[512];
    uint32_t used, start;
    portENTER_CRITICAL(&s_mux);
    used = s_ring.used;
    start = (s_ring.head + RING_SIZE - used) % RING_SIZE;
    portEXIT_CRITICAL(&s_mux);
    printf("---- the Sticky's log ----\n");
    // Lines written meanwhile may overwrite the oldest part: fine for a log.
    for (uint32_t off = 0; off < used; off += sizeof chunk) {
        const uint32_t n = used - off < sizeof chunk ? used - off : sizeof chunk;
        for (uint32_t i = 0; i < n; i++) chunk[i] = s_ring.data[(start + off + i) % RING_SIZE];
        fwrite(chunk, 1, n, stdout);
    }
    printf("\n---- end of the Sticky's log ----\n");
    fflush(stdout);
}

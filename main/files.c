// Sticky Vault - USB file manager for the SD card's vault folder.
// See files.h for the commands. Only files in VAULT_DIR are reachable: names
// are plain file names (no folders), checked against a fixed character set.
//
// Sending a file never leaves a half-written one in its place: the whole
// file is received into PSRAM and checked (size + SHA-256, and a .kdbx must
// be a KeePass 4 file the Sticky can open), written as "<name>.part", read
// back and checked again, and only then swapped in: the old file is renamed
// "<name>.bak", the new one renamed into place, the .bak deleted. If power is
// lost in between, files_recover() puts the .bak back at the next command.
//
// Nothing here is secret (the KeePass file is encrypted), and nothing from
// a file is ever logged.
#include "files.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "app.h"
#include "bsp_sticky.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "mbedtls/base64.h"
#include "mbedtls/sha256.h"
#include "ui_display.h"
#include "usb_lock.h"
#include "vault.h"

static const char *TAG = "files";

#define DIR_PATH      BSP_SD_MOUNT_POINT "/" VAULT_DIR
#define NAME_MAX_LEN  64
#define MAX_FILE      (8u * 1024u * 1024u)
#define PUT_IDLE_US   (60LL * 1000 * 1000)  // A send that stops for 60 s is dropped.

static struct {
    bool active;
    char name[NAME_MAX_LEN + 1];
    uint8_t *buf;  // PSRAM
    size_t size, received;
    uint8_t sha[32];
    int64_t last_us;
} s_put;

// ------------------------------------------------------------- helpers ----

static bool ends_with(const char *s, const char *tail)
{
    const size_t n = strlen(s), t = strlen(tail);
    return n >= t && strcasecmp(s + n - t, tail) == 0;
}

// A plain file name: letters, digits, space . _ - ( ), not starting with a
// dot or space, and not one of our own temporary names.
static bool name_ok(const char *name)
{
    const size_t n = strlen(name);
    if (n == 0 || n > NAME_MAX_LEN || name[0] == '.' || name[0] == ' ' || name[n - 1] == ' ') return false;
    for (size_t i = 0; i < n; i++) {
        const char c = name[i];
        if (!isalnum((unsigned char)c) && strchr(" ._-()", c) == NULL) return false;
    }
    return !ends_with(name, ".part") && !ends_with(name, ".bak");
}

static void path_of(char *out, size_t size, const char *name, const char *suffix)
{
    snprintf(out, size, "%s/%s%s", DIR_PATH, name, suffix);
}

static bool exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

static bool hex32(const char *hex, uint8_t out[32])
{
    for (int i = 0; i < 32; i++) {
        unsigned v;
        if (!isxdigit((unsigned char)hex[2 * i]) || !isxdigit((unsigned char)hex[2 * i + 1]) ||
            sscanf(hex + 2 * i, "%2x", &v) != 1) {
            return false;
        }
        out[i] = (uint8_t)v;
    }
    return hex[64] == 0 || hex[64] == ' ';
}

static void print_hex(const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) printf("%02x", b[i]);
}

static void put_reset(void)
{
    if (s_put.buf) heap_caps_free(s_put.buf);
    memset(&s_put, 0, sizeof s_put);
}

// Card in, mounted, and the folder there. Call with the SPI lock held.
static bool card(void)
{
    if (!vault_card_ready()) return false;
    if (!exists(DIR_PATH)) mkdir(DIR_PATH, 0777);
    return exists(DIR_PATH);
}

// After a power cut during a swap: "<name>.bak" with no "<name>" goes back;
// a leftover "<name>.part" is deleted. Call with the SPI lock held.
static void recover(void)
{
    DIR *dir = opendir(DIR_PATH);
    if (dir == NULL) return;
    char names[8][NAME_MAX_LEN + 8];
    int count = 0;
    struct dirent *d;
    while (count < 8 && (d = readdir(dir)) != NULL) {
        const size_t n = strlen(d->d_name);
        if ((ends_with(d->d_name, ".bak") || ends_with(d->d_name, ".part")) && n < sizeof names[0]) {
            memcpy(names[count++], d->d_name, n + 1);
        }
    }
    closedir(dir);
    for (int i = 0; i < count; i++) {
        char from[320], to[320];
        snprintf(from, sizeof from, "%s/%s", DIR_PATH, names[i]);
        snprintf(to, sizeof to, "%s/%s", DIR_PATH, names[i]);
        to[strlen(to) - (ends_with(names[i], ".bak") ? 4 : 5)] = 0;
        if (ends_with(names[i], ".bak") && !exists(to)) {
            ESP_LOGW(TAG, "restoring %s after an unfinished replace", to + strlen(DIR_PATH) + 1);
            rename(from, to);
        } else {
            unlink(from);
        }
    }
}

// ---------------------------------------------------------------- list ----

static void cmd_ls(void)
{
    bsp_spi_lock(portMAX_DELAY);
    if (!card()) {
        bsp_spi_unlock();
        printf("ls fail No microSD card in the Sticky.\n");
        return;
    }
    recover();
    uint64_t total = 0, free_bytes = 0;
    esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &total, &free_bytes);
    DIR *dir = opendir(DIR_PATH);
    struct dirent *d;
    while (dir && (d = readdir(dir)) != NULL) {
        char path[320];
        struct stat st;
        snprintf(path, sizeof path, "%s/%s", DIR_PATH, d->d_name);
        if (d->d_name[0] != '.' && stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
            printf("ls %ld %s\n", (long)st.st_size, d->d_name);
        }
    }
    if (dir) closedir(dir);
    bsp_spi_unlock();
    printf("ls end %llu\n", (unsigned long long)free_bytes);
}

// ---------------------------------------------------------------- send ----

// put <size> <sha256 hex> <name>
static void cmd_put(const char *args)
{
    put_reset();
    char *end = NULL;
    const unsigned long size = strtoul(args, &end, 10);
    if (end == args || *end != ' ' || size == 0 || size > MAX_FILE) {
        printf("put fail The file must be between 1 byte and 8 MB.\n");
        return;
    }
    const char *hex = end + 1;
    if (strlen(hex) < 66 || !hex32(hex, s_put.sha)) {
        printf("put fail bad command\n");
        return;
    }
    const char *name = hex + 65;
    if (!name_ok(name)) {
        printf("put fail Use a plain file name: letters, numbers, spaces, . _ - ( ), up to 64.\n");
        return;
    }
    snprintf(s_put.name, sizeof s_put.name, "%s", name);
    bsp_spi_lock(portMAX_DELAY);
    const bool have_card = card();
    if (have_card) recover();
    uint64_t total = 0, free_bytes = 0;
    if (have_card) esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &total, &free_bytes);
    bsp_spi_unlock();
    if (!have_card) {
        printf("put fail No microSD card in the Sticky.\n");
        return;
    }
    if (free_bytes < size + 65536) {
        printf("put fail Not enough room on the microSD card.\n");
        return;
    }
    s_put.buf = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    if (s_put.buf == NULL) {
        printf("put fail Not enough memory on the Sticky for a file this big.\n");
        return;
    }
    s_put.size = size;
    s_put.active = true;
    s_put.last_us = esp_timer_get_time();
    printf("put ready\n");
}

// data <base64>
static void cmd_data(const char *b64)
{
    if (!s_put.active) {
        printf("data fail no send in progress\n");
        return;
    }
    size_t n = 0;
    const size_t room = s_put.size - s_put.received;
    const int rc = mbedtls_base64_decode(s_put.buf + s_put.received, room, &n, (const unsigned char *)b64,
                                         strlen(b64));
    if (rc != 0) {
        put_reset();
        printf("data fail %s\n", rc == MBEDTLS_ERR_BASE64_BUFFER_TOO_SMALL ? "more data than the file size"
                                                                           : "damaged data");
        return;
    }
    s_put.received += n;
    s_put.last_us = esp_timer_get_time();
    printf("data ok %u\n", (unsigned)s_put.received);
}

static bool sha_matches(const uint8_t *data, size_t len, const uint8_t want[32])
{
    uint8_t got[32];
    mbedtls_sha256(data, len, got, 0);
    return memcmp(got, want, 32) == 0;
}

// Writes the buffer as <name>.part and reads it back. SPI lock held.
static const char *write_part(const char *part)
{
    FILE *f = fopen(part, "wb");
    if (f == NULL) return "Couldn't write to the microSD card.";
    const bool written = fwrite(s_put.buf, 1, s_put.size, f) == s_put.size;
    const bool flushed = fflush(f) == 0 && fsync(fileno(f)) == 0;
    if (fclose(f) != 0 || !written || !flushed) {
        unlink(part);
        return "Writing to the microSD card failed.";
    }
    // Read it back in pieces and check it against what was sent.
    f = fopen(part, "rb");
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    uint8_t *chunk = malloc(4096);
    size_t total = 0, n = 0;
    while (f && chunk && (n = fread(chunk, 1, 4096, f)) > 0) {
        mbedtls_sha256_update(&sha, chunk, n);
        total += n;
    }
    uint8_t got[32];
    mbedtls_sha256_finish(&sha, got);
    mbedtls_sha256_free(&sha);
    free(chunk);
    if (f) fclose(f);
    if (total != s_put.size || memcmp(got, s_put.sha, 32) != 0) {
        unlink(part);
        return "The copy on the microSD card didn't read back right. Try another card?";
    }
    return NULL;
}

// Swaps <name>.part into place. SPI lock held.
static const char *swap_in(const char *part, const char *target)
{
    char bak[330];
    snprintf(bak, sizeof bak, "%s.bak", target);
    unlink(bak);
    const bool had_old = exists(target);
    if (had_old && rename(target, bak) != 0) {
        unlink(part);
        return "Couldn't replace the old file.";
    }
    if (rename(part, target) != 0) {
        if (had_old) rename(bak, target);
        unlink(part);
        return "Couldn't replace the old file.";
    }
    if (had_old) unlink(bak);
    return NULL;
}

static void cmd_end(void)
{
    if (!s_put.active) {
        printf("put fail no send in progress\n");
        return;
    }
    const char *why = NULL;
    if (s_put.received != s_put.size) {
        why = "The file didn't arrive whole. Try again.";
    } else if (!sha_matches(s_put.buf, s_put.size, s_put.sha)) {
        why = "The file arrived damaged. Try again.";
    }
    const bool is_kdbx = ends_with(s_put.name, ".kdbx");
    if (why == NULL && is_kdbx) {
        // Only a KeePass file the Sticky can open goes in (this checks the
        // format, the cipher and the Argon2 memory; not the password).
        kdbx_header_t header;
        const kdbx_status_t status = kdbx_parse_header(s_put.buf, s_put.size, &header);
        if (status != KDBX_OK) why = kdbx_status_text(status);
    }
    char target[320], part[320];
    path_of(target, sizeof target, s_put.name, "");
    path_of(part, sizeof part, s_put.name, ".part");
    if (why == NULL) {
        bsp_spi_lock(portMAX_DELAY);
        why = card() ? write_part(part) : "No microSD card in the Sticky.";
        bsp_spi_unlock();
    }
    if (why == NULL) {
        // The swap and the lock happen together, so the vault is never open
        // from one file while another sits on the card.
        ui_lock();
        if (is_kdbx && app_busy()) {
            why = "The Sticky is opening the vault right now. Try again in a moment.";
            bsp_spi_lock(portMAX_DELAY);
            unlink(part);
            bsp_spi_unlock();
        } else {
            bsp_spi_lock(portMAX_DELAY);
            why = swap_in(part, target);
            bsp_spi_unlock();
            if (why == NULL && is_kdbx) app_vault_file_changed();
        }
        ui_unlock();
    }
    if (why == NULL) {
        ESP_LOGI(TAG, "received %s (%u bytes)", s_put.name, (unsigned)s_put.size);
        printf("put ok %s\n", s_put.name);
    } else {
        printf("put fail %s\n", why);
    }
    put_reset();
}

// -------------------------------------------------------------- delete ----

static void cmd_rm(const char *name)
{
    if (!name_ok(name)) {
        printf("rm fail bad name\n");
        return;
    }
    char path[320];
    path_of(path, sizeof path, name, "");
    const bool is_kdbx = ends_with(name, ".kdbx");
    ui_lock();
    const char *why = NULL;
    if (is_kdbx && app_busy()) {
        why = "The Sticky is opening the vault right now. Try again in a moment.";
    } else {
        bsp_spi_lock(portMAX_DELAY);
        if (!card()) {
            why = "No microSD card in the Sticky.";
        } else if (!exists(path)) {
            why = "That file isn't there.";
        } else if (unlink(path) != 0) {
            why = "Couldn't delete it.";
        }
        bsp_spi_unlock();
        if (why == NULL && is_kdbx) app_vault_file_changed();
    }
    ui_unlock();
    if (why == NULL) {
        ESP_LOGI(TAG, "deleted %s", name);
        printf("rm ok %s\n", name);
    } else {
        printf("rm fail %s\n", why);
    }
}

// ------------------------------------------------------------ download ----

// get <name>: "get size <bytes>", then "got <base64>" lines, then
// "get end <sha256 hex>".
static void cmd_get(const char *name)
{
    if (!name_ok(name)) {
        printf("get fail bad name\n");
        return;
    }
    char path[320];
    path_of(path, sizeof path, name, "");
    uint8_t *chunk = malloc(3072);
    char *b64 = malloc(4100);
    bsp_spi_lock(portMAX_DELAY);
    FILE *f = card() ? fopen(path, "rb") : NULL;
    struct stat st;
    const bool ok = f && chunk && b64 && fstat(fileno(f), &st) == 0;
    bsp_spi_unlock();
    if (!ok) {
        if (f) fclose(f);
        free(chunk);
        free(b64);
        printf("get fail That file isn't there.\n");
        return;
    }
    printf("get size %ld\n", (long)st.st_size);
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    while (true) {
        bsp_spi_lock(portMAX_DELAY);
        const size_t n = fread(chunk, 1, 3072, f);
        bsp_spi_unlock();
        if (n == 0) break;
        mbedtls_sha256_update(&sha, chunk, n);
        size_t len = 0;
        mbedtls_base64_encode((unsigned char *)b64, 4100, &len, chunk, n);
        b64[len] = 0;
        printf("got %s\n", b64);
    }
    uint8_t digest[32];
    mbedtls_sha256_finish(&sha, digest);
    mbedtls_sha256_free(&sha);
    bsp_spi_lock(portMAX_DELAY);
    fclose(f);
    bsp_spi_unlock();
    free(chunk);
    free(b64);
    printf("get end ");
    print_hex(digest, 32);
    printf("\n");
}

// ---------------------------------------------------------------- entry ----

// While locked (usb_lock.h): only what sends the first vault to a card that
// has none - there is nothing to unlock yet. Checked again at `end`, as
// `put` may have put a vault back (recover) or one may have arrived since.
// Call without the SPI lock.
static bool allowed(const char *line)
{
    if (usb_access_open()) return true;
    if (strcmp(line, "cancel") == 0) return true;
    if (strncmp(line, "data ", 5) == 0) return true;  // only fills the memory `put` was given
    const bool first = strcmp(line, "ls") == 0 || (strncmp(line, "put ", 4) == 0 && ends_with(line, ".kdbx")) ||
                       (strcmp(line, "end") == 0 && s_put.active && ends_with(s_put.name, ".kdbx"));
    return first && vault_probe() == VAULT_NO_FILE;
}

bool files_handle(char *line)
{
    static const char *const answers[][2] = {{"ls", "ls"},   {"put ", "put"}, {"data ", "data"},
                                             {"end", "put"}, {"rm ", "rm"},   {"get ", "get"}};
    if (!allowed(line)) {
        for (size_t i = 0; i < sizeof answers / sizeof answers[0]; i++) {
            const char *cmd = answers[i][0];
            const size_t n = strlen(cmd);
            if (cmd[n - 1] == ' ' ? strncmp(line, cmd, n) == 0 : strcmp(line, cmd) == 0) {
                if (strcmp(cmd, "end") == 0) put_reset();
                printf("%s fail " USB_LOCKED_TEXT "\n", answers[i][1]);
                fflush(stdout);
                return true;
            }
        }
        return false;
    }
    if (strcmp(line, "ls") == 0) {
        cmd_ls();
    } else if (strncmp(line, "put ", 4) == 0) {
        cmd_put(line + 4);
    } else if (strncmp(line, "data ", 5) == 0) {
        cmd_data(line + 5);
    } else if (strcmp(line, "end") == 0) {
        cmd_end();
    } else if (strcmp(line, "cancel") == 0) {
        put_reset();
        printf("cancel ok\n");
    } else if (strncmp(line, "rm ", 3) == 0) {
        cmd_rm(line + 3);
    } else if (strncmp(line, "get ", 4) == 0) {
        cmd_get(line + 4);
    } else {
        return false;
    }
    fflush(stdout);
    return true;
}

void files_tick(void)
{
    if (s_put.active && esp_timer_get_time() - s_put.last_us > PUT_IDLE_US) {
        ESP_LOGW(TAG, "send of %s stopped; dropped", s_put.name);
        put_reset();
    }
}

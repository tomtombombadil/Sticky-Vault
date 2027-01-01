// Host tests for the USB file manager (main/files.c): sending, safe
// replace, refusing bad files and names, delete, download, and recovery
// after a replace that was cut off. The board, LVGL and the app are stubs;
// the files go to BSP_SD_MOUNT_POINT (files_stubs/bsp_sticky.h).
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "bsp_sticky.h"
#include "files.h"
#include "usb_lock.h"
#include "mbedtls/base64.h"
#include "mbedtls/sha256.h"
#include "vault.h"

#define FOLDER BSP_SD_MOUNT_POINT "/" VAULT_DIR

// ------------------------------------------------------------------ stubs --
static bool s_busy;
static int s_changed;
static bool s_open = true;
bool usb_access_open(void) { return s_open; }
static int s_ui_depth, s_spi_depth;
esp_err_t bsp_spi_lock(TickType_t t) { (void)t; s_spi_depth++; return ESP_OK; }
void bsp_spi_unlock(void) { s_spi_depth--; }
void ui_lock(void) { s_ui_depth++; }
void ui_unlock(void) { s_ui_depth--; }
bool app_busy(void) { return s_busy; }
void app_vault_file_changed(void) { s_changed++; }
bool vault_card_ready(void) { mkdir(BSP_SD_MOUNT_POINT, 0777); return true; }
vault_state_t vault_probe(void)
{
    bool found = false;
    DIR *dir = opendir(FOLDER);
    struct dirent *e;
    while (dir && (e = readdir(dir)) != NULL) {
        const size_t n = strlen(e->d_name);
        if (n > 5 && strcmp(e->d_name + n - 5, ".kdbx") == 0) found = true;
    }
    if (dir) closedir(dir);
    return found ? VAULT_HAS_PIN : VAULT_NO_FILE;
}
int64_t esp_timer_get_time(void) { return 0; }
esp_err_t esp_vfs_fat_info(const char *p, uint64_t *total, uint64_t *free_bytes)
{
    (void)p;
    *total = 1u << 30;
    *free_bytes = 1u << 29;
    return ESP_OK;
}

// ---------------------------------------------------------------- helpers --
static int s_fail;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); s_fail++; } } while (0)

static char s_out[1 << 20];

// Runs one command; its output lands in s_out.
static const char *cmd(const char *fmt, ...)
{
    static char line[8192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    fflush(stdout);
    const int saved = dup(1);
    FILE *tmp = tmpfile();
    dup2(fileno(tmp), 1);
    files_handle(line);
    fflush(stdout);
    dup2(saved, 1);
    close(saved);
    rewind(tmp);
    const size_t n = fread(s_out, 1, sizeof s_out - 1, tmp);
    s_out[n] = 0;
    fclose(tmp);
    return s_out;
}

static bool starts(const char *s, const char *prefix) { return strncmp(s, prefix, strlen(prefix)) == 0; }

static uint8_t *load(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *len = (size_t)ftell(f);
    rewind(f);
    uint8_t *b = malloc(*len + 1);
    *len = fread(b, 1, *len, f);
    fclose(f);
    return b;
}

static void sha_hex(const uint8_t *d, size_t n, char out[65])
{
    uint8_t h[32];
    mbedtls_sha256(d, n, h, 0);
    for (int i = 0; i < 32; i++) sprintf(out + 2 * i, "%02x", h[i]);
}

// Sends a file the way the web page does. `stop_after` < len cuts it off.
static const char *send(const char *name, const uint8_t *d, size_t n, size_t stop_after, const char *sha_override)
{
    char hex[65];
    sha_hex(d, n, hex);
    if (!starts(cmd("put %zu %s %s", n, sha_override ? sha_override : hex, name), "put ready")) return s_out;
    for (size_t off = 0; off < n && off < stop_after; off += 1024) {
        const size_t len = n - off < 1024 ? n - off : 1024;
        static char b64[4200];
        size_t out = 0;
        mbedtls_base64_encode((unsigned char *)b64, sizeof b64, &out, d + off, len);
        b64[out] = 0;
        if (!starts(cmd("data %s", b64), "data ok")) return s_out;
    }
    return cmd("end");
}

static bool same_file(const char *path, const uint8_t *d, size_t n)
{
    size_t len = 0;
    uint8_t *b = load(path, &len);
    const bool same = b && len == n && memcmp(b, d, n) == 0;
    free(b);
    return same;
}

static int count_temp_files(void)
{
    int count = 0;
    DIR *dir = opendir(FOLDER);
    struct dirent *e;
    while (dir && (e = readdir(dir)) != NULL) {
        if (strstr(e->d_name, ".part") || strstr(e->d_name, ".bak")) count++;
    }
    if (dir) closedir(dir);
    return count;
}

int main(int argc, char **argv)
{
    const char *fixtures = argc > 1 ? argv[1] : "tools/host_tests/kdbx";
    char path[512];
    if (system("rm -rf " BSP_SD_MOUNT_POINT) != 0) return 1;
    size_t a_len, b_len, big_len;
    snprintf(path, sizeof path, "%s/argon2id_chacha.kdbx", fixtures);
    uint8_t *a = load(path, &a_len);
    snprintf(path, sizeof path, "%s/argon2d_aes.kdbx", fixtures);
    uint8_t *b = load(path, &b_len);
    snprintf(path, sizeof path, "%s/argon2_64mb.kdbx", fixtures);
    uint8_t *big = load(path, &big_len);
    CHECK(a && b && big);
    const char *target = FOLDER "/vault.kdbx";

    // An empty card: the folder is made, nothing listed.
    CHECK(starts(cmd("ls"), "ls end "));

    // Send, then replace.
    CHECK(starts(send("vault.kdbx", a, a_len, SIZE_MAX, NULL), "put ok vault.kdbx"));
    CHECK(same_file(target, a, a_len));
    CHECK(s_changed == 1);
    CHECK(starts(send("vault.kdbx", b, b_len, SIZE_MAX, NULL), "put ok"));
    CHECK(same_file(target, b, b_len));
    CHECK(s_changed == 2);
    CHECK(count_temp_files() == 0);
    char want[64];
    snprintf(want, sizeof want, "ls %zu vault.kdbx\n", b_len);
    CHECK(strstr(cmd("ls"), want) != NULL);

    // Failed sends leave the old file alone.
    char bad_sha[65];
    memset(bad_sha, '0', 64);
    bad_sha[64] = 0;
    CHECK(starts(send("vault.kdbx", a, a_len, SIZE_MAX, bad_sha), "put fail"));
    CHECK(starts(send("vault.kdbx", a, a_len, 1024, NULL), "put fail"));  // cut off
    static const uint8_t text[] = "not a keepass file at all, just text";
    CHECK(starts(send("vault.kdbx", text, sizeof text, SIZE_MAX, NULL), "put fail"));
    CHECK(strstr(send("vault.kdbx", big, big_len, SIZE_MAX, NULL), "Argon2 memory") != NULL);
    s_busy = true;
    CHECK(strstr(send("vault.kdbx", a, a_len, SIZE_MAX, NULL), "opening the vault") != NULL);
    CHECK(starts(cmd("rm vault.kdbx"), "rm fail"));
    s_busy = false;
    CHECK(same_file(target, b, b_len));
    CHECK(s_changed == 2);
    CHECK(count_temp_files() == 0);

    // More data than announced.
    char hex[65];
    sha_hex(text, 4, hex);
    CHECK(starts(cmd("put 4 %s notes.txt", hex), "put ready"));
    CHECK(starts(cmd("data aGVsbG8gd29ybGQ="), "data fail"));
    CHECK(starts(cmd("end"), "put fail"));

    // Names: only plain names in the folder.
    const char *bad_names[] = {"../x.kdbx", "a/b.kdbx", ".hidden", "x.bak", "x.part", "a\\b", "", " x",
                               "x*y", "0123456789012345678901234567890123456789012345678901234567890123456789"};
    for (size_t i = 0; i < sizeof bad_names / sizeof bad_names[0]; i++) {
        CHECK(starts(send(bad_names[i], text, sizeof text, SIZE_MAX, NULL), "put fail"));
        CHECK(starts(cmd("rm %s", bad_names[i]), "rm fail"));
        CHECK(starts(cmd("get %s", bad_names[i]), "get fail"));
    }

    // Other files: no kdbx check, no lock.
    CHECK(starts(send("notes (1).txt", text, sizeof text, SIZE_MAX, NULL), "put ok"));
    CHECK(s_changed == 2);

    // Download.
    cmd("get vault.kdbx");
    CHECK(starts(s_out, "get size "));
    uint8_t *got = malloc(b_len + 4096);
    size_t got_len = 0;
    for (char *line = strtok(s_out, "\n"); line; line = strtok(NULL, "\n")) {
        size_t n = 0;
        if (starts(line, "got ")) {
            CHECK(mbedtls_base64_decode(got + got_len, b_len + 4096 - got_len, &n, (unsigned char *)line + 4,
                                        strlen(line + 4)) == 0);
            got_len += n;
        } else if (starts(line, "get end ")) {
            sha_hex(b, b_len, hex);
            CHECK(strcmp(line + 8, hex) == 0);
        }
    }
    CHECK(got_len == b_len && memcmp(got, b, b_len) == 0);
    free(got);
    CHECK(starts(cmd("get missing.kdbx"), "get fail"));

    // A bigger file both ways (several chunks each way).
    static uint8_t blob[10000];
    for (size_t i = 0; i < sizeof blob; i++) blob[i] = (uint8_t)(i * 7 + i / 300);
    CHECK(starts(send("backup.bin", blob, sizeof blob, SIZE_MAX, NULL), "put ok"));
    CHECK(same_file(FOLDER "/backup.bin", blob, sizeof blob));
    cmd("get backup.bin");
    int got_lines = 0;
    for (char *line = strtok(s_out, "\n"); line; line = strtok(NULL, "\n")) got_lines += starts(line, "got ");
    CHECK(got_lines == 4);
    CHECK(starts(cmd("rm backup.bin"), "rm ok"));

    // Delete.
    CHECK(starts(cmd("rm notes (1).txt"), "rm ok"));
    CHECK(starts(cmd("rm notes (1).txt"), "rm fail"));
    CHECK(starts(cmd("rm vault.kdbx"), "rm ok"));
    CHECK(s_changed == 3);

    // A replace cut off between the two renames: the .bak comes back, a
    // stray .part goes.
    FILE *f = fopen(FOLDER "/vault.kdbx.bak", "wb");
    fwrite(a, 1, a_len, f);
    fclose(f);
    f = fopen(FOLDER "/other.kdbx.part", "wb");
    fwrite(text, 1, 4, f);
    fclose(f);
    cmd("ls");
    CHECK(same_file(target, a, a_len));
    CHECK(count_temp_files() == 0);

    // Locked, with a vault: nothing is read or changed.
    static const char locked[] = "fail " USB_LOCKED_TEXT;
    CHECK(starts(send("notes.txt", text, sizeof text, SIZE_MAX, NULL), "put ok"));
    const int changed = s_changed;
    s_open = false;
    CHECK(strcmp(cmd("ls"), "ls fail " USB_LOCKED_TEXT "\n") == 0);
    CHECK(strcmp(cmd("get vault.kdbx"), "get fail " USB_LOCKED_TEXT "\n") == 0);
    CHECK(strstr(cmd("get notes.txt"), locked) != NULL);
    CHECK(strcmp(cmd("rm vault.kdbx"), "rm fail " USB_LOCKED_TEXT "\n") == 0);
    CHECK(strstr(send("vault.kdbx", b, b_len, SIZE_MAX, NULL), locked) != NULL);
    CHECK(strstr(send("other.kdbx", b, b_len, SIZE_MAX, NULL), locked) != NULL);
    CHECK(starts(cmd("cancel"), "cancel ok"));
    CHECK(same_file(target, a, a_len));
    // Locked between `put` and `end`: refused, and the send is dropped.
    s_open = true;
    sha_hex(text, 4, hex);
    CHECK(starts(cmd("put 4 %s more.txt", hex), "put ready"));
    CHECK(starts(cmd("data bm90IA=="), "data ok 4"));
    s_open = false;
    CHECK(strstr(cmd("end"), locked) != NULL);
    s_open = true;
    CHECK(starts(cmd("end"), "put fail no send"));
    CHECK(strstr(cmd("ls"), "more.txt") == NULL);

    // Locked, no vault on the card: the first one may be sent, nothing else.
    CHECK(starts(cmd("rm vault.kdbx"), "rm ok"));
    s_open = false;
    CHECK(strstr(cmd("ls"), "ls end ") != NULL);
    CHECK(strstr(cmd("get notes.txt"), locked) != NULL);
    CHECK(strstr(cmd("rm notes.txt"), locked) != NULL);
    CHECK(strstr(send("macros.txt", text, sizeof text, SIZE_MAX, NULL), locked) != NULL);
    CHECK(starts(send("vault.kdbx", a, a_len, SIZE_MAX, NULL), "put ok"));
    CHECK(strstr(send("vault.kdbx", b, b_len, SIZE_MAX, NULL), locked) != NULL);
    CHECK(same_file(target, a, a_len));
    // A vault cut off mid-replace (.bak only) comes back and is not replaced.
    CHECK(rename(FOLDER "/vault.kdbx", FOLDER "/vault.kdbx.bak") == 0);
    CHECK(strstr(send("vault.kdbx", b, b_len, SIZE_MAX, NULL), locked) != NULL);
    CHECK(same_file(target, a, a_len));
    CHECK(s_changed == changed + 2);
    s_open = true;

    CHECK(s_ui_depth == 0 && s_spi_depth == 0);
    free(a);
    free(b);
    free(big);
    printf(s_fail ? "files: %d FAILED\n" : "files: all passed\n", s_fail);
    return s_fail ? 1 : 0;
}

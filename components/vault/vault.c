// Sticky Vault - the vault: KeePass file on the SD card + PIN quick unlock.
// See vault.h. Never logs passwords, PINs, keys or entry contents.
#include "vault.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "bsp_sticky.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_partition.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "nvs_scrub.h"
#include "pin_record.h"

static const char *TAG = "vault";

#define NVS_NS        "vault"
#define KEY_DEVICE    "devkey"
#define KEY_RECORD    "pin"
#define KEY_FAILS     "fails"
#define KEY_KDF_MS    "kdfms"   // Last key derivation time (not secret).
#define KEY_PHONE_OFF "phoneoff"  // The Phone Key went off without being asked to (1).
#define MAX_FILE_SIZE (8u * 1024u * 1024u)

static SemaphoreHandle_t s_mux;
static kp_db_t s_db;
static bool s_unlocked;
static uint8_t s_pending_composite[32];  // Between a password unlock and vault_set_pin.
static uint8_t s_pending_fingerprint[32];
static uint8_t s_pending_transformed[32];
static bool s_pending;
static uint32_t s_kdf_ms;  // How long the last key derivation took (0 = reused).

// Got ready while the PIN is typed (vault_prepare): the phones' half of the key and the
// file, still encrypted. Kept until the PIN is there, PREPARED_MS at most.
#define PREPARED_MS 30000
static struct {
    SemaphoreHandle_t mux;     // held by whoever reads or changes the rest
    SemaphoreHandle_t done;    // the phone answered, or didn't
    bool running, asked;
    volatile bool drop;
    vault_pin_result_t result;  // asked: what get_half said
    uint8_t half[PHONE_HALF];
    uint8_t tag[16];           // of the record it is for
    uint8_t *file;
    size_t file_len;
} s_prep;

static void drop_prepared(void);

static void take(void) { xSemaphoreTakeRecursive(s_mux, portMAX_DELAY); }
static void give(void) { xSemaphoreGiveRecursive(s_mux); }

void vault_lock(void)
{
    drop_prepared();
    if (s_mux) take();
    if (s_unlocked) kp_db_free(&s_db);
    s_unlocked = false;
    kdbx_wipe(s_pending_composite, sizeof s_pending_composite);
    kdbx_wipe(s_pending_fingerprint, sizeof s_pending_fingerprint);
    kdbx_wipe(s_pending_transformed, sizeof s_pending_transformed);
    s_pending = false;
    if (s_mux) give();
}

static bool part_read(void *ctx, size_t at, void *buf, size_t n)
{
    return esp_partition_read(ctx, at, buf, n) == ESP_OK;
}

static bool part_write(void *ctx, size_t at, const void *buf, size_t n)
{
    return esp_partition_write(ctx, at, buf, n) == ESP_OK;
}

// Before anything opens the settings memory: see nvs_scrub.h.
static void wipe_deleted_records(void)
{
    const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, NULL);
    if (part == NULL) return;
    const int64_t t0 = esp_timer_get_time();
    const nvs_scrub_io_t io = {(void *)part, part_read, part_write};
    const int n = nvs_scrub(&io, part->size);
    if (n < 0) ESP_LOGE(TAG, "deleted settings not wiped: memory error");
    else ESP_LOGI(TAG, "deleted settings wiped: %d in %u ms", n, (unsigned)((esp_timer_get_time() - t0) / 1000));
}

esp_err_t vault_init(void)
{
    wipe_deleted_records();
    s_mux = xSemaphoreCreateRecursiveMutex();
    s_prep.mux = xSemaphoreCreateMutex();
    s_prep.done = xSemaphoreCreateBinary();
    if (s_mux == NULL || s_prep.mux == NULL || s_prep.done == NULL) return ESP_ERR_NO_MEM;
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS reformatted (%s)", esp_err_to_name(err));
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    if (err != ESP_OK) return err;
    return bsp_register_wipe_hook(vault_lock);
}

// ---------------------------------------------------------------- file ----

static bool find_file(char *path, size_t size)
{
    snprintf(path, size, "%s/%s/%s", BSP_SD_MOUNT_POINT, VAULT_DIR, VAULT_FILE);
    struct stat st;
    if (stat(path, &st) == 0) return true;
    DIR *dir = opendir(BSP_SD_MOUNT_POINT "/" VAULT_DIR);
    if (dir == NULL) return false;
    bool found = false;
    struct dirent *d;
    while (!found && (d = readdir(dir)) != NULL) {
        size_t n = strlen(d->d_name);
        if (n > 5 && strcasecmp(d->d_name + n - 5, ".kdbx") == 0 && d->d_name[0] != '.') {
            snprintf(path, size, "%s/%s/%s", BSP_SD_MOUNT_POINT, VAULT_DIR, d->d_name);
            found = true;
        }
    }
    closedir(dir);
    return found;
}

static vault_state_t card_state(char *path, size_t size)
{
    if (!bsp_sd_present()) return VAULT_NO_CARD;
    if (!bsp_sd_mounted() && bsp_sd_mount() != ESP_OK) return VAULT_NO_CARD;
    bsp_spi_lock(portMAX_DELAY);
    bool found = find_file(path, size);
    bsp_spi_unlock();
    return found ? VAULT_NEEDS_PASSWORD : VAULT_NO_FILE;
}

bool vault_card_ready(void)
{
    if (!bsp_sd_present()) return false;
    return bsp_sd_mounted() || bsp_sd_mount() == ESP_OK;
}

char *vault_read_text(const char *name, size_t max)
{
    if (!vault_card_ready()) return NULL;
    char path[300];
    snprintf(path, sizeof path, "%s/%s/%s", BSP_SD_MOUNT_POINT, VAULT_DIR, name);
    char *text = NULL;
    bsp_spi_lock(portMAX_DELAY);
    FILE *f = fopen(path, "rb");
    struct stat st;
    if (f != NULL && fstat(fileno(f), &st) == 0 && st.st_size >= 0 && (size_t)st.st_size <= max) {
        text = malloc((size_t)st.st_size + 1);
        if (text != NULL) {
            if (fread(text, 1, (size_t)st.st_size, f) == (size_t)st.st_size) {
                text[st.st_size] = 0;
            } else {
                free(text);
                text = NULL;
            }
        }
    }
    if (f) fclose(f);
    bsp_spi_unlock();
    return text;
}

// The whole file into PSRAM (it is still encrypted).
static kdbx_status_t read_file(uint8_t **buf, size_t *len)
{
    char path[300];
    if (card_state(path, sizeof path) != VAULT_NEEDS_PASSWORD) return KDBX_ERR_FORMAT;
    kdbx_status_t status = KDBX_OK;
    bsp_spi_lock(portMAX_DELAY);
    FILE *f = fopen(path, "rb");
    struct stat st;
    if (f == NULL || fstat(fileno(f), &st) != 0 || st.st_size <= 0 || st.st_size > (off_t)MAX_FILE_SIZE) {
        status = KDBX_ERR_FORMAT;
    } else {
        *len = (size_t)st.st_size;
        *buf = malloc(*len);
        if (*buf == NULL) {
            status = KDBX_ERR_NOMEM;
        } else if (fread(*buf, 1, *len, f) != *len) {
            free(*buf);
            *buf = NULL;
            status = KDBX_ERR_FORMAT;
        }
    }
    if (f) fclose(f);
    bsp_spi_unlock();
    return status;
}

// Opens the file. `transformed` is reused when the file's KDF parameters
// still match `fingerprint`; otherwise the KDF runs again from `composite`
// and both are updated. *changed says whether they were.
static kdbx_status_t open_file(const uint8_t composite[32], uint8_t fingerprint[32], uint8_t transformed[32],
                               bool *changed)
{
    uint8_t *file = NULL;
    size_t len = 0;
    xSemaphoreTake(s_prep.mux, portMAX_DELAY);
    file = s_prep.file;
    len = s_prep.file_len;
    s_prep.file = NULL;
    xSemaphoreGive(s_prep.mux);
    kdbx_status_t status = file != NULL ? KDBX_OK : read_file(&file, &len);
    if (status != KDBX_OK) return status;
    kdbx_header_t header;
    status = kdbx_parse_header(file, len, &header);
    *changed = false;
    s_kdf_ms = 0;
    if (status == KDBX_OK && memcmp(header.kdf_fingerprint, fingerprint, 32) != 0) {
        int64_t t0 = esp_timer_get_time();
        status = kdbx_transform_key(&header, composite, transformed);
        s_kdf_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
        ESP_LOGI(TAG, "Key derivation (%s, %u KB, %llu rounds) took %u ms",
                 header.kdf == KDBX_KDF_AES ? "AES-KDF" : "Argon2", (unsigned)(header.argon2_memory / 1024),
                 (unsigned long long)header.kdf_rounds, (unsigned)s_kdf_ms);
        nvs_handle_t nvs;
        if (status == KDBX_OK && nvs_open(NVS_NS, NVS_READWRITE, &nvs) == ESP_OK) {
            nvs_set_u32(nvs, KEY_KDF_MS, s_kdf_ms);
            nvs_commit(nvs);
            nvs_close(nvs);
        }
        memcpy(fingerprint, header.kdf_fingerprint, 32);
        *changed = true;
    }
    kdbx_payload_t payload;
    if (status == KDBX_OK) status = kdbx_decrypt(file, len, &header, transformed, &payload);
    free(file);  // Still encrypted: no wipe needed.
    kp_db_t db;
    if (status == KDBX_OK) status = kp_db_parse(&payload, &db);
    if (status == KDBX_OK) {
        take();
        if (s_unlocked) kp_db_free(&s_db);
        s_db = db;
        s_unlocked = true;
        give();
        ESP_LOGI(TAG, "Vault open: %u entries", (unsigned)db.count);
    } else {
        ESP_LOGW(TAG, "Vault not opened: %s", kdbx_status_text(status));
    }
    return status;
}

// ----------------------------------------------------------------- NVS ----

static esp_err_t device_key(nvs_handle_t nvs, uint8_t key[32])
{
    size_t len = 32;
    esp_err_t err = nvs_get_blob(nvs, KEY_DEVICE, key, &len);
    if (err == ESP_OK && len == 32) return ESP_OK;
    esp_fill_random(key, 32);
    err = nvs_set_blob(nvs, KEY_DEVICE, key, 32);
    if (err == ESP_OK) err = nvs_commit(nvs);
    return err;
}

static uint8_t get_fails(nvs_handle_t nvs)
{
    uint8_t fails = 0;
    nvs_get_u8(nvs, KEY_FAILS, &fails);
    return fails;
}

static void set_fails(nvs_handle_t nvs, uint8_t fails)
{
    nvs_set_u8(nvs, KEY_FAILS, fails);
    nvs_commit(nvs);
}

static bool load_record(nvs_handle_t nvs, pin_record_t *rec)
{
    memset(rec, 0, sizeof *rec);
    size_t len = sizeof *rec;
    return nvs_get_blob(nvs, KEY_RECORD, rec, &len) == ESP_OK && pin_record_valid(rec, len);
}

static bool read_record(pin_record_t *rec)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READONLY, &nvs) != ESP_OK) return false;
    const bool ok = load_record(nvs, rec);
    nvs_close(nvs);
    return ok;
}

// Encrypts `secret` into rec (half: with the phones already in it; NULL: PIN only)
// and stores it in place of the old one.
static esp_err_t store_record(pin_record_t *rec, const char *pin, const uint8_t *half, const uint8_t secret[PIN_SECRET])
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    uint8_t dev[32];
    err = device_key(nvs, dev);
    if (err == ESP_OK && !pin_record_seal(rec, dev, pin, half, secret, esp_fill_random)) err = ESP_FAIL;
    kdbx_wipe(dev, sizeof dev);
    if (err == ESP_OK) err = nvs_set_blob(nvs, KEY_RECORD, rec, pin_record_size(rec));
    if (err == ESP_OK) err = nvs_set_u8(nvs, KEY_FAILS, 0);
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

void vault_forget_pin(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READWRITE, &nvs) != ESP_OK) return;
    pin_record_t rec;
    if (load_record(nvs, &rec) && rec.version == PIN_AND_PHONE) nvs_set_u8(nvs, KEY_PHONE_OFF, 1);
    nvs_erase_key(nvs, KEY_RECORD);
    nvs_erase_key(nvs, KEY_FAILS);
    nvs_commit(nvs);
    nvs_close(nvs);
    ESP_LOGI(TAG, "PIN quick unlock erased");
}

// ----------------------------------------------------------- Phone Key ----

static vault_phone_ask_t s_ask;

void vault_on_phone_ask(vault_phone_ask_t ask) { s_ask = ask; }

static vault_pin_result_t phone_result(vault_phone_result_t r)
{
    return r == VAULT_PHONE_NO_KEY ? VAULT_PIN_PHONE_NEW : r == VAULT_PHONE_OLD_APP ? VAULT_PIN_PHONE_APP : VAULT_PIN_NO_PHONE;
}

// The phones' half of the key, from whichever of them answers first.
static vault_pin_result_t ask_half(const pin_record_t *rec, uint8_t half[PHONE_HALF])
{
    vault_phone_question_t q[PIN_PHONES];
    size_t slot[PIN_PHONES], n = 0, which = 0;
    for (size_t i = 0; i < PIN_PHONES; i++) {
        if (rec->phone[i].used != 1) continue;
        memcpy(q[n].id, rec->phone[i].id, PHONE_ID);
        memcpy(q[n].question, rec->phone[i].question, PHONE_ASK);
        slot[n++] = i;
    }
    uint8_t answer[PHONE_ANSWER];
    const vault_phone_result_t r = s_ask != NULL && n > 0 ? s_ask(q, n, false, &which, answer) : VAULT_PHONE_ABSENT;
    vault_pin_result_t out = VAULT_PIN_OK;
    if (r != VAULT_PHONE_OK) out = phone_result(r);
    else if (which >= n || !phone_slot_open(&rec->phone[slot[which]], answer, half)) out = VAULT_PIN_PHONE_NEW;
    kdbx_wipe(answer, sizeof answer);
    return out;
}

static void prepare_task(void *arg)
{
    (void)arg;
    uint8_t *file = NULL;
    size_t len = 0;
    if (read_file(&file, &len) == KDBX_OK) {
        xSemaphoreTake(s_prep.mux, portMAX_DELAY);
        if (!s_prep.drop) {
            free(s_prep.file);
            s_prep.file = file;
            s_prep.file_len = len;
            file = NULL;
        }
        xSemaphoreGive(s_prep.mux);
        free(file);
    }
    pin_record_t rec;
    if (read_record(&rec) && rec.version == PIN_AND_PHONE) {
        uint8_t half[PHONE_HALF] = {0};
        const vault_pin_result_t r = ask_half(&rec, half);
        xSemaphoreTake(s_prep.mux, portMAX_DELAY);
        if (!s_prep.drop) {
            s_prep.asked = true;
            s_prep.result = r;
            memcpy(s_prep.half, half, sizeof half);
            memcpy(s_prep.tag, rec.tag, sizeof s_prep.tag);
        }
        xSemaphoreGive(s_prep.mux);
        kdbx_wipe(half, sizeof half);
    }
    xSemaphoreGive(s_prep.done);
    // Nobody finished typing: forget it.
    for (int ms = 0; ms < PREPARED_MS && !s_prep.drop; ms += 100) vTaskDelay(pdMS_TO_TICKS(100));
    xSemaphoreTake(s_prep.mux, portMAX_DELAY);
    kdbx_wipe(s_prep.half, sizeof s_prep.half);
    s_prep.asked = false;
    free(s_prep.file);
    s_prep.file = NULL;
    s_prep.running = false;
    xSemaphoreGive(s_prep.mux);
    vTaskDelete(NULL);
}

// The task may still be waiting for the phone: it wipes when that is over.
static void drop_prepared(void)
{
    if (s_prep.mux == NULL) return;
    xSemaphoreTake(s_prep.mux, portMAX_DELAY);
    s_prep.drop = true;
    kdbx_wipe(s_prep.half, sizeof s_prep.half);
    s_prep.asked = false;
    free(s_prep.file);
    s_prep.file = NULL;
    xSemaphoreGive(s_prep.mux);
}

void vault_prepare(void)
{
    if (s_unlocked) return;
    xSemaphoreTake(s_prep.mux, portMAX_DELAY);
    if (!s_prep.running) {
        s_prep.drop = s_prep.asked = false;
        xSemaphoreTake(s_prep.done, 0);
        s_prep.running = xTaskCreate(prepare_task, "prepare", 8192, NULL, 4, NULL) == pdPASS;
    }
    xSemaphoreGive(s_prep.mux);
}

// The half got ready while the PIN was typed, or else asked for now.
static vault_pin_result_t get_half(const pin_record_t *rec, uint8_t half[PHONE_HALF])
{
    xSemaphoreTake(s_prep.mux, portMAX_DELAY);
    const bool running = s_prep.running;
    xSemaphoreGive(s_prep.mux);
    // Also when it was dropped meanwhile: only one may ask the phone at a time.
    if (running && xSemaphoreTake(s_prep.done, pdMS_TO_TICKS(15000)) == pdTRUE) xSemaphoreGive(s_prep.done);
    xSemaphoreTake(s_prep.mux, portMAX_DELAY);
    const bool ready = s_prep.asked && memcmp(s_prep.tag, rec->tag, sizeof s_prep.tag) == 0;
    const vault_pin_result_t r = s_prep.result;
    if (ready) memcpy(half, s_prep.half, PHONE_HALF);
    kdbx_wipe(s_prep.half, sizeof s_prep.half);
    s_prep.asked = false;
    xSemaphoreGive(s_prep.mux);
    return ready ? r : ask_half(rec, half);
}

// Opens the PIN record: the phone first (without it no PIN is checked and no try
// counted), then the PIN. On VAULT_PIN_OK rec, half (version 3) and secret are filled.
static vault_pin_result_t open_record(const char *pin, pin_record_t *rec, uint8_t half[PHONE_HALF],
                                      uint8_t secret[PIN_SECRET], int *tries_left)
{
    *tries_left = 0;
    memset(half, 0, PHONE_HALF);
    memset(secret, 0, PIN_SECRET);
    if (!read_record(rec)) return VAULT_PIN_ERASED;
    const bool phone = rec->version == PIN_AND_PHONE;
    if (phone) {
        const vault_pin_result_t r = get_half(rec, half);
        if (r != VAULT_PIN_OK) return r;
    }
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READWRITE, &nvs) != ESP_OK) {
        kdbx_wipe(half, PHONE_HALF);
        return VAULT_PIN_ERASED;
    }
    // Count the try before checking it, so pulling the power mid-check
    // doesn't give a free try.
    const uint8_t fails = (uint8_t)(get_fails(nvs) + 1);
    set_fails(nvs, fails);
    uint8_t dev[32];
    const bool ok = device_key(nvs, dev) == ESP_OK && pin_record_open(rec, dev, pin, phone ? half : NULL, secret);
    kdbx_wipe(dev, sizeof dev);
    if (ok) set_fails(nvs, 0);
    nvs_close(nvs);
    if (ok) return VAULT_PIN_OK;
    kdbx_wipe(half, PHONE_HALF);
    if (fails >= VAULT_PIN_TRIES) {
        vault_forget_pin();
        ESP_LOGW(TAG, "Too many wrong PINs");
        return VAULT_PIN_ERASED;
    }
    *tries_left = VAULT_PIN_TRIES - fails;
    return VAULT_PIN_WRONG;
}

int vault_phones(uint8_t id[VAULT_PHONES_MAX][7])
{
    pin_record_t rec;
    int n = 0;
    if (!read_record(&rec) || rec.version != PIN_AND_PHONE) return 0;
    for (size_t i = 0; i < PIN_PHONES; i++) {
        if (rec.phone[i].used != 1) continue;
        if (id != NULL) memcpy(id[n], rec.phone[i].id, PHONE_ID);
        n++;
    }
    return n;
}

vault_pin_result_t vault_phone_add(const char *pin, const uint8_t id[7], int *tries_left)
{
    pin_record_t rec;
    uint8_t half[PHONE_HALF], secret[PIN_SECRET], answer[2][PHONE_ANSWER] = {{0}};
    vault_pin_result_t r = open_record(pin, &rec, half, secret, tries_left);
    phone_slot_t *slot = NULL;
    if (r == VAULT_PIN_OK) {
        if (rec.version != PIN_AND_PHONE) {
            memset(rec.phone, 0, sizeof rec.phone);
            esp_fill_random(half, sizeof half);
        }
        for (size_t i = 0; i < PIN_PHONES; i++) {
            if (rec.phone[i].used == 1 && memcmp(rec.phone[i].id, id, PHONE_ID) == 0) slot = &rec.phone[i];
        }
        for (size_t i = 0; i < PIN_PHONES && slot == NULL; i++) {
            if (rec.phone[i].used != 1) slot = &rec.phone[i];
        }
        if (slot == NULL) r = VAULT_PIN_FAILED;
    }
    if (r == VAULT_PIN_OK) {
        memcpy(slot->id, id, PHONE_ID);
        esp_fill_random(slot->question, sizeof slot->question);
        vault_phone_question_t q;
        memcpy(q.id, slot->id, PHONE_ID);
        memcpy(q.question, slot->question, PHONE_ASK);
        // Twice, the second time as an unlock does it: it has to say the same again.
        for (int i = 0; i < 2 && r == VAULT_PIN_OK; i++) {
            size_t which;
            const vault_phone_result_t a = s_ask != NULL ? s_ask(&q, 1, i == 0, &which, answer[i]) : VAULT_PHONE_ABSENT;
            if (a != VAULT_PHONE_OK) r = phone_result(a);
        }
        if (r == VAULT_PIN_OK && memcmp(answer[0], answer[1], PHONE_ANSWER) != 0) r = VAULT_PIN_FAILED;
    }
    if (r == VAULT_PIN_OK && (!phone_slot_seal(slot, answer[0], half, esp_fill_random) ||
                              store_record(&rec, pin, half, secret) != ESP_OK)) {
        r = VAULT_PIN_FAILED;
    }
    kdbx_wipe(half, sizeof half);
    kdbx_wipe(secret, sizeof secret);
    kdbx_wipe(answer, sizeof answer);
    if (r == VAULT_PIN_OK) ESP_LOGI(TAG, "Phone Key: a phone was added");
    return r;
}

vault_pin_result_t vault_phone_off(const char *pin, int *tries_left)
{
    pin_record_t rec;
    uint8_t half[PHONE_HALF], secret[PIN_SECRET];
    vault_pin_result_t r = open_record(pin, &rec, half, secret, tries_left);
    if (r == VAULT_PIN_OK && store_record(&rec, pin, NULL, secret) != ESP_OK) r = VAULT_PIN_FAILED;
    kdbx_wipe(half, sizeof half);
    kdbx_wipe(secret, sizeof secret);
    if (r == VAULT_PIN_OK) ESP_LOGI(TAG, "Phone Key: turned off");
    return r;
}

bool vault_phone_went_off(void)
{
    nvs_handle_t nvs;
    uint8_t off = 0;
    if (nvs_open(NVS_NS, NVS_READWRITE, &nvs) != ESP_OK) return false;
    if (nvs_get_u8(nvs, KEY_PHONE_OFF, &off) == ESP_OK) {
        nvs_erase_key(nvs, KEY_PHONE_OFF);
        nvs_commit(nvs);
    }
    nvs_close(nvs);
    return off == 1;
}

// ----------------------------------------------------------------- API ----

vault_state_t vault_probe(void)
{
    char path[300];
    vault_state_t state = card_state(path, sizeof path);
    pin_record_t rec;
    if (state == VAULT_NEEDS_PASSWORD && read_record(&rec)) state = VAULT_HAS_PIN;
    return state;
}

kdbx_status_t vault_unlock_password(const char *password)
{
    uint8_t composite[32], fingerprint[32] = {0}, transformed[32];
    kdbx_composite_key(password, composite);
    bool changed = false;
    kdbx_status_t status = open_file(composite, fingerprint, transformed, &changed);
    take();
    if (status == KDBX_OK) {
        memcpy(s_pending_composite, composite, 32);
        memcpy(s_pending_fingerprint, fingerprint, 32);
        memcpy(s_pending_transformed, transformed, 32);
        s_pending = true;
    }
    give();
    kdbx_wipe(composite, sizeof composite);
    kdbx_wipe(transformed, sizeof transformed);
    return status;
}

void vault_keep_pin(void)
{
    take();
    kdbx_wipe(s_pending_composite, sizeof s_pending_composite);
    kdbx_wipe(s_pending_fingerprint, sizeof s_pending_fingerprint);
    kdbx_wipe(s_pending_transformed, sizeof s_pending_transformed);
    s_pending = false;
    give();
}

esp_err_t vault_set_pin(const char *pin)
{
    take();
    if (!s_pending) {
        give();
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t secret[96];
    memcpy(secret, s_pending_composite, 32);
    memcpy(secret + 32, s_pending_fingerprint, 32);
    memcpy(secret + 64, s_pending_transformed, 32);
    kdbx_wipe(s_pending_composite, sizeof s_pending_composite);
    kdbx_wipe(s_pending_fingerprint, sizeof s_pending_fingerprint);
    kdbx_wipe(s_pending_transformed, sizeof s_pending_transformed);
    s_pending = false;
    give();
    pin_record_t rec = {0};
    esp_err_t err = store_record(&rec, pin, NULL, secret);
    kdbx_wipe(secret, sizeof secret);
    ESP_LOGI(TAG, "PIN quick unlock %s", err == ESP_OK ? "stored" : "not stored");
    return err;
}

vault_pin_result_t vault_unlock_pin(const char *pin, int *tries_left, kdbx_status_t *status)
{
    *status = KDBX_OK;
    pin_record_t rec;
    uint8_t half[PHONE_HALF], secret[PIN_SECRET];
    const int64_t t0 = esp_timer_get_time();
    const vault_pin_result_t r = open_record(pin, &rec, half, secret, tries_left);
    if (r != VAULT_PIN_OK) {
        drop_prepared();
        return r;
    }
    const int64_t t1 = esp_timer_get_time();
    bool changed = false;
    *status = open_file(secret, secret + 32, secret + 64, &changed);
    drop_prepared();
    ESP_LOGI(TAG, "unlock: key %u ms, file %u ms", (unsigned)((t1 - t0) / 1000),
             (unsigned)((esp_timer_get_time() - t1) / 1000));
    if (*status == KDBX_OK && changed) {
        // New KDF salt in the file: keep the new key.
        store_record(&rec, pin, rec.version == PIN_AND_PHONE ? half : NULL, secret);
    } else if (*status == KDBX_ERR_KEY) {
        vault_forget_pin();  // The master password changed: ask for it again.
    }
    kdbx_wipe(half, sizeof half);
    kdbx_wipe(secret, sizeof secret);
    return *status == KDBX_OK ? VAULT_PIN_OK : VAULT_PIN_FILE_ERROR;
}

uint32_t vault_last_kdf_ms(void)
{
    return s_kdf_ms;
}

uint32_t vault_full_unlock_ms(void)
{
    uint32_t ms = 0;
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READONLY, &nvs) == ESP_OK) {
        nvs_get_u32(nvs, KEY_KDF_MS, &ms);
        nvs_close(nvs);
    }
    return ms;
}

bool vault_is_unlocked(void)
{
    return s_unlocked;
}

size_t vault_entry_count(void)
{
    return s_unlocked ? s_db.count : 0;
}

const kp_entry_t *vault_entry(size_t index)
{
    return s_unlocked && index < s_db.count ? &s_db.entries[index] : NULL;
}

const char *vault_name(void)
{
    return s_unlocked ? s_db.name : "";
}

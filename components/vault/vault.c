// Sticky Vault - the vault: KeePass file on the SD card + PIN quick unlock.
// See vault.h. Never logs passwords, PINs, keys or entry contents.
#include "vault.h"

#include <dirent.h>
#include <stddef.h>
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
#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/pkcs5.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "pin_stretch.h"
#include "esp_efuse.h"
#include "esp_hmac.h"

static const char *TAG = "vault";

#define NVS_NS        "vault"
#define KEY_DEVICE    "devkey"
#define KEY_RECORD    "pin"
#define KEY_FAILS     "fails"
#define KEY_KDF_MS    "kdfms"   // Last key derivation time (not secret).
#define KEY_CHIP      "chipkey" // The chip's key slot this Sticky uses for the PIN, 0 to 5.
#define PIN_CHECK_MS  500       // How long a PIN check takes with the chip's key.
#define PBKDF2_ROUNDS 4096
#define MAX_FILE_SIZE (8u * 1024u * 1024u)

// PIN quick-unlock record, stored in NVS. The secret part (composite key,
// KDF fingerprint, transformed key) is AES-256-GCM encrypted with
// HMAC-SHA256(device key, PBKDF2-SHA256(PIN, salt)).
typedef struct {
    uint8_t version;
    uint8_t salt[16];
    uint8_t iv[12];
    uint8_t secret[96];
    uint8_t tag[16];
    uint8_t rounds[4];  // Version 2 only (little-endian): see pin_stretch.h.
} pin_record_t;

// Version 2: PBKDF2's result also goes through the chip's own key many times
// before the HMAC above, so a copy of the flash can't be used to guess the PIN.
#define RECORD_V1 1
#define RECORD_V2 2
#define RECORD_V1_SIZE offsetof(pin_record_t, rounds)

static SemaphoreHandle_t s_mux;
static kp_db_t s_db;
static bool s_unlocked;
static uint8_t s_pending_composite[32];  // Between a password unlock and vault_set_pin.
static uint8_t s_pending_fingerprint[32];
static uint8_t s_pending_transformed[32];
static bool s_pending;
static uint32_t s_kdf_ms;  // How long the last key derivation took (0 = reused).

static void take(void) { xSemaphoreTakeRecursive(s_mux, portMAX_DELAY); }
static void give(void) { xSemaphoreGiveRecursive(s_mux); }

void vault_lock(void)
{
    if (s_mux) take();
    if (s_unlocked) kp_db_free(&s_db);
    s_unlocked = false;
    kdbx_wipe(s_pending_composite, sizeof s_pending_composite);
    kdbx_wipe(s_pending_fingerprint, sizeof s_pending_fingerprint);
    kdbx_wipe(s_pending_transformed, sizeof s_pending_transformed);
    s_pending = false;
    if (s_mux) give();
}

esp_err_t vault_init(void)
{
    s_mux = xSemaphoreCreateRecursiveMutex();
    if (s_mux == NULL) return ESP_ERR_NO_MEM;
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
    kdbx_status_t status = read_file(&file, &len);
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

// The chip's key slot for the PIN, or -1. Nothing in the firmware sets one up
// yet: that is permanent and needs the owner's yes (docs/PRODUCTION.md).
static int chip_slot(nvs_handle_t nvs)
{
    uint8_t slot = 0;
    if (nvs_get_u8(nvs, KEY_CHIP, &slot) != ESP_OK || slot > 5) return -1;
    const esp_efuse_block_t block = (esp_efuse_block_t)(EFUSE_BLK_KEY0 + slot);
    // Only a key for this use that software can't read out.
    if (esp_efuse_get_key_purpose(block) != ESP_EFUSE_KEY_PURPOSE_HMAC_UP || !esp_efuse_get_key_dis_read(block)) return -1;
    return slot;
}

static bool chip_hmac(void *ctx, const uint8_t in[32], uint8_t out[32])
{
    return esp_hmac_calculate((hmac_key_id_t)*(const int *)ctx, in, 32, out) == ESP_OK;
}

// rounds 0: without the chip's key (version 1).
static esp_err_t wrap_key(nvs_handle_t nvs, const char *pin, const uint8_t salt[16], uint32_t rounds, uint8_t key[32])
{
    uint8_t dev[32], stretched[32];
    esp_err_t err = device_key(nvs, dev);
    int rc = err == ESP_OK ? mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, (const uint8_t *)pin, strlen(pin),
                                                            salt, 16, PBKDF2_ROUNDS, 32, stretched)
                           : -1;
    if (rc == 0 && rounds > 0) {
        int slot = chip_slot(nvs);
        if (slot < 0 || !pin_stretch(chip_hmac, &slot, stretched, rounds, stretched)) rc = -1;
    }
    if (rc == 0) {
        rc = mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), dev, 32, stretched, 32, key);
    }
    kdbx_wipe(dev, sizeof dev);
    kdbx_wipe(stretched, sizeof stretched);
    return rc == 0 ? ESP_OK : ESP_FAIL;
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

static bool have_record(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READONLY, &nvs) != ESP_OK) return false;
    size_t len = 0;
    bool ok = nvs_get_blob(nvs, KEY_RECORD, NULL, &len) == ESP_OK && (len == RECORD_V1_SIZE || len == sizeof(pin_record_t));
    nvs_close(nvs);
    return ok;
}

static esp_err_t store_record(const char *pin, const uint8_t secret[96])
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    pin_record_t rec = {.version = RECORD_V1};
    uint32_t rounds = 0;
    int slot = chip_slot(nvs);
    if (slot >= 0) {
        uint8_t x[32] = {0};
        const int64_t t0 = esp_timer_get_time();
        if (pin_stretch(chip_hmac, &slot, x, PIN_ROUNDS_MIN, x)) {
            rounds = pin_rounds_for(PIN_ROUNDS_MIN, (uint64_t)(esp_timer_get_time() - t0), PIN_CHECK_MS);
            rec.version = RECORD_V2;
            for (int i = 0; i < 4; i++) rec.rounds[i] = (uint8_t)(rounds >> (8 * i));
        }
    }
    esp_fill_random(rec.salt, sizeof rec.salt);
    esp_fill_random(rec.iv, sizeof rec.iv);
    uint8_t key[32];
    err = wrap_key(nvs, pin, rec.salt, rounds, key);
    if (err == ESP_OK) {
        mbedtls_gcm_context gcm;
        mbedtls_gcm_init(&gcm);
        int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
        if (rc == 0) {
            rc = mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, 96, rec.iv, sizeof rec.iv, &rec.version, 1,
                                           secret, rec.secret, sizeof rec.tag, rec.tag);
        }
        mbedtls_gcm_free(&gcm);
        err = rc == 0 ? ESP_OK : ESP_FAIL;
    }
    kdbx_wipe(key, sizeof key);
    if (err == ESP_OK) err = nvs_set_blob(nvs, KEY_RECORD, &rec, rec.version == RECORD_V2 ? sizeof rec : RECORD_V1_SIZE);
    if (err == ESP_OK) err = nvs_set_u8(nvs, KEY_FAILS, 0);
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

void vault_forget_pin(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READWRITE, &nvs) != ESP_OK) return;
    nvs_erase_key(nvs, KEY_RECORD);
    nvs_erase_key(nvs, KEY_FAILS);
    nvs_commit(nvs);
    nvs_close(nvs);
    ESP_LOGI(TAG, "PIN quick unlock erased");
}

// ----------------------------------------------------------------- API ----

vault_state_t vault_probe(void)
{
    char path[300];
    vault_state_t state = card_state(path, sizeof path);
    if (state == VAULT_NEEDS_PASSWORD && have_record()) state = VAULT_HAS_PIN;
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
    esp_err_t err = store_record(pin, secret);
    kdbx_wipe(secret, sizeof secret);
    ESP_LOGI(TAG, "PIN quick unlock %s", err == ESP_OK ? "stored" : "not stored");
    return err;
}

vault_pin_result_t vault_unlock_pin(const char *pin, int *tries_left, kdbx_status_t *status)
{
    *tries_left = 0;
    *status = KDBX_OK;
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READWRITE, &nvs) != ESP_OK) return VAULT_PIN_ERASED;
    pin_record_t rec;
    size_t len = sizeof rec;
    if (nvs_get_blob(nvs, KEY_RECORD, &rec, &len) != ESP_OK ||
        !((len == RECORD_V1_SIZE && rec.version == RECORD_V1) || (len == sizeof rec && rec.version == RECORD_V2))) {
        nvs_close(nvs);
        return VAULT_PIN_ERASED;
    }
    uint32_t rounds = 0;
    if (rec.version == RECORD_V2) {
        for (int i = 0; i < 4; i++) rounds |= (uint32_t)rec.rounds[i] << (8 * i);
        if (rounds == 0) rounds = 1;  // damaged: refused by pin_stretch, never the way without the chip
    }
    // Count the try before checking it, so pulling the power mid-check
    // doesn't give a free try.
    uint8_t fails = (uint8_t)(get_fails(nvs) + 1);
    set_fails(nvs, fails);

    uint8_t key[32], secret[96];
    int rc = wrap_key(nvs, pin, rec.salt, rounds, key) == ESP_OK ? 0 : -1;
    if (rc == 0) {
        mbedtls_gcm_context gcm;
        mbedtls_gcm_init(&gcm);
        rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
        if (rc == 0) {
            rc = mbedtls_gcm_auth_decrypt(&gcm, 96, rec.iv, sizeof rec.iv, &rec.version, 1, rec.tag, sizeof rec.tag,
                                          rec.secret, secret);
        }
        mbedtls_gcm_free(&gcm);
    }
    kdbx_wipe(key, sizeof key);
    if (rc != 0) {
        kdbx_wipe(secret, sizeof secret);
        nvs_close(nvs);
        if (fails >= VAULT_PIN_TRIES) {
            vault_forget_pin();
            ESP_LOGW(TAG, "Too many wrong PINs");
            return VAULT_PIN_ERASED;
        }
        *tries_left = VAULT_PIN_TRIES - fails;
        return VAULT_PIN_WRONG;
    }
    set_fails(nvs, 0);
    nvs_close(nvs);

    bool changed = false;
    *status = open_file(secret, secret + 32, secret + 64, &changed);
    if (*status == KDBX_OK && changed) {
        store_record(pin, secret);  // New KDF salt in the file: keep the new key.
    } else if (*status == KDBX_ERR_KEY) {
        vault_forget_pin();  // The master password changed: ask for it again.
    }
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

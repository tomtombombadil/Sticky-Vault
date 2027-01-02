#include "code_box.h"

#include <string.h>

#include "mbedtls/gcm.h"
#include "mbedtls/md.h"

// 0 "SVCB", 4 version, 5 kdf, 6 salt length, 7 lanes, 8 rounds (8), 16 memory (8),
// 24 argon2 version (4), 28 salt (32), 60 zero (4), 64 iv (12), 76 tag (16).
// Everything before the tag is checked with the contents.
#define AT_IV  64
#define AT_TAG 76
static const uint8_t k_magic[5] = {'S', 'V', 'C', 'B', 1};

static void put(uint8_t *p, uint64_t v, int n)
{
    for (int i = 0; i < n; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static uint64_t get(const uint8_t *p, int n)
{
    uint64_t v = 0;
    for (int i = 0; i < n; i++) v |= (uint64_t)p[i] << (8 * i);
    return v;
}

bool code_box_key(const uint8_t transformed[32], uint8_t key[CODE_BOX_KEY])
{
    static const char use[] = "Sticky Vault scanned codes 1";
    return mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), transformed, 32, (const uint8_t *)use,
                           sizeof use - 1, key) == 0;
}

bool code_box_seal(uint8_t *out, const kdbx_header_t *kdf, const uint8_t key[CODE_BOX_KEY], const char *text, size_t n,
                   code_box_random_t fill)
{
    if (n > CODE_BOX_MAX || kdf->kdf_salt_len > sizeof kdf->kdf_salt || kdf->argon2_lanes > 255) return false;
    memset(out, 0, CODE_BOX_HEADER);
    memcpy(out, k_magic, sizeof k_magic);
    out[5] = (uint8_t)kdf->kdf;
    out[6] = (uint8_t)kdf->kdf_salt_len;
    out[7] = (uint8_t)kdf->argon2_lanes;
    put(out + 8, kdf->kdf_rounds, 8);
    put(out + 16, kdf->argon2_memory, 8);
    put(out + 24, kdf->argon2_version, 4);
    memcpy(out + 28, kdf->kdf_salt, kdf->kdf_salt_len);
    fill(out + AT_IV, 12);
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    const bool ok = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256) == 0 &&
                    mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, n, out + AT_IV, 12, out, AT_TAG,
                                              (const uint8_t *)text, out + CODE_BOX_HEADER, 16, out + AT_TAG) == 0;
    mbedtls_gcm_free(&gcm);
    return ok;
}

bool code_box_kdf(const uint8_t *box, size_t len, kdbx_header_t *kdf)
{
    memset(kdf, 0, sizeof *kdf);
    if (len < CODE_BOX_HEADER || len > CODE_BOX_HEADER + CODE_BOX_MAX || memcmp(box, k_magic, sizeof k_magic) != 0) {
        return false;
    }
    if (box[5] > KDBX_KDF_ARGON2ID || box[6] > sizeof kdf->kdf_salt) return false;
    kdf->kdf = (kdbx_kdf_t)box[5];
    kdf->kdf_salt_len = box[6];
    kdf->argon2_lanes = box[7];
    kdf->kdf_rounds = get(box + 8, 8);
    kdf->argon2_memory = get(box + 16, 8);
    kdf->argon2_version = (uint32_t)get(box + 24, 4);
    memcpy(kdf->kdf_salt, box + 28, kdf->kdf_salt_len);
    // The same limits as for a KeePass file (kdbx.c).
    if (kdf->kdf == KDBX_KDF_AES) return kdf->kdf_salt_len == 32;
    return kdf->argon2_memory <= KDBX_MAX_ARGON2_MEMORY && kdf->kdf_salt_len >= 8 && kdf->argon2_lanes >= 1 &&
           kdf->argon2_lanes <= 16 && kdf->kdf_rounds >= 1 && kdf->kdf_rounds <= 0xFFFFFFFFu &&
           kdf->argon2_memory >= 8u * 1024u * kdf->argon2_lanes;
}

bool code_box_same_kdf(const kdbx_header_t *a, const kdbx_header_t *b)
{
    return a->kdf == b->kdf && a->kdf_salt_len == b->kdf_salt_len &&
           memcmp(a->kdf_salt, b->kdf_salt, a->kdf_salt_len) == 0 && a->kdf_rounds == b->kdf_rounds &&
           a->argon2_memory == b->argon2_memory && a->argon2_lanes == b->argon2_lanes &&
           a->argon2_version == b->argon2_version;
}

bool code_box_open(const uint8_t *box, size_t len, const uint8_t key[CODE_BOX_KEY], char *text)
{
    kdbx_header_t kdf;
    if (!code_box_kdf(box, len, &kdf)) return false;
    const size_t n = len - CODE_BOX_HEADER;
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    const bool ok = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256) == 0 &&
                    mbedtls_gcm_auth_decrypt(&gcm, n, box + AT_IV, 12, box, AT_TAG, box + AT_TAG, 16,
                                             box + CODE_BOX_HEADER, (uint8_t *)text) == 0;
    mbedtls_gcm_free(&gcm);
    if (!ok) kdbx_wipe(text, n);
    text[ok ? n : 0] = 0;
    return ok;
}

#define NAME_AT (5 + 2 * CODE_BOX_ID + 1)

bool code_box_is_name(const char *line)
{
    return strncmp(line, "name:", 5) == 0;
}

static void name_start(char start[NAME_AT + 1], const uint8_t id[CODE_BOX_ID])
{
    static const char hex[] = "0123456789abcdef";
    memcpy(start, "name:", 5);
    for (int i = 0; i < CODE_BOX_ID; i++) {
        start[5 + 2 * i] = hex[id[i] >> 4];
        start[6 + 2 * i] = hex[id[i] & 15];
    }
    start[NAME_AT - 1] = ':';
    start[NAME_AT] = 0;
}

const char *code_box_name(const char *text, size_t len, const uint8_t id[CODE_BOX_ID])
{
    char start[NAME_AT + 1];
    name_start(start, id);
    for (size_t at = 0; at < len; at += strlen(text + at) + 1) {
        if (strncmp(text + at, start, NAME_AT) == 0) return text + at + NAME_AT;
    }
    return NULL;
}

size_t code_box_set_name(char *out, size_t cap, const char *text, size_t len, const uint8_t id[CODE_BOX_ID],
                         const char *name)
{
    char start[NAME_AT + 1];
    size_t used = 0;
    name_start(start, id);
    for (size_t at = 0; at < len;) {
        const size_t n = strlen(text + at) + 1;
        if (strncmp(text + at, start, NAME_AT) != 0) {
            if (n > cap - used) return SIZE_MAX;
            memcpy(out + used, text + at, n);
            used += n;
        }
        at += n;
    }
    if (name[0] == 0) return used;
    const size_t n = strlen(name) + 1;
    if (NAME_AT + n > cap - used) return SIZE_MAX;
    memcpy(out + used, start, NAME_AT);
    memcpy(out + used + NAME_AT, name, n);
    return used + NAME_AT + n;
}

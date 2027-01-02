#include "pin_record.h"

#include <string.h>

#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/pkcs5.h"
#include "mbedtls/platform_util.h"

#define PBKDF2_ROUNDS 4096

size_t pin_record_size(const pin_record_t *r)
{
    return r->version == PIN_AND_KEY ? sizeof *r : r->version == PIN_AND_PHONE ? PIN_PHONE_SIZE : PIN_ONLY_SIZE;
}

bool pin_record_split(const pin_record_t *r)
{
    return r->version == PIN_AND_PHONE || r->version == PIN_AND_KEY;
}

bool pin_record_valid(const pin_record_t *r, size_t len)
{
    return len >= 1 && (r->version == PIN_ONLY || pin_record_split(r)) && len == pin_record_size(r);
}

static bool hmac(const uint8_t key[32], const uint8_t *in, size_t n, uint8_t out[32])
{
    return mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, 32, in, n, out) == 0;
}

static bool record_key(const uint8_t device[32], const char *pin, const uint8_t salt[16], const uint8_t *half,
                       uint8_t key[32])
{
    uint8_t in[32 + PHONE_HALF];
    bool ok = mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, (const uint8_t *)pin, strlen(pin), salt, 16,
                                            PBKDF2_ROUNDS, 32, in) == 0;
    if (half != NULL) memcpy(in + 32, half, PHONE_HALF);
    ok = ok && hmac(device, in, half != NULL ? sizeof in : 32, key);
    mbedtls_platform_zeroize(in, sizeof in);
    return ok;
}

static bool seal(const uint8_t key[32], const uint8_t iv[12], const uint8_t *aad, size_t aad_len, const uint8_t *in,
                 size_t n, uint8_t *out, uint8_t tag[16])
{
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    const bool ok = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256) == 0 &&
                    mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, n, iv, 12, aad, aad_len, in, out, 16, tag) == 0;
    mbedtls_gcm_free(&gcm);
    return ok;
}

static bool open(const uint8_t key[32], const uint8_t iv[12], const uint8_t *aad, size_t aad_len, const uint8_t *in,
                 size_t n, uint8_t *out, const uint8_t tag[16])
{
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    const bool ok = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256) == 0 &&
                    mbedtls_gcm_auth_decrypt(&gcm, n, iv, 12, aad, aad_len, tag, 16, in, out) == 0;
    mbedtls_gcm_free(&gcm);
    if (!ok) mbedtls_platform_zeroize(out, n);
    return ok;
}

bool pin_record_seal(pin_record_t *r, const uint8_t device[32], const char *pin, const uint8_t *half,
                     const uint8_t secret[PIN_SECRET], fill_random_t fill)
{
    bool keys = false;
    for (size_t i = 0; i < PIN_KEYS; i++) keys = keys || r->key[i].used == 1;
    r->version = half == NULL ? PIN_ONLY : keys ? PIN_AND_KEY : PIN_AND_PHONE;
    if (half == NULL) memset(r->phone, 0, sizeof r->phone);
    if (half == NULL || !keys) memset(r->key, 0, sizeof r->key);
    fill(r->salt, sizeof r->salt);
    fill(r->iv, sizeof r->iv);
    uint8_t key[32];
    const bool ok = record_key(device, pin, r->salt, half, key) &&
                    seal(key, r->iv, &r->version, 1, secret, PIN_SECRET, r->secret, r->tag);
    mbedtls_platform_zeroize(key, sizeof key);
    return ok;
}

bool pin_record_open(const pin_record_t *r, const uint8_t device[32], const char *pin, const uint8_t *half,
                     uint8_t secret[PIN_SECRET])
{
    uint8_t key[32];
    memset(secret, 0, PIN_SECRET);
    const bool ok = pin_record_split(r) == (half != NULL) && record_key(device, pin, r->salt, half, key) &&
                    open(key, r->iv, &r->version, 1, r->secret, PIN_SECRET, secret, r->tag);
    mbedtls_platform_zeroize(key, sizeof key);
    return ok;
}

static bool slot_key(const uint8_t answer[PHONE_ANSWER], uint8_t key[32])
{
    static const char use[] = "Sticky Vault phone slot 1";
    uint8_t k[32] = {0};
    memcpy(k, answer, PHONE_ANSWER);
    const bool ok = hmac(k, (const uint8_t *)use, sizeof use - 1, key);
    mbedtls_platform_zeroize(k, sizeof k);
    return ok;
}

// The slot's first bytes (used, id, question) are checked with it.
#define SLOT_AAD offsetof(phone_slot_t, iv)

bool phone_slot_seal(phone_slot_t *s, const uint8_t answer[PHONE_ANSWER], const uint8_t half[PHONE_HALF],
                     fill_random_t fill)
{
    uint8_t key[32];
    s->used = 1;
    fill(s->iv, sizeof s->iv);
    const bool ok = slot_key(answer, key) && seal(key, s->iv, &s->used, SLOT_AAD, half, PHONE_HALF, s->half, s->tag);
    mbedtls_platform_zeroize(key, sizeof key);
    return ok;
}

bool phone_slot_open(const phone_slot_t *s, const uint8_t answer[PHONE_ANSWER], uint8_t half[PHONE_HALF])
{
    uint8_t key[32];
    memset(half, 0, PHONE_HALF);
    const bool ok = s->used == 1 && slot_key(answer, key) &&
                    open(key, s->iv, &s->used, SLOT_AAD, s->half, PHONE_HALF, half, s->tag);
    mbedtls_platform_zeroize(key, sizeof key);
    return ok;
}

static bool key_slot_key(const uint8_t answer[KEY_ANSWER], uint8_t key[32])
{
    static const char use[] = "Sticky Vault security key slot 1";
    return hmac(answer, (const uint8_t *)use, sizeof use - 1, key);
}

// The slot's first bytes (used, the credential, the salt) are checked with it.
#define KEY_AAD offsetof(key_slot_t, iv)

bool key_slot_seal(key_slot_t *s, const uint8_t *cred, size_t cred_len, const uint8_t salt[KEY_SALT],
                   const uint8_t answer[KEY_ANSWER], const uint8_t half[PHONE_HALF], fill_random_t fill)
{
    if (cred_len == 0 || cred_len > KEY_CRED_MAX) return false;
    uint8_t key[32];
    key_slot_t n = {.used = 1, .cred_len = (uint8_t)cred_len};
    memcpy(n.cred, cred, cred_len);
    memcpy(n.salt, salt, KEY_SALT);
    fill(n.iv, sizeof n.iv);
    const bool ok = key_slot_key(answer, key) && seal(key, n.iv, &n.used, KEY_AAD, half, PHONE_HALF, n.half, n.tag);
    mbedtls_platform_zeroize(key, sizeof key);
    if (ok) *s = n;
    return ok;
}

bool key_slot_open(const key_slot_t *s, const uint8_t answer[KEY_ANSWER], uint8_t half[PHONE_HALF])
{
    uint8_t key[32];
    memset(half, 0, PHONE_HALF);
    const bool ok = s->used == 1 && key_slot_key(answer, key) &&
                    open(key, s->iv, &s->used, KEY_AAD, s->half, PHONE_HALF, half, s->tag);
    mbedtls_platform_zeroize(key, sizeof key);
    return ok;
}

bool key_slot_next(key_slot_t *s, const uint8_t salt[KEY_SALT], const uint8_t answer[KEY_ANSWER],
                   const uint8_t half[PHONE_HALF], fill_random_t fill)
{
    uint8_t cred[KEY_CRED_MAX];
    memcpy(cred, s->cred, sizeof cred);
    return s->used == 1 && key_slot_seal(s, cred, s->cred_len, salt, answer, half, fill);
}

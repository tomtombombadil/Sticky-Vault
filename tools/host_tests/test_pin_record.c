// The PIN record, with and without a phone, and the cleaner for deleted records.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/pkcs5.h"
#include "nvs_scrub.h"
#include "pin_record.h"

#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static void fill(void *buf, size_t n) { for (size_t i = 0; i < n; i++) ((uint8_t *)buf)[i] = (uint8_t)rand(); }

// The record as versions up to 0.27.0 wrote it, step by step: an update must not ask for
// the master password again.
static void old_record(pin_record_t *r, const uint8_t dev[32], const char *pin, const uint8_t secret[96])
{
    uint8_t stretched[32], key[32];
    memset(r, 0, sizeof *r);
    r->version = 1;
    fill(r->salt, 16);
    fill(r->iv, 12);
    CHECK(mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, (const uint8_t *)pin, strlen(pin), r->salt, 16, 4096, 32, stretched) == 0);
    CHECK(mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), dev, 32, stretched, 32, key) == 0);
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    CHECK(mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, key, 256) == 0);
    CHECK(mbedtls_gcm_crypt_and_tag(&g, MBEDTLS_GCM_ENCRYPT, 96, r->iv, 12, &r->version, 1, secret, r->secret, 16, r->tag) == 0);
    mbedtls_gcm_free(&g);
}

static bool contains(const void *hay, size_t n, const void *needle, size_t m)
{
    for (size_t i = 0; i + m <= n; i++) if (memcmp((const uint8_t *)hay + i, needle, m) == 0) return true;
    return false;
}

static void records(void)
{
    uint8_t dev[32], secret[96], out[96], half[32], got[32], a[16], b[16], zero[96] = {0};
    pin_record_t r, c;
    fill(dev, 32); fill(secret, 96); fill(half, 32); fill(a, 16); fill(b, 16);

    CHECK(PIN_ONLY_SIZE == 141);  // what is in everyone's Sticky now
    old_record(&r, dev, "4711", secret);
    CHECK(pin_record_valid(&r, 141) && !pin_record_valid(&r, 140) && !pin_record_valid(&r, sizeof r));
    CHECK(PIN_PHONE_SIZE == 477);  // and with phones
    CHECK(pin_record_open(&r, dev, "4711", NULL, out) && memcmp(out, secret, 96) == 0);
    CHECK(!pin_record_open(&r, dev, "4712", NULL, out) && memcmp(out, zero, 96) == 0);

    // With two phones: either opens it, with the right PIN only.
    memset(&r, 0, sizeof r);
    for (int i = 0; i < 2; i++) {
        fill(r.phone[i].id, PHONE_ID);
        fill(r.phone[i].question, PHONE_ASK);
        CHECK(phone_slot_seal(&r.phone[i], i ? b : a, half, fill));
    }
    CHECK(pin_record_seal(&r, dev, "4711", half, secret, fill));
    CHECK(r.version == PIN_AND_PHONE && pin_record_valid(&r, 477) && !pin_record_valid(&r, sizeof r) && !pin_record_valid(&r, 141));
    for (int i = 0; i < 2; i++) {
        CHECK(phone_slot_open(&r.phone[i], i ? b : a, got) && memcmp(got, half, 32) == 0);
        CHECK(pin_record_open(&r, dev, "4711", got, out) && memcmp(out, secret, 96) == 0);
        CHECK(!phone_slot_open(&r.phone[i], i ? a : b, got) && memcmp(got, zero, 32) == 0);
    }
    CHECK(!phone_slot_open(&r.phone[2], a, got));
    CHECK(!pin_record_open(&r, dev, "4712", half, out));
    // The right PIN and the whole memory, but no phone.
    CHECK(!pin_record_open(&r, dev, "4711", NULL, out));
    CHECK(!pin_record_open(&r, dev, "4711", zero, out));
    c = r;
    c.version = PIN_ONLY;
    CHECK(!pin_record_open(&c, dev, "4711", NULL, out) && memcmp(out, zero, 96) == 0);
    CHECK(!contains(&r, sizeof r, half, 32) && !contains(&r, sizeof r, a, 16) && !contains(&r, sizeof r, secret, 32));
    // Every changed bit of the encrypted parts is noticed.
    for (size_t i = 0; i < 8 * sizeof(phone_slot_t); i++) {
        c = r;
        ((uint8_t *)&c.phone[0])[i / 8] ^= (uint8_t)(1u << i % 8);
        CHECK(!phone_slot_open(&c.phone[0], a, got));
    }
    for (size_t i = 0; i < 96 + 16; i++) {
        c = r;
        c.secret[0 + (i < 96 ? i : 0)] ^= i < 96 ? 1 : 0;
        if (i >= 96) c.tag[i - 96] ^= 1;
        CHECK(!pin_record_open(&c, dev, "4711", half, out));
    }
    // Back to PIN only: no phone data stays.
    CHECK(pin_record_seal(&r, dev, "4711", NULL, secret, fill) && r.version == PIN_ONLY);
    CHECK(pin_record_open(&r, dev, "4711", NULL, out) && memcmp(r.phone, zero, 96) == 0);
}

static void keys(void)
{
    uint8_t dev[32], secret[96], out[96], half[32], got[32], a[16], cred[KEY_CRED_MAX + 1], zero[32] = {0};
    uint8_t salt[3][32], ans[3][32];
    static pin_record_t r, c;
    fill(dev, 32); fill(secret, 96); fill(half, 32); fill(a, 16); fill(cred, sizeof cred); fill(salt, 96); fill(ans, 96);

    // A Sticky with a phone gets a key too: the phone still works, and so does the key.
    memset(&r, 0, sizeof r);
    CHECK(phone_slot_seal(&r.phone[0], a, half, fill) && pin_record_seal(&r, dev, "4711", half, secret, fill));
    CHECK(r.version == PIN_AND_PHONE && pin_record_split(&r));
    CHECK(!key_slot_seal(&r.key[1], cred, 0, salt[0], ans[0], half, fill) && r.key[1].used == 0);
    CHECK(!key_slot_seal(&r.key[1], cred, KEY_CRED_MAX + 1, salt[0], ans[0], half, fill) && r.key[1].used == 0);
    CHECK(key_slot_seal(&r.key[1], cred, 64, salt[0], ans[0], half, fill));
    CHECK(pin_record_seal(&r, dev, "4711", half, secret, fill));
    CHECK(r.version == PIN_AND_KEY && pin_record_split(&r) && pin_record_valid(&r, sizeof r) && !pin_record_valid(&r, 477));
    CHECK(phone_slot_open(&r.phone[0], a, got) && pin_record_open(&r, dev, "4711", got, out) && memcmp(out, secret, 96) == 0);
    CHECK(key_slot_open(&r.key[1], ans[0], got) && pin_record_open(&r, dev, "4711", got, out) && memcmp(out, secret, 96) == 0);
    CHECK(!pin_record_open(&r, dev, "4712", got, out) && !pin_record_open(&r, dev, "4711", NULL, out));
    CHECK(!key_slot_open(&r.key[1], ans[1], got) && memcmp(got, zero, 32) == 0 && !key_slot_open(&r.key[0], ans[0], got));
    c = r;
    c.version = PIN_AND_PHONE;  // the version is checked too
    CHECK(!pin_record_open(&c, dev, "4711", half, out));
    CHECK(!contains(&r, sizeof r, half, 32) && !contains(&r, sizeof r, ans[0], 32) && !contains(&r, sizeof r, secret, 32));
    for (size_t i = 0; i < 8 * sizeof(key_slot_t); i++) {
        c = r;
        ((uint8_t *)&c.key[1])[i / 8] ^= (uint8_t)(1u << i % 8);
        CHECK(!key_slot_open(&c.key[1], ans[0], got));
    }
    // An answer works once: the next unlock needs the next one. The PIN part stays as it is.
    CHECK(key_slot_next(&r.key[1], salt[1], ans[1], half, fill) && memcmp(r.key[1].salt, salt[1], 32) == 0);
    CHECK(r.key[1].cred_len == 64 && memcmp(r.key[1].cred, cred, 64) == 0 && r.key[1].cred[64] == 0);
    CHECK(!key_slot_open(&r.key[1], ans[0], got) && key_slot_open(&r.key[1], ans[1], got) && memcmp(got, half, 32) == 0);
    CHECK(pin_record_open(&r, dev, "4711", got, out));
    CHECK(!key_slot_next(&r.key[0], salt[2], ans[2], half, fill) && r.key[0].used == 0);  // no key there
    // The last key goes: an older Sticky Vault can read it again. Then no half at all.
    memset(&r.key[1], 0, sizeof r.key[1]);
    CHECK(pin_record_seal(&r, dev, "4711", half, secret, fill) && r.version == PIN_AND_PHONE && pin_record_valid(&r, 477));
    CHECK(key_slot_seal(&r.key[3], cred, KEY_CRED_MAX, salt[0], ans[0], half, fill) && key_slot_open(&r.key[3], ans[0], got));
    CHECK(pin_record_seal(&r, dev, "4711", NULL, secret, fill) && r.version == PIN_ONLY && r.key[3].used == 0);
    CHECK(!contains(&r, sizeof r, cred, 16));
}

static uint8_t flash[4 * 4096];
static int writes;
static bool rd(void *c, size_t at, void *buf, size_t n) { (void)c; memcpy(buf, flash + at, n); return true; }
static bool wr(void *c, size_t at, const void *buf, size_t n)
{
    (void)c;
    for (size_t i = 0; i < n; i++) flash[at + i] &= ((const uint8_t *)buf)[i];  // as NOR flash does
    writes++;
    return true;
}

static void scrub(void)
{
    static uint8_t before[sizeof flash];
    const uint32_t state[4] = {0xFFFFFFFC, 0xFFFFFFFE, 0xFFFFFFFF, 0xFFFFFFF8};  // full, active, unused, freeing
    fill(flash, sizeof flash);
    int old = 0;
    for (int p = 0; p < 4; p++) {
        for (int b = 0; b < 4; b++) flash[p * 4096 + b] = (uint8_t)(state[p] >> 8 * b);
        for (int i = 0; i < 126; i++) old += p != 2 && (flash[p * 4096 + 32 + i / 4] >> (i % 4 * 2) & 3) == 0;
    }
    memcpy(before, flash, sizeof flash);
    const nvs_scrub_io_t io = {NULL, rd, wr};
    CHECK(old > 50 && nvs_scrub(&io, sizeof flash) == old && writes == old);
    for (int p = 0; p < 4; p++) {
        CHECK(memcmp(flash + p * 4096, before + p * 4096, 64) == 0);
        for (int i = 0; i < 126; i++) {
            const size_t at = (size_t)p * 4096 + 64 + (size_t)i * 32;
            const bool gone = p != 2 && (before[p * 4096 + 32 + i / 4] >> (i % 4 * 2) & 3) == 0;
            static const uint8_t zero[32];
            CHECK(memcmp(flash + at, gone ? zero : before + at, 32) == 0);
        }
    }
    CHECK(nvs_scrub(&io, sizeof flash) == 0 && writes == old);  // nothing left to do
}

int main(void)
{
    srand(1);
    records();
    keys();
    scrub();
    printf("pin_record: ok\n");
    return 0;
}

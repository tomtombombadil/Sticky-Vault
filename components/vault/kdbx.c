// Sticky Vault - KeePass KDBX 4 decryption. See kdbx.h.
// Format reference: keepass.info/help/kb/kdbx_4.html (KDBX 4 file format).
#include "kdbx.h"

#include <stdlib.h>
#include <string.h>

#include "argon2.h"
#include "inflate.h"
#include "mbedtls/aes.h"
#include "mbedtls/chacha20.h"
#include "mbedtls/md.h"
#include "mbedtls/sha256.h"
#include "mbedtls/sha512.h"

static const uint8_t kCipherAes256[16] = {0x31, 0xc1, 0xf2, 0xe6, 0xbf, 0x71, 0x43, 0x50,
                                          0xbe, 0x58, 0x05, 0x21, 0x6a, 0xfc, 0x5a, 0xff};
static const uint8_t kCipherChaCha20[16] = {0xd6, 0x03, 0x8a, 0x2b, 0x8b, 0x6f, 0x4c, 0xb5,
                                            0xa5, 0x24, 0x33, 0x9a, 0x31, 0xdb, 0xb5, 0x9a};
static const uint8_t kKdfAes[16] = {0xc9, 0xd9, 0xf3, 0x9a, 0x62, 0x8a, 0x44, 0x60,
                                    0xbf, 0x74, 0x0d, 0x08, 0xc1, 0x8a, 0x4f, 0xea};
static const uint8_t kKdfAesKdbx3[16] = {0x7c, 0x02, 0xbb, 0x82, 0x79, 0xa7, 0x4a, 0xc0,
                                         0x92, 0x7d, 0x11, 0x4a, 0x00, 0x64, 0x82, 0x38};
static const uint8_t kKdfArgon2d[16] = {0xef, 0x63, 0x6d, 0xdf, 0x8c, 0x29, 0x44, 0x4b,
                                        0x91, 0xf7, 0xa9, 0xa4, 0x03, 0xe3, 0x0a, 0x0c};
static const uint8_t kKdfArgon2id[16] = {0x9e, 0x29, 0x8b, 0x19, 0x56, 0xdb, 0x47, 0x73,
                                         0xb2, 0x3d, 0xfc, 0x3e, 0xc6, 0xf0, 0xa1, 0xe6};

void kdbx_wipe(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n--) *v++ = 0;
}

const char *kdbx_status_text(kdbx_status_t status)
{
    switch (status) {
    case KDBX_OK: return "OK";
    case KDBX_ERR_FORMAT: return "Not a KeePass file";
    case KDBX_ERR_VERSION: return "Old KeePass format: save it as KDBX 4";
    case KDBX_ERR_CIPHER: return "Unsupported cipher: use AES-256 or ChaCha20";
    case KDBX_ERR_KDF: return "Unsupported key derivation";
    case KDBX_ERR_KDF_MEMORY: return "Argon2 memory too high: set 6 MB or less in KeePassXC";
    case KDBX_ERR_KEY: return "Wrong master password";
    case KDBX_ERR_CORRUPT: return "The vault file is damaged";
    case KDBX_ERR_NOMEM: return "Not enough memory: lower the Argon2 memory in KeePassXC";
    }
    return "Unknown error";
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t le64(const uint8_t *p)
{
    return (uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32;
}

static void put_le64(uint8_t *p, uint64_t v)
{
    for (int i = 0; i < 8; ++i) p[i] = (uint8_t)(v >> (8 * i));
}

// KDF parameters: a KeePass "VariantDictionary".
static kdbx_status_t parse_kdf(const uint8_t *p, size_t len, kdbx_header_t *h)
{
    if (len < 2 || p[1] != 0x01) return KDBX_ERR_FORMAT;  // Version 1.x
    size_t pos = 2;
    bool have_uuid = false;
    uint8_t uuid[16];
    while (pos < len) {
        uint8_t type = p[pos++];
        if (type == 0) break;
        if (pos + 4 > len) return KDBX_ERR_FORMAT;
        size_t klen = le32(p + pos);
        pos += 4;
        if (klen > len - pos) return KDBX_ERR_FORMAT;
        const char *key = (const char *)p + pos;
        pos += klen;
        if (pos + 4 > len) return KDBX_ERR_FORMAT;
        size_t vlen = le32(p + pos);
        pos += 4;
        if (vlen > len - pos) return KDBX_ERR_FORMAT;
        const uint8_t *v = p + pos;
        pos += vlen;
        bool k1 = klen == 1;
#define KEY_IS(c) (k1 && key[0] == (c))
        if (klen == 5 && memcmp(key, "$UUID", 5) == 0 && vlen == 16) {
            memcpy(uuid, v, 16);
            have_uuid = true;
        } else if ((KEY_IS('S')) && type == 0x42) {
            if (vlen > sizeof h->kdf_salt) return KDBX_ERR_KDF;
            memcpy(h->kdf_salt, v, vlen);
            h->kdf_salt_len = vlen;
        } else if ((KEY_IS('R') || KEY_IS('I')) && type == 0x05 && vlen == 8) {
            h->kdf_rounds = le64(v);
        } else if (KEY_IS('M') && type == 0x05 && vlen == 8) {
            h->argon2_memory = le64(v);
        } else if (KEY_IS('P') && type == 0x04 && vlen == 4) {
            h->argon2_lanes = le32(v);
        } else if (KEY_IS('V') && type == 0x04 && vlen == 4) {
            h->argon2_version = le32(v);
        }
#undef KEY_IS
    }
    if (!have_uuid) return KDBX_ERR_FORMAT;
    if (memcmp(uuid, kKdfAes, 16) == 0 || memcmp(uuid, kKdfAesKdbx3, 16) == 0) {
        h->kdf = KDBX_KDF_AES;
        if (h->kdf_salt_len != 32) return KDBX_ERR_FORMAT;
    } else if (memcmp(uuid, kKdfArgon2d, 16) == 0 || memcmp(uuid, kKdfArgon2id, 16) == 0) {
        h->kdf = uuid[0] == kKdfArgon2d[0] ? KDBX_KDF_ARGON2D : KDBX_KDF_ARGON2ID;
        if (h->argon2_memory > KDBX_MAX_ARGON2_MEMORY) return KDBX_ERR_KDF_MEMORY;
        if (h->kdf_salt_len < 8 || h->argon2_lanes == 0 || h->argon2_lanes > 16 || h->kdf_rounds == 0 ||
            h->kdf_rounds > 0xFFFFFFFFu || h->argon2_memory < 8u * 1024u * h->argon2_lanes)
            return KDBX_ERR_FORMAT;
    } else {
        return KDBX_ERR_KDF;
    }
    mbedtls_sha256(p, len, h->kdf_fingerprint, 0);
    return KDBX_OK;
}

kdbx_status_t kdbx_parse_header(const uint8_t *f, size_t len, kdbx_header_t *h)
{
    memset(h, 0, sizeof *h);
    if (len < 12 || le32(f) != 0x9AA2D903u) return KDBX_ERR_FORMAT;
    uint32_t sig2 = le32(f + 4);
    if (sig2 != 0xB54BFB67u) return sig2 == 0xB54BFB65u ? KDBX_ERR_VERSION : KDBX_ERR_FORMAT;
    h->minor = (uint16_t)(f[8] | f[9] << 8);
    h->major = (uint16_t)(f[10] | f[11] << 8);
    if (h->major < 4) return KDBX_ERR_VERSION;
    if (h->major > 4) return KDBX_ERR_FORMAT;
    size_t pos = 12;
    bool cipher = false, seed = false, iv = false, kdf = false;
    for (;;) {
        if (pos + 5 > len) return KDBX_ERR_FORMAT;
        uint8_t id = f[pos];
        size_t size = le32(f + pos + 1);
        pos += 5;
        if (size > len - pos) return KDBX_ERR_FORMAT;
        const uint8_t *d = f + pos;
        pos += size;
        if (id == 0) break;
        switch (id) {
        case 2:
            if (size != 16) return KDBX_ERR_FORMAT;
            if (memcmp(d, kCipherAes256, 16) == 0) {
                h->chacha20 = false;
            } else if (memcmp(d, kCipherChaCha20, 16) == 0) {
                h->chacha20 = true;
            } else {
                return KDBX_ERR_CIPHER;
            }
            cipher = true;
            break;
        case 3:
            if (size != 4 || le32(d) > 1) return KDBX_ERR_FORMAT;
            h->gzip = le32(d) == 1;
            break;
        case 4:
            if (size != 32) return KDBX_ERR_FORMAT;
            memcpy(h->master_seed, d, 32);
            seed = true;
            break;
        case 7:
            if (size != 12 && size != 16) return KDBX_ERR_FORMAT;
            memcpy(h->iv, d, size);
            iv = true;
            break;
        case 11: {
            kdbx_status_t s = parse_kdf(d, size, h);
            if (s != KDBX_OK) return s;
            kdf = true;
            break;
        }
        default:
            break;  // Public custom data and anything newer: ignored.
        }
    }
    if (!cipher || !seed || !iv || !kdf) return KDBX_ERR_FORMAT;
    h->header_len = pos;
    if (len < pos + 64) return KDBX_ERR_FORMAT;
    uint8_t hash[32];
    mbedtls_sha256(f, pos, hash, 0);
    if (memcmp(hash, f + pos, 32) != 0) return KDBX_ERR_FORMAT;
    return KDBX_OK;
}

void kdbx_composite_key(const char *password, uint8_t out[32])
{
    uint8_t h[32];
    mbedtls_sha256((const uint8_t *)password, strlen(password), h, 0);
    mbedtls_sha256(h, 32, out, 0);
    kdbx_wipe(h, sizeof h);
}

kdbx_status_t kdbx_transform_key(const kdbx_header_t *h, const uint8_t composite[32], uint8_t out[32])
{
    if (h->kdf == KDBX_KDF_AES) {
        uint8_t block[32];
        memcpy(block, composite, 32);
        mbedtls_aes_context aes;
        mbedtls_aes_init(&aes);
        int rc = mbedtls_aes_setkey_enc(&aes, h->kdf_salt, 256);
        for (uint64_t i = 0; rc == 0 && i < h->kdf_rounds; ++i) {
            rc = mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_ENCRYPT, block, block);
            if (rc == 0) rc = mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_ENCRYPT, block + 16, block + 16);
        }
        mbedtls_aes_free(&aes);
        if (rc == 0) mbedtls_sha256(block, 32, out, 0);
        kdbx_wipe(block, sizeof block);
        return rc == 0 ? KDBX_OK : KDBX_ERR_KDF;
    }
    uint8_t pwd[32];
    memcpy(pwd, composite, 32);
    argon2_context ctx = {
        .out = out,
        .outlen = 32,
        .pwd = pwd,
        .pwdlen = 32,
        .salt = (uint8_t *)h->kdf_salt,
        .saltlen = (uint32_t)h->kdf_salt_len,
        .t_cost = (uint32_t)h->kdf_rounds,
        .m_cost = (uint32_t)(h->argon2_memory / 1024),
        .lanes = h->argon2_lanes,
        .threads = 1,
        .version = h->argon2_version ? h->argon2_version : ARGON2_VERSION_NUMBER,
        .flags = ARGON2_DEFAULT_FLAGS,
    };
    int rc = argon2_ctx(&ctx, h->kdf == KDBX_KDF_ARGON2D ? Argon2_d : Argon2_id);
    kdbx_wipe(pwd, sizeof pwd);
    if (rc == ARGON2_MEMORY_ALLOCATION_ERROR) return KDBX_ERR_NOMEM;
    return rc == ARGON2_OK ? KDBX_OK : KDBX_ERR_KDF;
}

// HMAC-SHA256 key for block `index`: SHA-512(index || base).
static void block_key(const uint8_t base[64], uint64_t index, uint8_t key[64])
{
    uint8_t buf[72];
    put_le64(buf, index);
    memcpy(buf + 8, base, 64);
    mbedtls_sha512(buf, sizeof buf, key, 0);
    kdbx_wipe(buf, sizeof buf);
}

static bool hmac_ok(const uint8_t key[64], const uint8_t *prefix, size_t prefix_len, const uint8_t *data,
                    size_t len, const uint8_t expected[32])
{
    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    uint8_t mac[32];
    int rc = mbedtls_md_setup(&ctx, md, 1);
    if (rc == 0) rc = mbedtls_md_hmac_starts(&ctx, key, 64);
    if (rc == 0 && prefix_len) rc = mbedtls_md_hmac_update(&ctx, prefix, prefix_len);
    if (rc == 0) rc = mbedtls_md_hmac_update(&ctx, data, len);
    if (rc == 0) rc = mbedtls_md_hmac_finish(&ctx, mac);
    mbedtls_md_free(&ctx);
    uint8_t diff = 0;
    for (int i = 0; i < 32; ++i) diff |= (uint8_t)(mac[i] ^ expected[i]);
    return rc == 0 && diff == 0;
}

void kdbx_payload_free(kdbx_payload_t *p)
{
    if (p->xml) {
        kdbx_wipe(p->xml, p->xml_len);
        free(p->xml);
    }
    kdbx_wipe(p, sizeof *p);
}

static kdbx_status_t decrypt_outer(const kdbx_header_t *h, const uint8_t key[32], uint8_t *buf, size_t *len)
{
    if (h->chacha20) {
        mbedtls_chacha20_context c;
        mbedtls_chacha20_init(&c);
        int rc = mbedtls_chacha20_setkey(&c, key);
        if (rc == 0) rc = mbedtls_chacha20_starts(&c, h->iv, 0);
        if (rc == 0) rc = mbedtls_chacha20_update(&c, *len, buf, buf);
        mbedtls_chacha20_free(&c);
        return rc == 0 ? KDBX_OK : KDBX_ERR_CORRUPT;
    }
    if (*len == 0 || *len % 16) return KDBX_ERR_CORRUPT;
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    uint8_t iv[16];
    memcpy(iv, h->iv, 16);
    int rc = mbedtls_aes_setkey_dec(&aes, key, 256);
    if (rc == 0) rc = mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_DECRYPT, *len, iv, buf, buf);
    mbedtls_aes_free(&aes);
    if (rc != 0) return KDBX_ERR_CORRUPT;
    uint8_t pad = buf[*len - 1];
    if (pad == 0 || pad > 16) return KDBX_ERR_CORRUPT;
    for (size_t i = 0; i < pad; ++i) {
        if (buf[*len - 1 - i] != pad) return KDBX_ERR_CORRUPT;
    }
    *len -= pad;
    return KDBX_OK;
}

kdbx_status_t kdbx_decrypt(const uint8_t *f, size_t len, const kdbx_header_t *h, const uint8_t transformed[32],
                           kdbx_payload_t *out)
{
    memset(out, 0, sizeof *out);
    kdbx_status_t status = KDBX_OK;
    uint8_t buf[65], hmac_base[64], key[64], cipher_key[32];
    uint8_t *data = NULL, *plain = NULL;
    size_t data_len = 0, data_cap = 0, plain_len = 0;

    memcpy(buf, h->master_seed, 32);
    memcpy(buf + 32, transformed, 32);
    buf[64] = 1;
    mbedtls_sha512(buf, 65, hmac_base, 0);
    mbedtls_sha256(buf, 64, cipher_key, 0);

    // Header HMAC: a wrong password fails here.
    size_t pos = h->header_len;
    block_key(hmac_base, UINT64_MAX, key);
    if (!hmac_ok(key, NULL, 0, f, pos, f + pos + 32)) {
        status = KDBX_ERR_KEY;
        goto done;
    }
    pos += 64;

    // HMAC'd blocks: hmac[32] size[4] data[size], until an empty one.
    data_cap = len - pos + 16;
    data = malloc(data_cap);
    if (!data) {
        status = KDBX_ERR_NOMEM;
        goto done;
    }
    for (uint64_t index = 0;; ++index) {
        if (pos + 36 > len) {
            status = KDBX_ERR_CORRUPT;
            goto done;
        }
        const uint8_t *mac = f + pos;
        size_t size = le32(f + pos + 32);
        if (size > len - pos - 36) {
            status = KDBX_ERR_CORRUPT;
            goto done;
        }
        uint8_t prefix[12];
        put_le64(prefix, index);
        memcpy(prefix + 8, f + pos + 32, 4);
        block_key(hmac_base, index, key);
        if (!hmac_ok(key, prefix, sizeof prefix, f + pos + 36, size, mac)) {
            status = KDBX_ERR_CORRUPT;
            goto done;
        }
        if (size == 0) break;
        memcpy(data + data_len, f + pos + 36, size);
        data_len += size;
        pos += 36 + size;
    }

    status = decrypt_outer(h, cipher_key, data, &data_len);
    if (status != KDBX_OK) goto done;

    if (h->gzip) {
        long n = gzip_size(data, data_len);
        if (n < 0 || n > 64L * 1024 * 1024) {
            status = KDBX_ERR_CORRUPT;
            goto done;
        }
        plain = malloc((size_t)n + 1);
        if (!plain) {
            status = KDBX_ERR_NOMEM;
            goto done;
        }
        if (gzip_inflate(data, data_len, plain, (size_t)n) != n) {
            kdbx_wipe(plain, (size_t)n);
            status = KDBX_ERR_CORRUPT;
            goto done;
        }
        plain_len = (size_t)n;
    } else {
        plain = data;
        plain_len = data_len;
        data = NULL;
    }

    // Inner header: id[1] size[4] data, until id 0. Then the XML.
    size_t p = 0;
    bool chacha = false, have_key = false;
    for (;;) {
        if (p + 5 > plain_len) {
            status = KDBX_ERR_CORRUPT;
            goto done;
        }
        uint8_t id = plain[p];
        size_t size = le32(plain + p + 1);
        p += 5;
        if (size > plain_len - p) {
            status = KDBX_ERR_CORRUPT;
            goto done;
        }
        if (id == 0) {
            p += size;
            break;
        }
        if (id == 1 && size == 4) chacha = le32(plain + p) == 3;
        if (id == 2) {
            mbedtls_sha512(plain + p, size, out->inner_key, 0);
            have_key = true;
        }
        p += size;
    }
    if (!chacha || !have_key) {
        status = chacha ? KDBX_ERR_CORRUPT : KDBX_ERR_CIPHER;
        goto done;
    }
    out->xml_len = plain_len - p;
    out->xml = malloc(out->xml_len + 1);
    if (!out->xml) {
        status = KDBX_ERR_NOMEM;
        goto done;
    }
    memcpy(out->xml, plain + p, out->xml_len);
    out->xml[out->xml_len] = '\0';

done:
    if (data) {
        kdbx_wipe(data, data_cap);
        free(data);
    }
    if (plain) {
        kdbx_wipe(plain, plain_len);
        free(plain);
    }
    kdbx_wipe(buf, sizeof buf);
    kdbx_wipe(hmac_base, sizeof hmac_base);
    kdbx_wipe(key, sizeof key);
    kdbx_wipe(cipher_key, sizeof cipher_key);
    if (status != KDBX_OK) kdbx_payload_free(out);
    return status;
}

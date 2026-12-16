// Sticky Vault - KeePass KDBX 4 file decryption (the format KeePassXC saves).
// Plain C on mbedTLS + the Argon2 reference code, no ESP hardware:
// host-tested in tools/host_tests against files made by pykeepass.
//
// Supported: KDBX 4.0 / 4.1, AES-256 or ChaCha20 outer cipher, Argon2d /
// Argon2id / AES-KDF, gzip or no compression, password only (no key file).
// Everything decrypted is the caller's to wipe (kdbx_payload_free).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    KDBX_OK = 0,
    KDBX_ERR_FORMAT,       // Not a KeePass file, or a damaged one.
    KDBX_ERR_VERSION,      // KDBX 3.x or older: re-save it in KeePassXC as KDBX 4.
    KDBX_ERR_CIPHER,       // Twofish or an unknown cipher.
    KDBX_ERR_KDF,          // Unknown key derivation.
    KDBX_ERR_KDF_MEMORY,   // Argon2 memory above KDBX_MAX_ARGON2_MEMORY.
    KDBX_ERR_KEY,          // Wrong master password (or a key file is needed).
    KDBX_ERR_CORRUPT,      // Password right, but the data is damaged.
    KDBX_ERR_NOMEM,
} kdbx_status_t;

// The Sticky has 8 MB of PSRAM; KeePassXC's default Argon2 memory is 64 MB,
// so the file's Argon2 memory must be set lower (Database Settings ->
// Security -> Encryption Settings -> Memory usage). 6 MB leaves ~2 MB for
// the screen buffers, the file and Bluetooth. Make up for the smaller
// memory with more transform rounds: the Sticky runs the KDF only once
// after each change to the file (vault.c keeps the result).
#define KDBX_MAX_ARGON2_MEMORY (6u * 1024u * 1024u)

typedef enum { KDBX_KDF_AES = 0, KDBX_KDF_ARGON2D, KDBX_KDF_ARGON2ID } kdbx_kdf_t;

typedef struct {
    uint16_t major, minor;
    bool chacha20;            // Outer cipher: ChaCha20, else AES-256-CBC.
    bool gzip;
    uint8_t master_seed[32];
    uint8_t iv[16];           // 16 bytes (AES) or 12 (ChaCha20).
    kdbx_kdf_t kdf;
    uint8_t kdf_salt[32];     // Argon2 salt or AES-KDF seed.
    size_t kdf_salt_len;
    uint64_t kdf_rounds;      // Argon2 iterations / AES-KDF rounds.
    uint64_t argon2_memory;   // Bytes.
    uint32_t argon2_lanes;
    uint32_t argon2_version;
    uint8_t kdf_fingerprint[32];  // SHA-256 of the KDF parameters: same
                                  // fingerprint = same transformed key.
    size_t header_len;        // Bytes up to the header's SHA-256.
} kdbx_header_t;

typedef struct {
    char *xml;               // NUL-terminated XML (heap), wiped by kdbx_payload_free.
    size_t xml_len;
    uint8_t inner_key[64];   // SHA-512 of the inner stream key (ChaCha20 key + nonce).
} kdbx_payload_t;

const char *kdbx_status_text(kdbx_status_t status);

kdbx_status_t kdbx_parse_header(const uint8_t *file, size_t len, kdbx_header_t *out);

// SHA-256(SHA-256(password)): the key that the KDF stretches.
void kdbx_composite_key(const char *password, uint8_t out[32]);

// Runs the KDF (the slow part: seconds on the Sticky).
kdbx_status_t kdbx_transform_key(const kdbx_header_t *header, const uint8_t composite[32],
                                 uint8_t transformed[32]);

// Checks the header HMAC (wrong password -> KDBX_ERR_KEY), the block HMACs,
// decrypts, unpacks and reads the inner header.
kdbx_status_t kdbx_decrypt(const uint8_t *file, size_t len, const kdbx_header_t *header,
                           const uint8_t transformed[32], kdbx_payload_t *out);

void kdbx_payload_free(kdbx_payload_t *payload);

// Zeroes memory in a way the compiler can't drop.
void kdbx_wipe(void *p, size_t n);

#ifdef __cplusplus
}
#endif

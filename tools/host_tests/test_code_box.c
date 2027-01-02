// Scanned 2FA codes waiting to be put into KeePass (components/vault/code_box.c).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "code_box.h"

static int s_bad;
#define CHECK(c) do { if (!(c)) { printf("FAILED line %d: %s\n", __LINE__, #c); s_bad++; } } while (0)

static void fill(void *p, size_t n)
{
    static uint32_t x = 12345;
    for (size_t i = 0; i < n; i++) ((uint8_t *)p)[i] = (uint8_t)((x = x * 1103515245u + 12345u) >> 16);
}

static bool contains(const uint8_t *hay, size_t n, const void *needle, size_t m)
{
    for (size_t i = 0; i + m <= n; i++) if (memcmp(hay + i, needle, m) == 0) return true;
    return false;
}

int main(void)
{
    static const char text[] = "otpauth://totp/Test:me?secret=I65VU7K5ZQL7WB4E&issuer=Test\n";
    const size_t n = sizeof text - 1, len = CODE_BOX_HEADER + n;
    kdbx_header_t kdf = {.kdf = KDBX_KDF_ARGON2ID, .kdf_salt_len = 32, .kdf_rounds = 2, .argon2_memory = 65536,
                         .argon2_lanes = 1, .argon2_version = 0x13};
    fill(kdf.kdf_salt, 32);
    uint8_t composite[32], stretched[32], key[32], key2[32], box[CODE_BOX_HEADER + sizeof text], again[sizeof box];
    char out[sizeof text];
    kdbx_composite_key("correct horse", composite);
    CHECK(kdbx_transform_key(&kdf, composite, stretched) == KDBX_OK);
    CHECK(code_box_key(stretched, key) && memcmp(key, stretched, 32) != 0);

    CHECK(code_box_seal(box, &kdf, key, text, n, fill));
    CHECK(code_box_open(box, len, key, out) && strcmp(out, text) == 0);
    CHECK(!contains(box, len, "I65VU7K5", 8) && !contains(box, len, "otpauth", 7));
    CHECK(!contains(box, len, key, 32) && !contains(box, len, composite, 32) && !contains(box, len, stretched, 32));

    // The master password alone opens it, by the settings in the box.
    kdbx_header_t back;
    CHECK(code_box_kdf(box, len, &back) && code_box_same_kdf(&kdf, &back));
    CHECK(kdbx_transform_key(&back, composite, stretched) == KDBX_OK && code_box_key(stretched, key2));
    CHECK(memcmp(key, key2, 32) == 0);

    // Not with the password's plain hash (no slow step), nor another password.
    CHECK(code_box_key(composite, key2) && !code_box_open(box, len, key2, out) && out[0] == 0);
    CHECK(!code_box_open(box, len, composite, out));
    kdbx_composite_key("correct horsf", composite);
    CHECK(kdbx_transform_key(&back, composite, stretched) == KDBX_OK && code_box_key(stretched, key2));
    CHECK(!code_box_open(box, len, key2, out));

    // A new random number each time; any changed or missing byte is noticed.
    CHECK(code_box_seal(again, &kdf, key, text, n, fill));
    CHECK(memcmp(box + CODE_BOX_HEADER, again + CODE_BOX_HEADER, n) != 0);
    for (size_t i = 0; i < len; i++) {
        box[i] ^= 1;
        if (code_box_open(box, len, key, out)) { printf("FAILED: changed byte %u not noticed\n", (unsigned)i); s_bad++; }
        box[i] ^= 1;
    }
    for (size_t k = 0; k < len; k++) CHECK(!code_box_open(box, k, key, out));
    CHECK(code_box_open(box, len, key, out) && strcmp(out, text) == 0);

    // Settings the Sticky can't run are refused before the slow step.
    kdbx_header_t big = kdf;
    big.argon2_memory = 64u << 20;
    CHECK(code_box_seal(again, &big, key, text, n, fill) && !code_box_kdf(again, len, &back));
    big = kdf;
    big.kdf_rounds = 3;
    CHECK(!code_box_same_kdf(&kdf, &big));

    // No codes left.
    CHECK(code_box_seal(box, &kdf, key, "", 0, fill) && code_box_open(box, CODE_BOX_HEADER, key, out) && out[0] == 0);

    // The owner's names between the codes.
    static const char two[] = "otpauth://a\0otpauth://b";
    const uint8_t id1[8] = {1, 2, 3, 4, 5, 6, 7, 0xAB}, id2[8] = {1, 2, 3, 4, 5, 6, 7, 0xAC};
    char a[200], b[200];
    size_t na = code_box_set_name(a, sizeof a, two, sizeof two, id1, "Work");
    CHECK(na == sizeof two + 27 && memcmp(a, two, sizeof two) == 0 && code_box_is_name(a + sizeof two) && !code_box_is_name(a));
    CHECK(strcmp(code_box_name(a, na, id1), "Work") == 0 && code_box_name(a, na, id2) == NULL);
    size_t nb = code_box_set_name(b, sizeof b, a, na, id2, "Home: x");
    nb = code_box_set_name(a, sizeof a, b, nb, id1, "Bank");  // replaced, not twice
    CHECK(strcmp(code_box_name(a, nb, id1), "Bank") == 0 && strcmp(code_box_name(a, nb, id2), "Home: x") == 0);
    CHECK(nb == sizeof two + 27 + 30);
    nb = code_box_set_name(b, sizeof b, a, nb, id2, "");
    nb = code_box_set_name(a, sizeof a, b, nb, id1, "");
    CHECK(nb == sizeof two && memcmp(a, two, nb) == 0);
    CHECK(code_box_set_name(a, sizeof two + 27, two, sizeof two, id1, "Work") == sizeof two + 27);
    CHECK(code_box_set_name(a, sizeof two + 26, two, sizeof two, id1, "Work") == SIZE_MAX);
    CHECK(code_box_set_name(a, 5, two, sizeof two, id1, "") == SIZE_MAX);
    CHECK(code_box_set_name(a, sizeof a, NULL, 0, id1, "") == 0 && code_box_name(NULL, 0, id1) == NULL);

    printf(s_bad ? "code box: %d FAILED\n" : "code box: all passed\n", s_bad);
    return s_bad != 0;
}

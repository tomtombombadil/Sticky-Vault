// Host test for components/vault: opens the KeePass files in kdbx/ (made by
// kdbx/make_fixtures.py with pykeepass) and checks every entry.
// Build: tools/host_tests/run.sh
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "inflate.h"
#include "kdbx.h"
#include "kp_db.h"
#include "kp_totp.h"
#include "totp.h"

static int s_failures;

#define CHECK(cond, ...)                                        \
    do {                                                        \
        if (!(cond)) {                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);         \
            printf(__VA_ARGS__);                                \
            printf("\n");                                       \
            s_failures++;                                       \
        }                                                       \
    } while (0)

static const char *kPassword = "correct horse 9!";

static uint8_t *load(const char *dir, const char *name, size_t *len)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("FAIL cannot open %s\n", path);
        s_failures++;
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    *len = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc(*len);
    if (fread(buf, 1, *len, f) != *len) *len = 0;
    fclose(f);
    return buf;
}

static const kp_entry_t *find(const kp_db_t *db, const char *title)
{
    for (size_t i = 0; i < db->count; i++) {
        if (strcmp(db->entries[i].title, title) == 0) return &db->entries[i];
    }
    return NULL;
}

static kdbx_status_t open_db(const uint8_t *file, size_t len, const char *password, kp_db_t *db,
                             kdbx_header_t *h)
{
    kdbx_status_t s = kdbx_parse_header(file, len, h);
    if (s != KDBX_OK) return s;
    uint8_t composite[32], transformed[32];
    kdbx_composite_key(password, composite);
    s = kdbx_transform_key(h, composite, transformed);
    if (s != KDBX_OK) return s;
    kdbx_payload_t payload;
    s = kdbx_decrypt(file, len, h, transformed, &payload);
    if (s != KDBX_OK) return s;
    return kp_db_parse(&payload, db);
}

static void check_file(const char *dir, const char *name, kdbx_kdf_t kdf, int chacha)
{
    size_t len = 0;
    uint8_t *file = load(dir, name, &len);
    if (!file) return;
    kdbx_header_t h;
    kp_db_t db;
    kdbx_status_t s = open_db(file, len, kPassword, &db, &h);
    CHECK(s == KDBX_OK, "%s: open -> %s", name, kdbx_status_text(s));
    if (s == KDBX_OK) {
        CHECK(h.kdf == kdf, "%s: kdf %d", name, (int)h.kdf);
        CHECK(h.chacha20 == chacha, "%s: cipher", name);
        CHECK(db.count == 5, "%s: %u entries (recycle bin and history must be left out)", name,
              (unsigned)db.count);
        for (size_t i = 0; i < db.count; i++) {
            CHECK(strlen(db.entries[i].uuid) == 24, "%s: entry %u has no ID", name, (unsigned)i);
            for (size_t k = 0; k < i; k++) CHECK(strcmp(db.entries[i].uuid, db.entries[k].uuid) != 0, "%s: same ID twice", name);
        }
        const kp_entry_t *bank = find(&db, "Bank & <Co>");
        CHECK(bank && strcmp(bank->password, "p@ss \"w\xc3\xb6rd\" \xe2\x9c\x93") == 0, "%s: bank password",
              name);
        CHECK(bank && strcmp(bank->username, "tom") == 0, "%s: bank user", name);
        CHECK(bank && strcmp(bank->url, "https://bank.example") == 0, "%s: bank url", name);
        const kp_entry_t *mail = find(&db, "Mail");
        CHECK(mail && strcmp(mail->password, "second") == 0, "%s: mail password (not its history)", name);
        CHECK(mail && strcmp(mail->group, "Email") == 0, "%s: mail group", name);
        const kp_entry_t *none = find(&db, "No password");
        CHECK(none && strcmp(none->password, "") == 0, "%s: empty password", name);
        CHECK(find(&db, "Deleted one") == NULL, "%s: recycle bin entry shown", name);

        const kp_entry_t *gh = find(&db, "GitHub");
        CHECK(gh && gh->otp, "%s: otp field", name);
        if (gh && gh->otp) {
            uint8_t secret[64];
            totp_params_t p;
            uint32_t code = 0;
            CHECK(totp_from_otp_field(gh->otp, secret, sizeof secret, &p) == ESP_OK, "%s: otp parse", name);
            CHECK(totp_generate(&p, 59, &code, NULL) == ESP_OK && code == 996554, "%s: otp code %u", name,
                  (unsigned)code);
        }
        const kp_entry_t *legacy = find(&db, "Legacy 2FA");
        CHECK(legacy && legacy->totp_seed && legacy->totp_settings, "%s: legacy totp fields", name);
        if (legacy && legacy->totp_seed) {
            uint8_t secret[64];
            totp_params_t p;
            uint32_t code = 0;
            CHECK(totp_from_seed(legacy->totp_seed, legacy->totp_settings, secret, sizeof secret, &p) == ESP_OK,
                  "%s: seed parse", name);
            CHECK(totp_generate(&p, 59, &code, NULL) == ESP_OK && code == 94287082, "%s: seed code %u", name,
                  (unsigned)code);
        }
        kp_db_free(&db);
    }

    // Wrong password: caught by the header HMAC.
    s = open_db(file, len, "wrong", &db, &h);
    CHECK(s == KDBX_ERR_KEY, "%s: wrong password -> %s", name, kdbx_status_text(s));

    // A damaged payload byte: the block HMAC catches it.
    file[len - 40] ^= 0x01;
    s = open_db(file, len, kPassword, &db, &h);
    CHECK(s == KDBX_ERR_CORRUPT, "%s: damaged -> %s", name, kdbx_status_text(s));

    // Cut short anywhere: never a crash.
    for (size_t cut = 0; cut < len; cut += 37) {
        kdbx_header_t hh;
        if (kdbx_parse_header(file, cut, &hh) == KDBX_OK) {
            uint8_t t[32] = {0};
            kdbx_payload_t pl;
            CHECK(kdbx_decrypt(file, cut, &hh, t, &pl) != KDBX_OK, "%s: cut %u opened", name, (unsigned)cut);
        }
    }
    free(file);
}

static void check_otp_fields(void)
{
    uint8_t secret[64];
    totp_params_t p;
    CHECK(totp_from_otp_field("otpauth://totp/A?secret=GEZDGNBVGY3TQOJQ&digits=8&period=60&algorithm=SHA256",
                              secret, sizeof secret, &p) == ESP_OK &&
              p.digits == 8 && p.period_s == 60 && p.algorithm == TOTP_SHA256 && p.secret_len == 10,
          "otpauth params");
    CHECK(totp_from_otp_field("key=GEZDGNBVGY3TQOJQ&step=45&size=7", secret, sizeof secret, &p) == ESP_OK &&
              p.digits == 7 && p.period_s == 45,
          "KeeOtp params");
    CHECK(totp_from_otp_field("otpauth://totp/A?secret=GEZD%20GNBV", secret, sizeof secret, &p) == ESP_OK &&
              p.secret_len == 5,
          "percent-decoded secret");
    CHECK(totp_from_otp_field("otpauth://hotp/A?secret=GEZDGNBV", secret, sizeof secret, &p) ==
              ESP_ERR_NOT_SUPPORTED,
          "hotp refused");
    CHECK(totp_from_otp_field("otpauth://totp/A?secret=GEZDGNBV&encoder=steam", secret, sizeof secret, &p) ==
              ESP_ERR_NOT_SUPPORTED,
          "steam refused");
    CHECK(totp_from_otp_field("otpauth://totp/A?issuer=x", secret, sizeof secret, &p) != ESP_OK, "no secret");
    CHECK(totp_from_otp_field("otpauth://totp/A?secret=GEZD&digits=9", secret, sizeof secret, &p) != ESP_OK,
          "9 digits refused");
    CHECK(totp_from_seed("GEZDGNBV", "30;S", secret, sizeof secret, &p) == ESP_ERR_NOT_SUPPORTED, "steam seed");
    CHECK(totp_from_seed("GEZDGNBV", NULL, secret, sizeof secret, &p) == ESP_OK && p.digits == 6, "seed default");
}

static void check_inflate(void)
{
    // "hello hello hello" gzip'd by Python's gzip module (mtime 0).
    static const uint8_t gz[] = {0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0xff, 0xcb, 0x48, 0xcd,
                                 0xc9, 0xc9, 0x57, 0xc8, 0x40, 0x90, 0x00, 0x80, 0x88, 0xf9, 0xe5, 0x11, 0x00,
                                 0x00, 0x00};
    uint8_t out[32];
    long n = gzip_inflate(gz, sizeof gz, out, sizeof out);
    CHECK(n == 17 && memcmp(out, "hello hello hello", 17) == 0, "gzip -> %ld", n);
    CHECK(gzip_inflate(gz, sizeof gz, out, 10) < 0, "gzip into a short buffer");
}

// 2FA as KeePass itself (2.47 and newer) keeps it, against the RFC 6238 test values.
static void check_keepass_totp(void)
{
    static const struct { const char *fields; uint32_t code; } k[] = {
#define S(key, v) "<String><Key>" key "</Key><Value>" v "</Value></String>"
        {S("TimeOtp-Secret-Base32", "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ"), 287082},
        {S("TimeOtp-Secret-Base32", "gezd gnbv gy3t qojq gezd gnbv gy3t qojq") S("TimeOtp-Length", "8"), 94287082},
        {S("TimeOtp-Length", "8") S("TimeOtp-Secret", "12345678901234567890") S("TimeOtp-Period", "30"), 94287082},
        {S("TimeOtp-Secret-Hex", "3132333435363738393031323334353637383930") S("TimeOtp-Length", "8"), 94287082},
        {S("TimeOtp-Secret-Base64", "MTIzNDU2Nzg5MDEyMzQ1Njc4OTA=") S("TimeOtp-Algorithm", "HMAC-SHA-1"), 287082},
        {S("TimeOtp-Secret", "12345678901234567890123456789012") S("TimeOtp-Algorithm", "HMAC-SHA-256")
         S("TimeOtp-Length", "8"), 46119246},
        {S("TimeOtp-Secret-Base32", "") S("TOTP Seed", "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ"), 287082},
        {S("TimeOtp-Secret-Base32", "GEZD1") , 0},
        {S("TimeOtp-Secret-Hex", "313"), 0},
        {S("TimeOtp-Secret-Base32", "GEZDGNBV") S("TimeOtp-Algorithm", "MD5"), 0},
        {S("TimeOtp-Secret-Base32", "GEZDGNBV") S("TimeOtp-Length", "9"), 0},
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        kdbx_payload_t p = {0};
        p.xml = malloc(2048);
        p.xml_len = (size_t)snprintf(p.xml, 2048, "<KeePassFile><Root><Group><Name>g</Name><Entry>" S("Title", "t")
                                     "%s</Entry></Group></Root></KeePassFile>", k[i].fields);
        kp_db_t db;
        const kdbx_status_t s = kp_db_parse(&p, &db);
        CHECK(s == KDBX_OK && db.count == 1, "KeePass 2FA %u: parse", (unsigned)i);
        if (s != KDBX_OK) continue;
        uint8_t secret[64];
        totp_params_t t;
        uint32_t code = 0;
        CHECK(kp_entry_has_totp(&db.entries[0]), "KeePass 2FA %u: found", (unsigned)i);
        if (kp_entry_totp(&db.entries[0], secret, sizeof secret, &t) == ESP_OK) totp_generate(&t, 59, &code, NULL);
        CHECK(code == k[i].code, "KeePass 2FA %u: code %u", (unsigned)i, (unsigned)code);
        kp_db_free(&db);
    }
}

// Damaged XML (random bytes changed, cut short): never a crash or overrun.
static void fuzz_xml(const char *dir)
{
    size_t len = 0;
    uint8_t *file = load(dir, "argon2d_aes.kdbx", &len);
    if (!file) return;
    kdbx_header_t h;
    uint8_t composite[32], transformed[32];
    kdbx_payload_t good;
    kdbx_composite_key(kPassword, composite);
    if (kdbx_parse_header(file, len, &h) != KDBX_OK || kdbx_transform_key(&h, composite, transformed) != KDBX_OK ||
        kdbx_decrypt(file, len, &h, transformed, &good) != KDBX_OK) {
        CHECK(0, "fuzz setup");
        free(file);
        return;
    }
    static const char kChars[] = "<>/=\"&;#x ?!-A";
    srand(1);
    for (int round = 0; round < 3000; round++) {
        kdbx_payload_t p = good;
        p.xml_len = round % 3 == 0 ? (size_t)rand() % good.xml_len : good.xml_len;
        p.xml = malloc(p.xml_len + 1);
        memcpy(p.xml, good.xml, p.xml_len);
        p.xml[p.xml_len] = 0;
        for (int k = rand() % 4; k >= 0 && p.xml_len; k--)
            p.xml[(size_t)rand() % p.xml_len] = kChars[rand() % (sizeof kChars - 1)];
        kp_db_t db;
        if (kp_db_parse(&p, &db) == KDBX_OK) {
            for (size_t i = 0; i < db.count; i++) {
                CHECK(db.entries[i].title && db.entries[i].password && db.entries[i].group, "fuzz NULL field");
            }
            kp_db_free(&db);
        }
    }
    kdbx_payload_free(&good);
    free(file);
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "kdbx";
    check_inflate();
    check_otp_fields();
    check_keepass_totp();
    check_file(dir, "argon2d_aes.kdbx", KDBX_KDF_ARGON2D, 0);
    check_file(dir, "argon2id_chacha.kdbx", KDBX_KDF_ARGON2ID, 1);
    check_file(dir, "aeskdf_aes.kdbx", KDBX_KDF_AES, 0);
    check_file(dir, "argon2id_6mb.kdbx", KDBX_KDF_ARGON2ID, 0);  // The most the Sticky takes.
    fuzz_xml(dir);

    size_t len = 0;
    uint8_t *big = load(dir, "argon2_64mb.kdbx", &len);
    if (big) {
        kdbx_header_t h;
        CHECK(kdbx_parse_header(big, len, &h) == KDBX_ERR_KDF_MEMORY, "64 MB Argon2 must be refused");
        free(big);
    }
    if (s_failures == 0) printf("vault tests passed\n");
    return s_failures ? 1 : 0;
}

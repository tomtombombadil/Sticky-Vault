// Sticky Vault - reads the entries out of a KeePass database's XML.
// A small in-place XML reader: text is decoded where it lies (decoded text
// is never longer), so no string is copied anywhere else.
#include "kp_db.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "mbedtls/chacha20.h"

typedef enum {
    E_OTHER = 0,
    E_META,
    E_DBNAME,
    E_RECYCLE_UUID,
    E_ROOT,
    E_GROUP,
    E_UUID,
    E_ENTRY_UUID,
    E_NAME,
    E_ENTRY,
    E_HISTORY,
    E_STRING,
    E_KEY,
    E_VALUE,
} elem_t;

#define MAX_DEPTH 64

typedef struct {
    kp_db_t *db;
    mbedtls_chacha20_context stream;
    elem_t stack[MAX_DEPTH];
    int depth;
    int history;                  // > 0 while inside an entry's History.
    // Groups: whether each open group is (inside) the recycle bin.
    bool group_recycled[MAX_DEPTH];
    const char *group_name[MAX_DEPTH];
    int groups;
    const char *recycle_uuid;
    kp_entry_t *entry;            // Entry being read, NULL when skipped.
    const char *key, *value;
    size_t cap;
    bool bad;
} parser_t;

static elem_t classify(const char *name, size_t len, elem_t parent)
{
#define IS(s) (len == sizeof(s) - 1 && memcmp(name, s, len) == 0)
    if (IS("Meta")) return E_META;
    if (IS("Root")) return E_ROOT;
    if (IS("Group")) return E_GROUP;
    if (IS("Entry")) return E_ENTRY;
    if (IS("History")) return E_HISTORY;
    if (IS("String")) return E_STRING;
    if (parent == E_STRING && IS("Key")) return E_KEY;
    if (parent == E_STRING && IS("Value")) return E_VALUE;
    if (parent == E_META && IS("DatabaseName")) return E_DBNAME;
    if (parent == E_META && IS("RecycleBinUUID")) return E_RECYCLE_UUID;
    if (parent == E_GROUP && IS("UUID")) return E_UUID;
    if (parent == E_GROUP && IS("Name")) return E_NAME;
    if (parent == E_ENTRY && IS("UUID")) return E_ENTRY_UUID;
#undef IS
    return E_OTHER;
}

static int b64_value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

// Base64 decoded in place (output never overtakes input). -1 if bad.
static long b64_decode_in_place(char *s, size_t len)
{
    uint32_t acc = 0;
    int bits = 0;
    size_t out = 0;
    for (size_t i = 0; i < len; ++i) {
        char c = s[i];
        if (c == '=' || c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
        int v = b64_value(c);
        if (v < 0) return -1;
        acc = acc << 6 | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            s[out++] = (char)(acc >> bits);
        }
    }
    return (long)out;
}

static size_t put_utf8(char *out, uint32_t cp)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | cp >> 6);
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | cp >> 12);
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | cp >> 18);
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

// XML entities decoded in place; returns the new length.
static size_t unescape_in_place(char *s, size_t len)
{
    size_t out = 0;
    for (size_t i = 0; i < len;) {
        if (s[i] != '&') {
            s[out++] = s[i++];
            continue;
        }
        const char *semi = memchr(s + i, ';', len - i);
        size_t n = semi ? (size_t)(semi - (s + i)) + 1 : 0;
        if (n == 4 && memcmp(s + i, "&lt;", 4) == 0) {
            s[out++] = '<';
        } else if (n == 4 && memcmp(s + i, "&gt;", 4) == 0) {
            s[out++] = '>';
        } else if (n == 5 && memcmp(s + i, "&amp;", 5) == 0) {
            s[out++] = '&';
        } else if (n == 6 && memcmp(s + i, "&quot;", 6) == 0) {
            s[out++] = '"';
        } else if (n == 6 && memcmp(s + i, "&apos;", 6) == 0) {
            s[out++] = '\'';
        } else if (n >= 4 && n <= 12 && s[i + 1] == '#') {
            uint32_t cp = 0;
            bool hex = s[i + 2] == 'x' || s[i + 2] == 'X';
            for (size_t k = hex ? 3 : 2; k < n - 1; ++k) {
                char c = s[i + k];
                int d = c >= '0' && c <= '9'   ? c - '0'
                        : hex && c >= 'a' && c <= 'f' ? c - 'a' + 10
                        : hex && c >= 'A' && c <= 'F' ? c - 'A' + 10
                                                      : -1;
                if (d < 0) {
                    cp = 0xFFFD;
                    break;
                }
                cp = cp * (hex ? 16u : 10u) + (uint32_t)d;
                if (cp > 0x10FFFF) cp = 0xFFFD;
            }
            if (cp == 0) cp = 0xFFFD;
            // An escape is at least as long as its UTF-8 (&#xFFFD; = 8 > 3).
            out += put_utf8(s + out, cp);
        } else {
            s[out++] = s[i++];  // A lone '&': keep it.
            continue;
        }
        i += n;
    }
    return out;
}

static bool grow_entries(parser_t *p)
{
    kp_db_t *db = p->db;
    if (db->count < p->cap) return true;
    size_t cap = p->cap ? p->cap * 2 : 32;
    kp_entry_t *e = realloc(db->entries, cap * sizeof *e);
    if (!e) return false;
    db->entries = e;
    p->cap = cap;
    return true;
}

static void start_element(parser_t *p, elem_t e)
{
    if (e == E_GROUP) {
        bool parent_recycled = p->groups > 0 && p->group_recycled[p->groups - 1];
        if (p->groups < MAX_DEPTH) {
            p->group_recycled[p->groups] = parent_recycled;
            p->group_name[p->groups] = "";
        }
        ++p->groups;
    } else if (e == E_HISTORY) {
        ++p->history;
    } else if (e == E_ENTRY && p->history == 0) {  // A history copy leaves the entry alone.
        p->entry = NULL;
        bool recycled = p->groups > 0 && p->groups <= MAX_DEPTH && p->group_recycled[p->groups - 1];
        if (p->groups > 0 && !recycled) {
            if (!grow_entries(p)) {
                p->bad = true;
                return;
            }
            p->entry = &p->db->entries[p->db->count++];
            memset(p->entry, 0, sizeof *p->entry);
            p->entry->group = p->groups <= MAX_DEPTH ? p->group_name[p->groups - 1] : "";
        }
    } else if (e == E_STRING) {
        p->key = NULL;
        p->value = NULL;
    }
}

static void set_timeotp(kp_entry_t *e, const char *v, int kind)
{
    if (*v == 0) return;
    e->timeotp_secret = v;
    e->timeotp_kind = kind;
}

static void end_element(parser_t *p, elem_t e)
{
    if (e == E_GROUP) {
        --p->groups;
    } else if (e == E_HISTORY) {
        --p->history;
    } else if (e == E_ENTRY && p->history == 0) {
        p->entry = NULL;
    } else if (e == E_STRING && p->entry && p->history == 0 && p->key) {
        const char *v = p->value ? p->value : "";
        kp_entry_t *en = p->entry;
        if (strcmp(p->key, "Title") == 0) en->title = v;
        else if (strcmp(p->key, "UserName") == 0) en->username = v;
        else if (strcmp(p->key, "Password") == 0) en->password = v;
        else if (strcmp(p->key, "URL") == 0) en->url = v;
        else if (strcmp(p->key, "otp") == 0) en->otp = v;
        else if (strcmp(p->key, "TOTP Seed") == 0) en->totp_seed = v;
        else if (strcmp(p->key, "TOTP Settings") == 0) en->totp_settings = v;
        else if (strcmp(p->key, "TimeOtp-Secret-Base32") == 0) set_timeotp(en, v, KP_BASE32);
        else if (strcmp(p->key, "TimeOtp-Secret") == 0) set_timeotp(en, v, KP_UTF8);
        else if (strcmp(p->key, "TimeOtp-Secret-Hex") == 0) set_timeotp(en, v, KP_HEX);
        else if (strcmp(p->key, "TimeOtp-Secret-Base64") == 0) set_timeotp(en, v, KP_BASE64);
        else if (strcmp(p->key, "TimeOtp-Length") == 0) en->timeotp_length = v;
        else if (strcmp(p->key, "TimeOtp-Period") == 0) en->timeotp_period = v;
        else if (strcmp(p->key, "TimeOtp-Algorithm") == 0) en->timeotp_algorithm = v;
    }
}

// Text that ends an element (s is NUL-terminated, already decoded).
static void element_text(parser_t *p, elem_t e, const char *s)
{
    if (e == E_KEY) p->key = s;
    else if (e == E_VALUE) p->value = s;
    else if (e == E_ENTRY_UUID) {
        if (p->entry && p->history == 0) p->entry->uuid = s;
    }
    else if (e == E_DBNAME) p->db->name = s;
    else if (e == E_RECYCLE_UUID) p->recycle_uuid = s;
    else if (e == E_NAME && p->groups > 0 && p->groups <= MAX_DEPTH) p->group_name[p->groups - 1] = s;
    else if (e == E_UUID && p->groups > 0 && p->groups <= MAX_DEPTH && p->recycle_uuid &&
             strcmp(s, p->recycle_uuid) == 0 && strcmp(s, "AAAAAAAAAAAAAAAAAAAAAA==") != 0)
        p->group_recycled[p->groups - 1] = true;
}

// Does the start tag's attribute text contain Protected="True"?
static bool is_protected(const char *a, size_t len)
{
    static const char k[] = "Protected=\"True\"";
    for (size_t i = 0; i + sizeof k - 1 <= len; ++i) {
        if (memcmp(a + i, k, sizeof k - 1) == 0) return true;
    }
    return false;
}

static bool parse(parser_t *p, char *x, size_t len)
{
    size_t i = 0;
    bool protected_value = false;
    while (i < len && !p->bad) {
        if (x[i] != '<') {
            // Text: runs to the next '<'.
            size_t a = i;
            while (i < len && x[i] != '<') ++i;
            if (i >= len) break;  // Trailing whitespace.
            elem_t top = p->depth > 0 ? p->stack[p->depth - 1] : E_OTHER;
            if (top == E_OTHER || top == E_META || top == E_ROOT || top == E_GROUP || top == E_ENTRY ||
                top == E_HISTORY || top == E_STRING)
                continue;  // Whitespace between elements.
            if (x[i + 1] != '/') return false;  // Mixed content: not KeePass XML.
            size_t n;
            if (top == E_VALUE && protected_value) {
                long m = b64_decode_in_place(x + a, i - a);
                if (m < 0) return false;
                n = (size_t)m;
                if (mbedtls_chacha20_update(&p->stream, n, (uint8_t *)x + a, (uint8_t *)x + a) != 0) return false;
            } else {
                n = unescape_in_place(x + a, i - a);
            }
            x[a + n] = '\0';  // a + n <= i, and x[i] = '<' is no longer needed.
            element_text(p, top, x + a);
            ++i;  // Past the '<': parse the end tag from here.
            goto tag;
        }
        ++i;
    tag:
        if (i >= len) return false;
        if (x[i] == '?' || x[i] == '!') {  // Declaration, comment, DOCTYPE.
            const char *end = x[i] == '!' && i + 2 < len && x[i + 1] == '-' && x[i + 2] == '-'
                                  ? strstr(x + i, "-->")
                                  : memchr(x + i, '>', len - i);
            if (!end) return false;
            i = (size_t)(end - x) + 1;
            continue;
        }
        bool closing = x[i] == '/';
        if (closing) ++i;
        size_t name = i;
        while (i < len && x[i] != '>' && x[i] != '/' && x[i] != ' ' && x[i] != '\t' && x[i] != '\n' &&
               x[i] != '\r')
            ++i;
        size_t name_len = i - name;
        size_t attrs = i;
        while (i < len && x[i] != '>') ++i;
        if (i >= len || name_len == 0) return false;
        bool self_closing = x[i - 1] == '/';
        ++i;  // Past '>'.
        if (closing) {
            if (p->depth == 0) return false;
            elem_t e = p->stack[--p->depth];
            end_element(p, e);
            protected_value = false;
            continue;
        }
        elem_t parent = p->depth > 0 ? p->stack[p->depth - 1] : E_OTHER;
        elem_t e = classify(x + name, name_len, parent);
        if (self_closing) {
            start_element(p, e);
            if (e == E_VALUE) p->value = "";
            end_element(p, e);
            continue;
        }
        if (p->depth >= MAX_DEPTH) return false;
        p->stack[p->depth++] = e;
        start_element(p, e);
        protected_value = e == E_VALUE && is_protected(x + attrs, i - 1 - attrs);
        // An element that closes straight away has empty text.
        if (i + 1 < len && x[i] == '<' && x[i + 1] == '/') {
            if (e == E_VALUE) p->value = "";
            else if (e != E_OTHER) element_text(p, e, "");
        }
    }
    return !p->bad && p->depth == 0;
}

kdbx_status_t kp_db_parse(kdbx_payload_t *payload, kp_db_t *db)
{
    memset(db, 0, sizeof *db);
    db->xml = payload->xml;
    db->xml_len = payload->xml_len;
    db->name = "";
    payload->xml = NULL;

    parser_t *p = calloc(1, sizeof *p);
    if (!p) {
        kdbx_payload_free(payload);
        kp_db_free(db);
        return KDBX_ERR_NOMEM;
    }
    p->db = db;
    mbedtls_chacha20_init(&p->stream);
    int rc = mbedtls_chacha20_setkey(&p->stream, payload->inner_key);
    if (rc == 0) rc = mbedtls_chacha20_starts(&p->stream, payload->inner_key + 32, 0);
    kdbx_payload_free(payload);
    bool ok = rc == 0 && parse(p, db->xml, db->xml_len);
    bool nomem = p->bad;
    mbedtls_chacha20_free(&p->stream);
    kdbx_wipe(p, sizeof *p);
    free(p);
    if (!ok) {
        kp_db_free(db);
        return nomem ? KDBX_ERR_NOMEM : KDBX_ERR_CORRUPT;
    }
    for (size_t k = 0; k < db->count; ++k) {
        kp_entry_t *e = &db->entries[k];
        if (!e->title) e->title = "";
        if (!e->username) e->username = "";
        if (!e->password) e->password = "";
        if (!e->url) e->url = "";
        if (!e->uuid) e->uuid = "";
    }
    return KDBX_OK;
}

void kp_db_free(kp_db_t *db)
{
    if (db->xml) {
        kdbx_wipe(db->xml, db->xml_len);
        free(db->xml);
    }
    if (db->entries) {
        kdbx_wipe(db->entries, db->count * sizeof *db->entries);
        free(db->entries);
    }
    kdbx_wipe(db, sizeof *db);
}

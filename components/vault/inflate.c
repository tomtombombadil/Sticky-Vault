// Raw DEFLATE (RFC 1951) + gzip (RFC 1952) decoder. A C port of the decoder
// Tom wrote for CYD Classic Games (src/games/common/inflate.cpp, MIT).
// Plain C, host-tested.
#include "inflate.h"

#include <stdbool.h>
#include <string.h>

typedef struct {
    const uint8_t *in;
    size_t len, pos;
    uint32_t bits;
    int count;
    bool bad;
} reader_t;

static int get_bit(reader_t *r)
{
    if (r->count == 0) {
        if (r->pos >= r->len) {
            r->bad = true;
            return 0;
        }
        r->bits = r->in[r->pos++];
        r->count = 8;
    }
    int b = (int)(r->bits & 1);
    r->bits >>= 1;
    --r->count;
    return b;
}

static uint32_t take(reader_t *r, int n)  // n bits, least significant first
{
    uint32_t v = 0;
    for (int i = 0; i < n; ++i) v |= (uint32_t)get_bit(r) << i;
    return v;
}

// A canonical Huffman code: how many codes of each length, and the symbols in
// code order.
typedef struct {
    uint16_t count[16];
    uint16_t symbol[320];
} huffman_t;

static bool build(huffman_t *h, const uint8_t *lengths, int n)
{
    memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < n; ++i) ++h->count[lengths[i]];
    if (h->count[0] == n) return true;  // No codes (allowed for an empty distance tree).
    int left = 1;                       // Over-subscribed codes are bad data.
    for (int len = 1; len < 16; ++len) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return false;
    }
    uint16_t offs[16];
    offs[1] = 0;
    for (int len = 1; len < 15; ++len) offs[len + 1] = (uint16_t)(offs[len] + h->count[len]);
    for (int i = 0; i < n; ++i) {
        if (lengths[i]) h->symbol[offs[lengths[i]]++] = (uint16_t)i;
    }
    return true;
}

static int decode(reader_t *r, const huffman_t *h)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; ++len) {
        code |= get_bit(r);
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
        if (r->bad) return -1;
    }
    return -1;
}

static const uint16_t kLenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                      31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                      2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t kDistBase[30] = {1,    2,    3,    4,    5,    7,     9,     13,    17,  25,
                                       33,   49,   65,   97,   129,  193,   257,   385,   513, 769,
                                       1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                       6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static bool codes(reader_t *r, const huffman_t *lit, const huffman_t *dist, uint8_t *out, size_t cap,
                  size_t *n)
{
    for (;;) {
        int sym = decode(r, lit);
        if (sym < 0 || r->bad) return false;
        if (sym < 256) {
            if (*n >= cap) return false;
            out[(*n)++] = (uint8_t)sym;
        } else if (sym == 256) {
            return true;
        } else {
            int li = sym - 257;
            if (li >= 29) return false;
            size_t len = kLenBase[li] + take(r, kLenExtra[li]);
            int ds = decode(r, dist);
            if (ds < 0 || ds >= 30 || r->bad) return false;
            size_t d = kDistBase[ds] + take(r, kDistExtra[ds]);
            if (d > *n || *n + len > cap) return false;
            for (size_t k = 0; k < len; ++k, ++*n) out[*n] = out[*n - d];
        }
    }
}

static long raw_inflate(reader_t *r, uint8_t *out, size_t out_cap)
{
    static const uint8_t kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    huffman_t lit, dist, lencode;  // ~2 KB of stack
    size_t n = 0;
    bool ok = true, last = false;
    while (ok && !last) {
        last = get_bit(r) != 0;
        uint32_t type = take(r, 2);
        if (r->bad) return -1;
        if (type == 0) {  // Stored.
            r->count = 0;
            if (r->pos + 4 > r->len) return -1;
            size_t len = (size_t)(r->in[r->pos] | r->in[r->pos + 1] << 8);
            size_t nlen = (size_t)(r->in[r->pos + 2] | r->in[r->pos + 3] << 8);
            r->pos += 4;
            if (len != (~nlen & 0xFFFF) || r->pos + len > r->len || n + len > out_cap) return -1;
            memcpy(out + n, r->in + r->pos, len);
            r->pos += len;
            n += len;
        } else if (type == 1) {  // Fixed codes.
            uint8_t l[320];
            int i = 0;
            for (; i < 144; ++i) l[i] = 8;
            for (; i < 256; ++i) l[i] = 9;
            for (; i < 280; ++i) l[i] = 7;
            for (; i < 288; ++i) l[i] = 8;
            build(&lit, l, 288);
            for (i = 0; i < 30; ++i) l[i] = 5;
            build(&dist, l, 30);
            ok = codes(r, &lit, &dist, out, out_cap, &n);
        } else if (type == 2) {  // Dynamic codes.
            int nlen = (int)take(r, 5) + 257, ndist = (int)take(r, 5) + 1, ncode = (int)take(r, 4) + 4;
            if (nlen > 286 || ndist > 30) return -1;
            uint8_t l[320] = {0};
            for (int i = 0; i < ncode; ++i) l[kOrder[i]] = (uint8_t)take(r, 3);
            ok = build(&lencode, l, 19);
            int i = 0;
            while (ok && i < nlen + ndist) {
                int sym = decode(r, &lencode);
                if (sym < 0 || r->bad) return -1;
                if (sym < 16) {
                    l[i++] = (uint8_t)sym;
                    continue;
                }
                uint8_t v = 0;
                int rep;
                if (sym == 16) {
                    if (i == 0) return -1;
                    v = l[i - 1];
                    rep = 3 + (int)take(r, 2);
                } else if (sym == 17) {
                    rep = 3 + (int)take(r, 3);
                } else {
                    rep = 11 + (int)take(r, 7);
                }
                if (i + rep > nlen + ndist) return -1;
                while (rep--) l[i++] = v;
            }
            if (!ok || l[256] == 0) return -1;  // No end-of-block code.
            ok = build(&lit, l, nlen) && build(&dist, l + nlen, ndist);
            if (ok) ok = codes(r, &lit, &dist, out, out_cap, &n);
        } else {
            return -1;
        }
    }
    return ok ? (long)n : -1;
}

long inflate_raw(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap)
{
    reader_t r = {.in = in, .len = in_len};
    return raw_inflate(&r, out, out_cap);
}

long gzip_size(const uint8_t *in, size_t in_len)
{
    if (in_len < 18 || in[0] != 0x1F || in[1] != 0x8B || in[2] != 8) return -1;
    const uint8_t *t = in + in_len - 4;
    return (long)((uint32_t)t[0] | (uint32_t)t[1] << 8 | (uint32_t)t[2] << 16 | (uint32_t)t[3] << 24);
}

long gzip_inflate(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap)
{
    if (gzip_size(in, in_len) < 0) return -1;
    uint8_t flags = in[3];
    size_t pos = 10;
    if (flags & 0x04) {  // FEXTRA
        if (pos + 2 > in_len) return -1;
        pos += 2 + (size_t)(in[pos] | in[pos + 1] << 8);
    }
    if (flags & 0x08) {  // FNAME
        while (pos < in_len && in[pos]) ++pos;
        ++pos;
    }
    if (flags & 0x10) {  // FCOMMENT
        while (pos < in_len && in[pos]) ++pos;
        ++pos;
    }
    if (flags & 0x02) pos += 2;  // FHCRC
    if (pos + 8 > in_len) return -1;
    long n = inflate_raw(in + pos, in_len - pos - 8, out, out_cap);
    if (n < 0 || n != gzip_size(in, in_len)) return -1;
    return n;
}

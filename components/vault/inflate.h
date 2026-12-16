// Raw DEFLATE and gzip decoding (for KeePass's gzip-compressed payload).
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Unpacks raw DEFLATE into `out`. Returns the bytes written, or -1 when the
// data is bad or `out` is too small.
long inflate_raw(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap);

// The unpacked size a gzip stream says it has (its trailer), or -1.
long gzip_size(const uint8_t *in, size_t in_len);

// Unpacks a whole gzip stream; checks the size in its trailer.
long gzip_inflate(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap);

#ifdef __cplusplus
}
#endif

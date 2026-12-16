#!/bin/sh
# Build and run the host tests (Linux / CI). Usage: run.sh <mbedtls dir>
# <mbedtls dir> = ESP-IDF's components/mbedtls/mbedtls (or any mbedTLS 3.x).
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT="$HERE/../.."
MBED=$1
OUT=${2:-/tmp/sticky-vault-host-tests}
mkdir -p "$OUT"
L="$MBED/library"
# mbedTLS crypto library with its default config, built once.
if [ ! -f "$OUT/libmbedcrypto.a" ]; then
  mkdir -p "$OUT/mbed"
  for f in "$L"/*.c; do
    echo "cc -c -O1 -fsanitize=address,undefined -I$MBED/include -I$L $f -o $OUT/mbed/$(basename "$f" .c).o"
  done | xargs -P"$(nproc)" -I{} sh -c '{}'
  ar rcs "$OUT/libmbedcrypto.a" "$OUT"/mbed/*.o
fi
cc -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -I"$HERE" -I"$MBED/include" -I"$L" \
   -I"$ROOT/components/totp/include" \
   "$HERE/test_totp.c" "$ROOT/components/totp/totp.c" \
   "$OUT/libmbedcrypto.a" -o "$OUT/test_totp"
"$OUT/test_totp"

#!/bin/sh
# Build and run the PC preview (Linux).
# Usage: build.sh <lvgl dir> <out dir> <mbedtls dir>
# (<mbedtls dir> = ESP-IDF's components/mbedtls/mbedtls, for the 2FA page)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT="$HERE/../.."
LVGL=$1
OUT=$2
MBED=$3
mkdir -p "$OUT/obj"
SRCS=$(find "$LVGL/src" -name '*.c')
for f in $SRCS; do
  o="$OUT/obj/$(echo "$f" | md5sum | cut -c1-12).o"
  [ -f "$o" ] || echo "cc -c -O1 -DLV_CONF_INCLUDE_SIMPLE -I$HERE -I$LVGL $f -o $o"
done | xargs -P"$(nproc)" -I{} sh -c '{}'
if [ ! -f "$OUT/libmbedcrypto.a" ]; then
  mkdir -p "$OUT/mbed"
  for f in "$MBED"/library/*.c; do
    echo "cc -c -O1 -I$MBED/include -I$MBED/library $f -o $OUT/mbed/$(basename "$f" .c).o"
  done | xargs -P"$(nproc)" -I{} sh -c '{}'
  ar rcs "$OUT/libmbedcrypto.a" "$OUT"/mbed/*.o
fi
cc -O1 -DLV_CONF_INCLUDE_SIMPLE -I"$HERE/stubs" -I"$HERE" -I"$LVGL" -I"$MBED/include" \
   -I"$ROOT/components/ui/include" -I"$ROOT/components/totp/include" \
   "$HERE/preview.c" "$ROOT/components/ui/ui_screens.c" "$ROOT/components/ui/ui_vault_screens.c" "$ROOT/components/ui/ui_bluetooth_screen.c" "$ROOT/components/ui/ui_macro_screen.c" "$ROOT/components/ui/ui_pair_screen.c" "$ROOT/components/ui/ui_font_code_120.c" "$ROOT/components/ui/ui_theme.c" \
   "$ROOT/components/totp/totp.c" "$OUT"/obj/*.o "$OUT/libmbedcrypto.a" -lm -o "$OUT/preview"
"$OUT/preview" "$OUT"

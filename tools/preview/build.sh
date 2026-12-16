#!/bin/sh
# Build and run the PC preview (Linux). Usage: build.sh <lvgl dir> <out dir>
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT="$HERE/../.."
LVGL=$1
OUT=$2
mkdir -p "$OUT/obj"
SRCS=$(find "$LVGL/src" -name '*.c')
for f in $SRCS; do
  o="$OUT/obj/$(echo "$f" | md5sum | cut -c1-12).o"
  [ -f "$o" ] || echo "cc -c -O1 -DLV_CONF_INCLUDE_SIMPLE -I$HERE -I$LVGL $f -o $o"
done | xargs -P"$(nproc)" -I{} sh -c '{}'
cc -O1 -DLV_CONF_INCLUDE_SIMPLE -I"$HERE/stubs" -I"$HERE" -I"$LVGL" \
   -I"$ROOT/components/ui/include" \
   "$HERE/preview.c" "$ROOT/components/ui/ui_screens.c" "$ROOT/components/ui/ui_theme.c" \
   "$OUT"/obj/*.o -lm -o "$OUT/preview"
"$OUT/preview" "$OUT"

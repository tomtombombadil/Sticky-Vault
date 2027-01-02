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

V="$ROOT/components/vault"
A="$V/argon2"
# Argon2 reference code (vendored), without sanitizers: it is third-party
# and its 1 MB passes would be very slow under them.
mkdir -p "$OUT/argon2"
for f in argon2.c core.c encoding.c ref.c thread.c blake2/blake2b.c; do
  cc -c -O2 -DARGON2_NO_THREADS -I"$A/include" -I"$A/src" "$A/src/$f" -o "$OUT/argon2/$(basename "$f" .c).o"
done
ar rcs "$OUT/argon2.a" "$OUT"/argon2/*.o
cc -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -DARGON2_NO_THREADS \
   -I"$HERE" -I"$MBED/include" -I"$L" -I"$ROOT/components/totp/include" -I"$V" -I"$V/include" \
   -I"$A/include" -I"$A/src" \
   "$HERE/test_vault.c" "$V/kdbx.c" "$V/kp_db.c" "$V/kp_totp.c" "$V/inflate.c" "$ROOT/components/totp/totp.c" \
   "$OUT/argon2.a" "$OUT/libmbedcrypto.a" -o "$OUT/test_vault"
"$OUT/test_vault" "$HERE/kdbx"

# The USB file manager (main/files.c) against a folder in /tmp.
cc -O1 -Wall -Wextra -Werror -fsanitize=address,undefined \
   -DARGON2_NO_THREADS -I"$HERE/files_stubs" -I"$HERE" -I"$MBED/include" -I"$L" -I"$ROOT/main" -I"$V" -I"$V/include" \
   -I"$A/include" -I"$A/src" \
   "$HERE/test_files.c" "$ROOT/main/files.c" "$V/kdbx.c" "$V/inflate.c" \
   "$OUT/argon2.a" "$OUT/libmbedcrypto.a" -o "$OUT/test_files"
"$OUT/test_files" "$HERE/kdbx"

# Keyboard layouts (components/ble/keymap.c).
cc -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -I"$ROOT/components/ble/include" \
   "$HERE/test_keymap.c" "$ROOT/components/ble/keymap.c" -o "$OUT/test_keymap"
"$OUT/test_keymap"

# Macros (components/ble/macro.c).
cc -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -I"$ROOT/components/ble/include" \
   "$HERE/test_macro.c" "$ROOT/components/ble/macro.c" "$ROOT/components/ble/keymap.c" -o "$OUT/test_macro"
"$OUT/test_macro"

# Locking when the phone leaves (main/phone_away.c).
cc -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -I"$ROOT/main" \
   "$HERE/test_phone_away.c" "$ROOT/main/phone_away.c" -o "$OUT/test_phone_away"
"$OUT/test_phone_away"

# The PIN record with and without a phone, and the cleaner for deleted records.
cc -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -I"$MBED/include" -I"$L" -I"$V" \
   "$HERE/test_pin_record.c" "$V/pin_record.c" "$V/nvs_scrub.c" "$OUT/libmbedcrypto.a" -o "$OUT/test_pin_record"
"$OUT/test_pin_record"

# What the Sticky and the app say about a security key.
cc -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -I"$V/include" \
   "$HERE/test_key_msg.c" "$V/key_msg.c" -o "$OUT/test_key_msg"
"$OUT/test_key_msg"

# Scanned 2FA codes that are not in the KeePass file yet.
cc -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -DARGON2_NO_THREADS \
   -I"$MBED/include" -I"$L" -I"$V" -I"$V/include" -I"$A/include" -I"$A/src" \
   "$HERE/test_code_box.c" "$V/code_box.c" "$V/kdbx.c" "$V/inflate.c" \
   "$OUT/argon2.a" "$OUT/libmbedcrypto.a" -o "$OUT/test_code_box"
"$OUT/test_code_box"

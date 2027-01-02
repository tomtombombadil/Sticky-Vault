# Third-party notices

## Seeed Studio reTerminal Sticky drivers (MIT)

`components/drivers/seeed_epaper`, `components/drivers/gt911` and
`components/drivers/debug_logging` are copied unchanged from
[Seeed-Projects/OSHW-reTerminal-Sticky](https://github.com/Seeed-Projects/OSHW-reTerminal-Sticky)
(`examples/esp-idf/components`, commit 53b67d85, 2026-11-25).
The board power, bus and sleep sequences in `components/board/bsp_sticky.c`
follow that repository's `examples/esp-idf/peripherals` code.
License: [components/drivers/LICENSE.seeed](components/drivers/LICENSE.seeed)
(MIT, Copyright (c) 2026 Seeed Studio).

## Argon2 reference implementation (CC0 1.0 or Apache 2.0)

`components/vault/argon2` is copied unchanged from
[P-H-C/phc-winner-argon2](https://github.com/P-H-C/phc-winner-argon2)
(commit f57e61e1, 2021-06-25): `include/argon2.h`, `src/argon2.c`, `core.*`,
`encoding.*`, `ref.c`, `thread.*` and `src/blake2/` (minus the SSE files).
Copyright 2015 Daniel Dinu, Dmitry Khovratovich, Jean-Philippe Aumasson and
Samuel Neves. Used under CC0 1.0; license text in
[components/vault/argon2/LICENSE](components/vault/argon2/LICENSE).

## DEFLATE decoder (MIT)

`components/vault/inflate.c` is a C port of Tom's own decoder from
[CYD Classic Games](https://github.com/tomtombombadil/CYD-Classic-Games)
(`src/games/common/inflate.cpp`, MIT).

## Test files

`tools/host_tests/kdbx/*.kdbx` were made with pykeepass (GPL-3.0) by
`make_fixtures.py`; they are data files, and no pykeepass code is in this
repository.

## ZXing core 3.5.4 (Apache 2.0)

The Android app's QR code reader, from https://github.com/zxing/zxing. Fetched when the app is
built (`android/build.sh`, checked by SHA-256). Apache License 2.0:
https://www.apache.org/licenses/LICENSE-2.0. Not copied into this repository.

## LVGL (MIT)

Fetched at build time by the ESP-IDF component manager from
https://github.com/lvgl/lvgl (tag v9.6.1). MIT license.

## ESP-IDF esp_hid_device example (Unlicense / CC0)

`components/ble/ble_keyboard.c` follows the structure of ESP-IDF's
`examples/bluetooth/esp_hid_device` (public domain: Unlicense or CC0, at
your option) and uses the `esp_hid` component (Apache 2.0).

## ESP-IDF (Apache 2.0)

Espressif's framework, including NimBLE (Apache 2.0) and mbedTLS
(Apache 2.0), is used as the build platform and is not copied into this
repository.

## ESP Web Tools 10.4.0 (Apache 2.0)

The web flasher page serves it from our own site; fetched when the site is
built from https://github.com/esphome/esp-web-tools (npm package
`esp-web-tools`), with its LICENSE beside it. Not copied into this repository.

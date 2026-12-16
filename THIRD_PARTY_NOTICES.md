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

## LVGL (MIT)

Fetched at build time by the ESP-IDF component manager from
https://github.com/lvgl/lvgl (tag v9.6.1). MIT license.

## ESP-IDF (Apache 2.0)

Espressif's framework, including NimBLE (Apache 2.0) and mbedTLS
(Apache 2.0), is used as the build platform and is not copied into this
repository.

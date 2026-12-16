# CLAUDE.md - working rules for Sticky Vault

ESP-IDF firmware for the Seeed Studio reTerminal Sticky: BLE password vault +
TOTP authenticator + macro pad. The plan is `docs/SPEC.md`.

## The developer
- Tom works on **Windows** (VS Code). Give PowerShell / VS Code steps, never
  Linux shell commands. Python on his side: always a venv and
  `python -m pip install`.
- He does not want to repeat instructions. Anything decided goes in this
  file or `docs/SPEC.md`.
- He is new to git words (PR, merge): explain plainly, ask before merging.
- The license is MIT. Copy only MIT/BSD/Apache/zlib/public-domain code and
  list it in `THIRD_PARTY_NOTICES.md`.

## Hardware
- `components/board/include/bsp_pins.h` is the single pin map, from Seeed's
  official repo (Seeed-Projects/OSHW-reTerminal-Sticky). Official code beats
  any other notes (incl. the first spec draft - see SPEC "Hardware
  corrections").
- Power: `bsp_power_latch()` is the first line of `app_main()` (GPIO45 + 46
  high, held through deep sleep). Power off = Seeed's LOCK pulse.
- SPI2 is shared by the e-paper and the SD card: hold `bsp_spi_lock()` for
  any multi-transaction sequence (a refresh, a file read/write).
- GPIO7 is shared by the IMU and fuel gauge interrupts - poll the IMU.
- Only the BSP touches pins and buses directly; no other file hard-codes a
  GPIO number.
- USB-C is a CH343 USB-UART: no USB HID, typing is BLE only.

## Security
- Decrypted secrets live only in RAM (PSRAM), only while unlocked. Every
  module holding secrets registers a wipe hook (`bsp_register_wipe_hook`);
  `bsp_secure_sleep()` / `bsp_power_off()` run them, then a full white
  screen refresh, before power is cut.
- Never log secrets, PINs or vault contents, not even at debug level.
- Flash encryption / Secure Boot burn eFuses permanently: never enable them
  in `sdkconfig.defaults`; only in a separate production config, and only
  when Tom says so.

## Screen design (Tom, 2026-12-16)
- Mostly **black and white**. Light / dark grey only as accents, highlights
  and visual separation - never for text or lines.
- Design natively for e-paper: bold shapes, no text on dithered grey.
- One refresh per tap; read touch on its own task so taps are never lost;
  a full refresh now and then to clear ghosting. The touch is capacitive.

## Toolchain
- ESP-IDF v5.4.2, target esp32s3. LVGL 9.6.1 from GitHub via
  `components/ui/idf_component.yml`; `dependencies.lock` is committed.
- CI (`.github/workflows/build.yml`) builds every push and keeps the
  firmware (incl. a merged `sticky-vault-factory.bin` to flash at 0x0).
- Bump `VERSION` (semantic versioning) with every firmware change on main.

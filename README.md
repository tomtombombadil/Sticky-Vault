# Sticky Vault

Firmware for the **Seeed Studio reTerminal Sticky** that turns it into a
Bluetooth password vault, a 2FA code generator and a macro pad.
See [docs/SPEC.md](docs/SPEC.md) for the full plan.

**Status:** early. The board support code (power latch, buses, clock,
battery, buttons, buzzer, SD card, e-paper, safe sleep) and the screen + touch
driver are in place, with a first PIN keypad. The vault, 2FA codes and the
Bluetooth keyboard come next.

What the current build does on the Sticky: it logs the clock, battery,
temperature and SD card to the serial port and shows the PIN keypad. There is
no vault yet, so any PIN of 4 to 8 digits opens a test page with a Lock
button. Hold the **AI button for 2 seconds** to wipe the screen and sleep;
press it again to wake. It also sleeps after 5 minutes without a touch on
battery.

## Install (easiest)

Open **https://tomtombombadil.github.io/Sticky-Vault/** in Chrome or Edge on a
computer, plug in the Sticky and click Install. Every change to the main code
updates that page with the newest build.

## Folder layout

```
main/                    app_main(): start-up and the main loop
components/
  board/                 bsp_sticky.c/.h + bsp_pins.h: everything about the board
  vault/                 encrypted vault on the SD card (planned)
  totp/                  2FA codes, RFC 6238 (planned)
  ble/                   Bluetooth keyboard, bonding, time sync (planned)
  ui/                    e-paper + touch driver for LVGL, PIN keypad
tools/preview/           PC render of the screens (for checking layouts)
  drivers/               chip drivers copied from Seeed's official repo
docs/SPEC.md             what Sticky Vault should do, and hardware corrections
sdkconfig.defaults       build settings (PSRAM, Bluetooth, crypto, LVGL)
partitions.csv           32 MB flash layout
```

## Building on Windows

1. Install **VS Code** and its **ESP-IDF** extension (by Espressif). In the
   extension's setup, pick **ESP-IDF v5.4.2** ("Express" install is fine).
2. Open this folder in VS Code.
3. In the blue status bar at the bottom: set the target to **esp32s3**, pick
   the Sticky's COM port, then click **Build, Flash and Monitor** (the flame
   icon).

From the "ESP-IDF 5.4 PowerShell" shortcut instead:

```powershell
cd C:\path\to\Sticky-Vault
idf.py set-target esp32s3
idf.py -p COM5 flash monitor
```

(Use your Sticky's COM port in place of COM5. Ctrl+] leaves the monitor.)

Every push to GitHub is also built automatically: the Actions tab has the
firmware files under "sticky-vault-firmware".

## License

MIT. Third-party code is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

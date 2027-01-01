# Working on Sticky Vault

The full plan is in [SPEC.md](SPEC.md), the Bluetooth details in [BLUETOOTH.md](BLUETOOTH.md),
what is left to do in [TODO.md](TODO.md).

## Folder layout

```
main/                    app_main(): start-up and the main loop
components/
  board/                 bsp_sticky.c/.h + bsp_pins.h: everything about the board
  vault/                 KeePass KDBX 4 vault on the SD card, PIN quick unlock
  totp/                  2FA codes, RFC 6238, KeePassXC otp fields
  ble/                   Bluetooth keyboard (pairing, bonding) and keyboard layouts
  ui/                    e-paper + touch driver for LVGL, all screens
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

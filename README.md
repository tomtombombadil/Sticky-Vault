# Sticky Vault

Firmware for the **Seeed Studio reTerminal Sticky** that turns it into a
Bluetooth password vault, a 2FA code generator and a macro pad.
See [docs/SPEC.md](docs/SPEC.md) for the full plan.

**Status:** test builds. Board support, the e-paper + touch driver, the
KeePass vault (read from the SD card, PIN quick unlock), passwords and 2FA
codes, the Bluetooth keyboard and the Macro Pad work.

What the current build does on the Sticky: it opens a KeePass **KDBX 4** file
from the microSD card (`vault/vault.kdbx`: every Sticky Vault file lives in the card's `vault` folder). The first time you type the master
password on the on-screen keyboard and choose a PIN; after that the PIN opens
it (5 wrong PINs and the master password is needed again). The home page has
2FA Codes (from KeePassXC's TOTP entries), Passwords (hidden until Show
Password, and Type keys), Bluetooth, Macro Pad (keys from `vault/macros.txt`) and Lock. Pair a
computer on the **Bluetooth** page (the Sticky shows a 6-digit code to type
on the computer); then Type Login (user name, Tab, password, Enter), Type
User Name and Type Password on an entry, or a tap on a 2FA code, type it on
that computer like a keyboard (US, UK, German or French layout). Turn on **PIN Unlock Near Device** there and
the PIN works only while one of your paired devices is connected (the master
password always works). Tap the **AI button** to
lock and sleep (a padlock screen); tap it again to wake; hold it 3 seconds
to restart. The screen is
landscape, USB port on the right. Set
the clock, and your name and contact for the lock screen ("Property of ...
Please contact if found: ..."), from the web flasher page. Its **Files on the Sticky** section
sends, downloads and deletes files in the card's `vault` folder over the USB
cable (a `.kdbx` is sent as `vault.kdbx` and swapped in only once it arrived
whole and checked; the Sticky then locks), so the card can stay in.

KeePassXC settings the Sticky needs (Database Settings -> Security ->
Encryption Settings): KDBX 4, AES-256 or ChaCha20, Argon2id with **6 MB
memory or less** (the default 64 MB doesn't fit in the Sticky's 8 MB),
parallelism 1, and as many transform rounds as you are happy to wait for once
after each edit (start at 20; the Sticky shows "Opened in N s"). Use a long
master password (5-6 random words); no key file.

## Install (easiest)

Open **https://tomtombombadil.github.io/Sticky-Vault/** in Chrome or Edge on a
computer, plug in the Sticky and click Install. Every change to the main code
updates that page with the newest build.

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

## License

MIT. Third-party code is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

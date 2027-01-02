# Sticky Vault - specification

Tom's starting spec (drafted with Gemini, 2026-12-16), kept here so it never
has to be repeated. Where it disagreed with Seeed's official code for the
board, the official code wins; each correction is listed under
"Hardware corrections" and in `components/board/include/bsp_pins.h`.

## What it is

ESP-IDF (v5.4+) firmware in C/C++ for the **Seeed Studio reTerminal Sticky**
(ESP32-S3, 8 MB octal PSRAM, 32 MB flash, 3.97" 800x480 4-grey e-paper with
GT911 capacitive touch, microSD, PCF8563 RTC, LSM6DS3TR-C IMU, SHT40, BQ27220
fuel gauge, buzzer, 3 buttons) that makes it an all-in-one:

- **BLE password vault** - auto-types logins into a computer.
- **TOTP 2FA authenticator** - 6/8-digit codes, typed or shown.
- **Programmable macro deck** - touch grids and side buttons send shortcuts.

## Security and sleep

- Boots to a **PIN unlock** screen (or a macro-only locked mode).
- The vault (KeePass `.kdbx` or AES-256-GCM encrypted JSON) is on the microSD
  card, decrypted into PSRAM only after the PIN.
- **E-paper wipe:** before deep sleep, auto-lock, or when the IMU sees the
  Sticky turned face down: zero every decrypted secret in RAM, do a full
  white screen refresh, then cut the panel and touch power.
- Production builds: flash encryption + Secure Boot v2 (eFuses - permanent,
  only with Tom's go-ahead per device).

## Bluetooth keyboard

- NimBLE as a BLE HID keyboard + consumer control, LE Secure Connections with
  passkey (MITM) bonding, up to 3 saved computers.
- Built (v0.8.0): keyboard only (no consumer control yet). Pairing only while
  the Bluetooth page's 2-minute window is open: the computer shows a 6-digit
  code and the owner types it on the Sticky (v0.23.0; Tom, 2026-12-31: the
  person holding the Sticky makes the connection); up to 3 bonds, the oldest
  dropped; text is
  typed only over a bonded, encrypted, authenticated link; a link that isn't
  secure within 20 s is dropped. One computer connected at a time (the one
  that reconnects first). Layouts US, UK, German, French (dead keys typed as
  dead key + Space); typing speed Slow / Normal / Fast / Fastest
  from a menu (v0.24.2; about 8 / 33 / 65 / 130 characters a second).
- Keyboard layouts US-ANSI, UK-ISO, DE-QWERTZ (FR-AZERTY suggested too), and
  a settable delay between keys for slow remote sessions.
- One-tap auto-type (`Username` Tab `Password` Enter), live TOTP typing,
  custom macro buttons.
- USB-C is a USB-UART bridge (CH343), not native USB: typing is BLE only.

## Time for TOTP

- Read UTC from the PCF8563 on wake; codes via mbedTLS (SHA1 / SHA256 / SHA512).
- Sync over BLE: Current Time Service (0x1805) as a GATT client, plus a
  writable Epoch Time characteristic for Windows / Linux helper scripts.
- Fallback: a 3-second, non-blocking Wi-Fi SNTP sync (time.nist.gov) only when
  BLE time isn't available and the RTC hasn't synced in 24 hours; reject a
  jump of more than +-120 seconds.

## More features (from the same discussion)

- 3x4 or 3x5 macro grids, multi-step macros, media keys.
  Built in v0.11.0: Macro Pad, 4 x 3 keys a page from `vault/macros.txt`
  (format in `components/ble/include/macro.h`), text + key combos + waits.
  v0.12.0 media keys. v0.15.0 (Tom: shortcuts alone aren't useful - real
  macros, easy to define): a visual key editor on the web page, sent over
  USB; long text (~1,000 characters a key), waits up to 30 s, "open a
  program or website" steps; useful samples. Editing over Bluetooth later.
- Side buttons: e.g. "type last 2FA code", "lock PC", "next macro page".
- Face-down panic lock and auto-rotation (0/90/180/270) from the IMU.
  Face-down lock built in v0.12.0 (1.5 s screen-down while unlocked).
- Emergency QR code (Wi-Fi password, SSH key, one password) that wipes itself
  after 15 seconds. Built in v0.14.0: "QR Code" on a password's page; an
  entry whose URL is `wifi:<network name>` gives a Wi-Fi join code.
- Password / diceware generator using the hardware random number generator,
  typed over BLE and saved as a pending entry on the SD card.
  Built in v0.13.0 without saving (the Sticky only reads the vault, and a
  plain-text pending entry on the card would leak it): shown and typed.
- Battery percentage from the BQ27220; quiet buzzer clicks to confirm typing.

## Planned (Tom, 2026-12-16)

- **Owner details on the sleep screen**: an optional setting for the
  owner's name and a phone number or email. When filled in, the lock screen
  adds "Property of <name>. Please contact if found: <phone or email>".
  When empty, nothing is shown. (Not secret, so it may sit in plain NVS.)
  Built in v0.9.0: set from the web flasher page ("Owner on the lock
  screen", USB command `owner <name>\t<contact>`, `owner?` reads them; both need an unlocked Sticky or Dev Mode since v0.24.0),
  printable ASCII, 48 characters each, shown under a black rule along the
  bottom of the lock screen.
- **Bluetooth presence as a second unlock factor**: **taken out in
  v0.23.0** (Tom, 2026-12-31: back to clean Bluetooth code first; may return
  later). History: an option to unlock
  only while one of the owner's paired, trusted devices (PC, laptop,
  tablet, watch, phone) can be detected nearby, on top of the PIN.
  Built in v0.10.0 as "PIN Unlock Near Device" on the Bluetooth page: a
  device paired with the Sticky (computer, tablet or phone; watches can't
  pair with a keyboard) must be connected over a secure link for the PIN to
  work. The master password still unlocks without it. v0.12.0: a third mode
  also locks (sleeps) 30 s after no saved device is connected.
  v0.16.0 (Tom: the second factor is e.g. the phone in his pocket, not the
  computer being typed into): a separate Nearby Devices page with trusted
  devices that are only listened for, never connected - a phone added by
  pairing once (its Identity Resolving Key recognises its changing
  addresses), or a fixed-address device picked from a scan.
  v0.17.0 (Tom, 2026-12-17: he uses Android, wants the Sticky to know at
  once when the phone leaves, no phone app; offer all three ways):
  Connect Phone - the phone pairs like a keyboard and stays connected,
  never typed to; Auto Lock within seconds of the link dropping. Android
  needs "Use on-screen keyboard" turned on once. Listen For Phone and Add
  From Scan stay.
  v0.20.0: Connect Phone paused - the keyboard was rebuilt on ESP-IDF's
  esp_hid_device example, which holds one connection (the computer's).
  Phones are listened for ("Add a Phone"); a phone added with Connect
  Phone becomes a listened-for one at the first start.

## Phone app and unlocking with a device (Tom, 2026-12-31: "Go ahead")

The Sticky goes in a pocket and types long passwords on any device; a phone makes
it safer and gets 2FA codes onto it. In this order:

1. **Connections page** (v0.25.0): pick which paired device is typed to.
2. **Test app** for Android (his phone: Pixel 10a; also his Android tablet): only
   answers the Sticky. To measure: how fast and how reliably it answers with the
   phone locked and the app closed, also after hours; the PC staying connected and
   typing meanwhile.
3. **Unlock with a device**: each phone / tablet holds its own half of a key, kept
   in its hardware key store; the vault key is wrapped once per device with PIN +
   that half, so reading the Sticky's flash no longer allows guessing the PIN. Any
   one enrolled device + the PIN opens it. The half changes after each unlock.
   Devices are added only while unlocked and removed one by one. The master
   password always works without any. Optional. Optional "approve on the phone".
4. **2FA codes by camera**: "Add Authenticator Code via Phone" on the Sticky, the
   app opens the camera (or a notification to tap), reads the QR code and sends it;
   the Sticky saves it in its own encrypted file and shows the account's name. Also
   Google Authenticator's transfer codes, and from the PC page over USB (webcam,
   picture). The same storage can later keep new passwords.

- One Bluetooth pairing and link for both: the phone's own keyboard support and, for
  the app, a second GATT service. It goes AFTER the keyboard's services, so their
  handles don't move and no computer has to pair again. Other apps on a phone may
  reach a paired device's services: the app and the Sticky agree on a key of their own.
- The phone app keeps its link for unlocking while another device is the keyboard.
- Installed from our website (APK), not the Play Store.
- Later: locking when the phone leaves (Bluetooth drops out now and then: must not
  lock in the middle of work). **Smart watches as a key** (Wear OS most likely; it can
  require being worn): on the back burner, Tom has none to test with.

## Security keys (Tom, 2027-01-01)

A YubiKey, Feitian or uTrust FIDO2 key does what the phone key does: the other half next to
the PIN (`pin_record.h`, version 4). Any phone or key that was added will do.

- **On the keychain, through the phone**: the Sticky asks the app, the app shows "Hold your
  security key to the phone" (NFC, or plugged into USB-C).
- **A nano key that stays in the laptop: dropped** (Tom, 2027-01-02). The key can only be reached through the PC, and
  both ways are bad: Windows' own window asks to choose a device, for the key's PIN and for a touch at every unlock, and a
  program that talks to the key itself needs administrator rights. Nothing may have to be installed on the
  PC: at work that is a no-go, and a vault that can't be used at work loses much of its worth.

How it works:

- FIDO2 `hmac-secret`, entry not stored on the key, `hmac-secret` asked for when the entry is
  made (the uTrust fails otherwise). Entry for `sticky-vault.tomtombombadil.github.io`: no other website can ask it.
- The key's own PIN is typed once, when it is added, on the phone. After
  that the Sticky's PIN and a tap (seen on a YubiKey Series 5 over NFC, 1.2 s, 2027-01-02; the answer without the key's PIN is a different one on
  newer keys, so adding must take the answer in the same way as unlocking).
- What passes the answer on sees it, so each answer opens the Sticky once: one touch answers two salts, this
  unlock's and the next one's.
- Phones that are a key answer by themselves in 0.2 s and go first. The security key is asked for at once if there is no such
  phone, else when none answers in 4 s. Always after the whole PIN is typed, so touching the keypad doesn't make the phone ring.
- The app opens its page by itself if it is on the screen, else a notification does (Android allows no more).
- The phone that passes it on must be paired. Pairing needs an open Sticky, so with a new phone the master password is needed
  once. Pairing never works on a locked Sticky.

Done in 0.32.0 and app 1.5: the record, the messages, the Sticky's pages, the app over NFC. Left: USB-C on the phone.

## Design rules (Tom)

- Screens are mostly **black and white**. Light and dark grey are only
  accents, highlights and visual separation - never text or lines.
- The lock (sleep) screen is plain white with the black padlock: no grey
  bands (Tom, 2026-12-16).
- Lessons from the Classic Games Sticky port: read touch on its own task so
  taps are never lost; one screen refresh per tap; a full refresh now and
  then to clear ghosting; the screen is capacitive (finger).

## Hardware corrections (official Seeed code vs. the first draft)

| Draft said | Official code / schematic | What Sticky Vault does |
|---|---|---|
| GPIO45 high to latch power, GPIO46 is a "lock pulse" | Both 45 and 46 are driven **high** at start and kept high (held through deep sleep). A low-high-low pulse on 46 with 45 low is the **power-off** sequence. | Same as official: `bsp_power_latch()` and `bsp_power_off()`. |
| IMU interrupt on GPIO7 | GPIO7 is **shared** by the IMU and the fuel gauge interrupt. Seeed polls the IMU. | Face-down detection will poll the IMU (or set up both chips carefully). |
| SD card: CS 8 on SPI2 | Also **SD_EN GPIO10** (card power, high = on) and **card detect GPIO11** (low = inserted). | BSP powers, detects and mounts the card. |
| Wake on GPIO4 and GT911 INT (GPIO21) | Touch is powered off in sleep, so it can't wake the board. Seeed wakes on the buttons. | Wake on the AI button (GPIO4) only. |
| Screen 800x480 | Native layout is landscape 800x480; the earlier Classic Games port ran it portrait (480x800). | Landscape, USB port on the right (Tom, 2026-12-16). Auto-rotation is a planned feature. |
| (not mentioned) | USB power detect GPIO9, charger enable GPIO39 (low = on), charge state GPIO40, microphone 19/20/38. | In `bsp_pins.h`; microphone kept off. |

## Clock over Wi-Fi (v0.18.0)

The Sticky sets its clock from a time server at most once a day, using the
Wi-Fi networks stored in the vault (entries whose URL is `wifi:<network
name>`), so no Wi-Fi password is kept outside the encrypted vault. Wi-Fi is
on only for the seconds a sync takes.

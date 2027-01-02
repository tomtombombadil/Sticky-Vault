# CLAUDE.md - working rules for Sticky Vault

ESP-IDF firmware for the Seeed Studio reTerminal Sticky: BLE password vault +
TOTP authenticator + macro pad. The plan is `docs/SPEC.md`.

## The developer
- Tom works on **Windows** (VS Code). Give PowerShell / VS Code steps, never
  Linux shell commands. Python on his side: always a venv and
  `python -m pip install`.
- He does not want to repeat instructions. Anything decided goes in this
  file or `docs/SPEC.md`.
- He is new to git words (PR, merge): explain plainly. He granted full
  access to this repo (2026-12-16: push, releases, whatever the work
  needs) and said "Please stop asking me for permission every time":
  merge a PR once its build passes, then tell him what landed. Don't ask.
- Don't wait on builds, the flasher or his hardware tests (Tom,
  2026-12-16: "Continue development while we're waiting"): start the next
  roadmap item at once and merge each finished piece when green. Stop only
  for choices that are his.
- The license is MIT. Copy only MIT/BSD/Apache/zlib/public-domain code and
  list it in `THIRD_PARTY_NOTICES.md`.

- **The README is the only page users read** (Tom, 2027-01-01): plain words, how the
  security works, its flaws and what helps. Keep it true with every change, and
  `docs/TODO.md` (what is left) too. Building goes in `docs/DEVELOPING.md`.

- **Nothing to install on the PC, no administrator rights, ever** (Tom, 2027-01-02: "a serious no-go for anyone in an
  Enterprise environment"). To the PC the Sticky is a Bluetooth keyboard and nothing else. The website (setup, files) may
  need a browser, daily use may not.
- **Security keys: scrapped for now** (Tom, 2027-01-02: "keys aren't doing us any good"). Why, and where the code is:
  `docs/SPEC.md`. Don't bring them back without a new idea, and never suggest keeping a security key's PIN in the
  Sticky or KeePass: it belongs in the owner's memory.
- Tom's phone is a Pixel 10a with GrapheneOS: its settings differ from stock Android. Never ask to connect it to the PC
  (Tom, 2027-01-02: no).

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
- Never log secrets, PINs or vault contents, not even at debug level. That
  includes what libraries log: until v0.24.3 NimBLE (at Info) wrote a line for
  every key report, so a password's length. Look at the raw log, unfiltered.
- Flash encryption / Secure Boot burn eFuses permanently: never enable them
  in `sdkconfig.defaults`; only in a separate production config, and only
  when Tom says so.
  Tom, 2027-01-01: the Sticky is made to be tinkered with, so the lockdown stays
  an option at most; make it secure in ways that leave other firmware possible.

## Vault (Tom chose 2026-12-16: KeePass file + PIN quick unlock)
- The vault is a KeePass **KDBX 4** file Tom keeps in KeePassXC, copied to
  the SD card as `vault/vault.kdbx` (else the first `*.kdbx` in `vault/`).
  Every Sticky Vault file on the card goes in the `vault/` folder, never
  the card's root (Tom, 2026-12-16; `VAULT_DIR`).
  Read only on the Sticky. `components/vault`: `kdbx.c` (header, KDF,
  HMACs, decrypt), `kp_db.c` (in-place XML reader: entries, recycle bin
  and history left out, protected values via the inner ChaCha20 stream),
  `inflate.c` (gzip), `vault.c` (device: SD, NVS, PIN). Supported: AES-256
  / ChaCha20, Argon2d / Argon2id (memory <= 6 MB: PSRAM is 8 MB) / AES-KDF,
  password only. Strength (Tom, 2026-12-16: "We shouldn't use weak
  encryption"): Argon2id 6 MB, parallelism 1, 20 rounds (Tom, 2027-01-01: one more
  random character beats more rounds, so recommend the password, not the rounds: at least five random
  words or 12 random characters, generated; and warn about the wait: 60 rounds took 53 s) (the Sticky
  shows "Opened in N s" on Choose a PIN, and the home page always shows
  the last one, kept in NVS - Tom missed the one-off message), plus that master password. Don't recommend
  weaker settings; AES-KDF only as a fallback (weak against GPUs). Tom uses **KeePass 2.62**, not KeePassXC (2027-01-01):
  give KeePass steps, and keep both working. TOTP (`kp_totp.c`) from KeePassXC's `otp`, KeePass's `TimeOtp-...` or `TOTP Seed` /
  `TOTP Settings`.
- Master password typed once; then NVS keeps the composite + transformed
  key, AES-GCM wrapped with HMAC(random device key, PBKDF2(PIN)).
  `VAULT_PIN_TRIES` (5) wrong PINs erase it; the try is counted before
  checking. The transformed key is reused while the file's KDF parameters
  (fingerprint) are the same, so the slow KDF runs only after the file
  changed. Until flash encryption is on, someone with the device and
  tools can read NVS - tell Tom before calling it production-ready.
- Owner details on the lock screen (v0.9.0): `main/owner.c`, NVS namespace
  `owner`, set over USB from the flasher page; `ui_set_owner()`.
- **Always ready on USB (v0.26.0, Tom 2027-01-01)**: it sits on a desk, unlocked
  maybe twice a day, so on USB power it never sleeps. The AI button, face down, the Lock
  key and Auto-Lock lock it where it is (`app_lock`: the wipe hooks, then the keypad;
  no restart, Bluetooth stays). Auto-Lock: home page, Lock Settings, NVS `lock`/`minutes`, default
  30 (Tom), 5 to 240 or never, counted from the last tap. On battery it sleeps as
  before (AI button, face down, 5 idle minutes whatever the setting). Hooks that must
  not run when it stays on (touch off, log to the card) are `bsp_register_sleep_hook`.
  It locks when the phone leaves (v0.27.0, `main/phone_away.c`, NVS `lock`/`phone`): by
  signal strength, as the link held all through Tom's house; the limits come from his
  walk, which is the host test. Only if the phone was near since the unlock.
  The phone app can lock it too (byte 2 to the answer characteristic, only from a
  device registered as running the app; Tom: pulled into a meeting). Lock only, never
  unlock that way.
  A keypad is shown only while it works: the unlock page is keypad + padlock + owner,
  the sleep screen has no keypad (Tom: a dead keypad frustrates). The Wi-Fi clock sync waits while a pairing
  or typing is going on (shared radio). A refused deep sleep restarts (the
  screen and card were already off). The card is unmounted under the SPI lock
  before sleep.
- No device-nearby second factor for now: Nearby Devices / Connect Phone /
  "PIN Unlock Near Device" (v0.10 - v0.22) were taken out in v0.23.0 (Tom,
  2026-12-31) to get back to clean Bluetooth code. They may come back later,
  one at a time; the last version is in git (`git show 61d4553`).
- **Waking on battery (v0.33.1)**: 1.8 s from the chip's start to the keypad (was 4.6 s). The first page after deep sleep
  is a quick redraw over the sleep screen, which is drawn again in memory and must match a checksum kept in RTC memory
  (`ui_display_after_sleep`), else a full one. Touch starts in its own task, the card is looked at after the keypad is up
  (`app_check_card`). Nothing slow goes before `app_start_quick()`. The log says "first page N ms after the start".
  No memory test any more: `wipe_old_memory` clears the free PSRAM at every start but a wake-up instead (a crash or the
  reset button skips the wipe hooks).
- Every tap clicks (Tom, 2026-12-17: "Every tap needs to provide
  feedback"): the touch task calls `ui_key_click()` the moment a tap is
  queued; screens never click themselves (only `ui_page_step` for Up /
  Down).
- The Sticky's own log (Tom, 2026-12-17: "We need a better way for you to
  see what's going on"; he had no log of a failed pairing and declined
  remote access to his work PC): `main/log_ring.c` keeps the last 32 KB of
  everything logged in PSRAM that survives restarts
  (`EXT_RAM_NOINIT_ATTR`), copied to the card as `vault/log.txt` each
  minute and by a wipe hook before sleep / restart, put back in front after
  power off. USB command `logdump`; the flasher's "Get the Sticky's log"
  reads it in one click (+ Copy / Download). Ask Tom for it after any
  hardware problem. Logs never hold secrets, so neither does the card copy.
- Keep the ELF of every build put on Tom's Sticky (`.session/elf/<version>-<first 8 of its
  SHA-256>.elf`) before flashing the next: a crash is decoded with it.
- A page part kept in a static pointer gets `ui_ref(&pointer)`; never `lv_obj_is_valid()` (it
  follows freed memory: the keypad crash of 2027-01-01, fixed in v0.28.0).
- Crashes (v0.24.2): `main/crash_note.c` keeps the call chain of a crash (code
  addresses only) through the restart; the next start logs "crash: build ...".
  Decode with addr2line and that build's ELF. One crash on 2026-12-31 while Tom
  tapped a password, on a touch test build, was never explained.
- Face-down lock (v0.12.0): unlocked and screen down (IMU z < -0.7 g and
  the strongest axis, Seeed's calibration) for 1.5 s -> `bsp_secure_sleep()`.
  IMU polled every 100 ms from the main loop (`bsp_imu_read`), powered down
  before sleep.
- Up / Down buttons (v0.12.0): the page keys (< >) of the screen shown
  (`ui_page_step`), on the press. Up = previous page.

## Screen design (Tom, 2026-12-16)
- Mostly **black and white**. Light / dark grey only as accents, highlights
  and visual separation - never for text or lines.
- Design natively for e-paper: bold shapes, no text on dithered grey.
- Input must be fast and exact (Tom, v0.3.0 test: PIN taps "WAY too
  slow"): the touch task queues every tap where the finger lands and LVGL
  gets each as an instant press + release (no waiting for the lift, no
  long-press or drag anywhere, but for a hold on the 2FA page); only the changed area is converted;
  refreshes coalesce. Keys give a short buzzer click.
- Keys' tap areas meet halfway, no dead gaps (Tom, 2026-12-31): a tap beside a
  key goes to the nearest one, up to 30 px into empty space (`aim` in
  `ui_display.cpp`; keep gaps between keys under 60 px). Not further: a tap on
  the text of an entry must not press Login. (Tom, 2026-12-31: taps clicked but did nothing; 5 of 59
  measured taps, all 1 to 11 px beside a key, none lost to a refresh).
- Sleep shows a non-secret lock screen (padlock, "Locked", "Tap the AI
  button to wake") via `bsp_set_sleep_screen`, after the wipe hooks (Tom:
  put something on the screen, not blank white). Plain white, no grey
  bands (Tom, 2026-12-16).
- No scrolling: long lists page with < > keys (6 passwords / 11 codes a page).
  Text entry is our own key grid (`ui_vault_screens.c`), not lv_keyboard;
  no blinking cursor (each blink would be a refresh). The master password
  box is full width, four wrapping lines, and shows the text by default
  with a Hide key (Tom, 2026-12-16: typing blind was error-prone).
- The touch is capacitive.

- The screen driver (`components/ui/ui_display.cpp`) turns LVGL's 8-bit
  grey into black / white: an even patch of exactly `UI_DARK_GREY` or
  `UI_LIGHT_GREY` becomes a dot pattern, every other grey snaps to black or
  white. So use `ui_grey(UI_...)` for fills and never put text on grey.
- Landscape 800x480, USB port on the right (Tom, 2026-12-16: a desktop
  companion; `UI_LANDSCAPE`). Layouts derive from
  `lv_display_get_*_resolution()` and `ui_landscape()` (portrait still
  renders: `preview <out> portrait`).
- AI button: a tap (on release, under 1 s) locks (on battery: and sleeps; a tap wakes)
  (Tom, 2026-12-16; was a 2-second hold). Held 3 s: "Restarting..." screen,
  wipe hooks, `bsp_restart()` (latch held through the reset), like a phone
  (Tom, 2026-12-16). The press that woke or restarted the board is ignored
  until let go.
- PC preview (Claude's side, Linux): `tools/preview/build.sh
  managed_components/lvgl <out>` renders the screens with the same rules.
  Re-render and look after any screen change. On Windows it also works without
  Linux: compile the same files with `python -m ziglang cc` (pip package ziglang
  in a scratch venv; link bcrypt and ws2_32).

## Bluetooth keyboard (v0.8.0, pairing v0.23.0)
- **The PC used for the hardware tests of v0.15 - v0.22 (2026-12-16 to 19)
  had bad Bluetooth** (Tom, 2026-12-31). Dropped links, "Try again" with no
  connection and other Windows behaviour from those tests prove nothing about
  Windows or the Sticky. Don't bring back a workaround from that time without
  seeing the problem on a good PC. Crashes found then were real.
- Read `docs/BLUETOOTH.md` before changing any Bluetooth code, and keep it
  current.
- `components/ble`: `ble_keyboard.c` (NimBLE + esp_hid, HID report ID 1,
  8 bytes) and `keymap.c` (US / UK / German / French, host-tested in
  `tools/host_tests/test_keymap.c`: every printable ASCII types on every
  layout). Adding a layout = a table there plus a test.
- **Phone Key (v0.28.0, app 0.7; Tom 2027-01-01)**: a phone or tablet with the app is half
  of the key, next to the PIN (`components/vault/pin_record.h`: the scheme;
  `ble_keyboard_phone_ask`: the messages; `PhoneKey.java`: a key in Android's secure
  hardware). Up to 4, any one will do. Lock Settings (was Auto-Lock), Unlock With. Without the phone no PIN is checked and no
  try counted; the master password always opens it. Forgetting such a device is refused.
  After adding one the Sticky restarts: the start wipes deleted settings for real
  (`nvs_scrub.c`, before `nvs_flash_init`; ESP-IDF 5.4 only marks them), else the old PIN-only record
  would undo it. Raising `GATT_LAYOUT` or a new address doesn't lose the key, a reinstalled app does.
  Uninstalling the app deletes the phone's key for good (Tom was locked out, 2027-01-01): always tell him to
  install over the old app, never to uninstall. The app's key is green only if the Sticky lists the phone AND
  the key is still in it. Asking for the master password before adding a phone: Tom said no, it doesn't address
  the cause. No recovery code either: the master password is the spare way in (Tom, 2027-01-01).
- **Ask before unlocking (v0.33, app 1.7; Tom 2027-01-02: only as an option)**: a switch in the app, off by default; the phone
  then gives its half only after its owner's tap. `UnlockAsk.java` (the rules, tested in CI), `AskActivity.java`, messages 6 / 7 /
  0x24. Off must stay exactly as fast as before: no extra message, no setting on the Sticky.
- **Scanned 2FA codes (v0.29, app 0.8; Tom 2027-01-01: KeePass stays the real home)**: Add Code on the 2FA page, the
  app's camera (`ScanActivity.java`, ZXing), 0x12 / 0x30 / 0x13. They wait in `vault/codes.bin` (`code_box.h`: the key
  comes from the stretched vault key, never the plain password hash) until they turn up in the KeePass file, then the
  Sticky deletes its copy (`load_codes`). Move to KeePass types the key. Tom's rules: a tap on a code ALWAYS types it,
  never a page in between (extras: a long press, or the Options key and then the code); after a scan straight back to the list; the Sticky AND the app
  both show success, or why it failed.
  After a refused code the Sticky keeps waiting; every other end goes through `scan_stop`, which tells the app (0.31.2: its card stayed).
  Done or Cancel in the app ends it on the Sticky too, back to its list (0.31.3, app 1.2; Tom: no second tap on the Sticky).
- **2FA page (v0.30, Tom 2027-01-01)**: for LOTS of codes, read from across the desk: no title bar, the site names big
  (40 / 34 / 28), codes smaller, 11 a page; top left on every page the device typed to, with the notes under it; one
  time bar; keys `<`, house, Add Code, A-Z, Options, `>`. Favorites first, then alphabetical; NVS `codes`/`fav` holds 8 bytes
  of a hash of each favorite's secret, no names. The only long press: `ui_display_hold_above` (there a tap counts on the lift).
- **House key, passwords grid, renaming (v0.31, Tom 2027-01-01)**: home is the house key on every page, white, at the left end
  of the bottom row, right after `<` if there is one (`ui_house_key`, `ui_set_home`). Passwords: 3 rows of 2, big type,
  favorites (NVS `codes`/`pwfav`, a hash of KeePass's entry ID) and A-Z; a tap opens, a hold or Favorite + tap makes a favorite.
  A 2FA code's own name is a `name:` line in `vault/codes.bin` (encrypted: names of sites never go in NVS).
- **Phone app 1.0 (Tom 2027-01-01: professional, sleek, easy to understand at a glance)**: `HomePage.java` draws a `HomeState`
  and decides nothing; `Ui.java` has the cards, buttons and insets; `ScanLook.java` the camera page's look; the list of events is on
  Details only. Look at every change: `gh workflow run android.yml --ref <branch>` runs it on a simulated phone (`screens.sh`,
  `demo/`) and keeps pictures as the artifact `screens`. NEVER change the package name, the signing key or the key's name in
  `PhoneKey.java`: the phone's key would be lost. The vault door (1.1, `VaultView.java`; Tom: a bank vault, Seeed's green #8DC21F, four
  spokes inside the rim - handles past it look like a ship's wheel, three like a car's; bolts in until it is shut; no sticky notes):
  green only once the Sticky confirmed it. The icons are the same door, drawn by `tools/make_icon.py`. Released as "Phone app N" from the `apk` job, with the version in the
  file name (`sticky-vault-1.2.apk`) and as the latest release at once, never a pre-release: Tom reinstalled 1.1 by mistake (2027-01-01).
- **A normal unlock must be very fast (Tom, 2027-01-01)**: at the first digit `vault_prepare()` asks the
  phone (0.2 s) and reads the file in the background; no "wait" page unless it takes over 1.5 s
  (drawing one blocks the card, same SPI bus: that cost 2 s); home comes up with the quick redraw
  (`ui_display_quick_page`). The half of the key waits in RAM 30 s at most. The log says "unlock: key N ms, file N ms".
- **Pairing (Tom, 2026-12-31): the person holding the Sticky makes the
  connection.** The computer shows a 6-digit code, the owner types it on the
  Sticky's keypad (the unlock keypad) and taps OK; nothing to confirm on the
  computer. That is IO capability Keyboard Only (passkey entry, MITM), set
  once and never switched. Not code comparison (Windows then needs a click
  too - Tom refused confirming on both sides) and never Just Works (no code:
  anyone nearby could pair).
  Pages (`ui_pair_screen.c`, driven by `pair_poll` in
  `main/app_bluetooth.c`): Ready to pair -> the code keypad
  (`ui_pair_pin_show`) -> Pairing... -> "Paired" and nothing else, or Not
  paired with the reason (Try Again / Done). Keys never change meaning.
- Security: LE Secure Connections only, bonding. Pairing is refused unless
  the 2-minute window is open (`ble_keyboard_pair`); Cancel closes it. One
  pairing at a time: once a code is wanted for one link other pairings are
  refused and advertising stops, and the window closes after that one
  pairing whatever the outcome. A pairing without a code is deleted. Text is
  typed only over a bonded + encrypted + authenticated link; an unsecured
  link is dropped after 20 s. Max 8 devices (oldest dropped). The typed
  copy is wiped after typing and by the wipe hook; never log what is typed,
  nor a pairing code. Nor how many keys a short job had (Tom, 2026-12-31): 64 or
  fewer logs no count, time or report number, and no start line (`log_job`);
  longer ones a range (65 to 512, over 512) and the speed.
- Address: a Sticky with no saved computers makes a random static address
  (NVS `kbd`/`addr`, `choose_address`), so after an erase a computer sees a
  new device instead of retrying its old pairing. Changing the address
  breaks saved pairings.
- Key reports are notified by us (`ble_gatts_notify_custom`) to the
  computer's own link. Never `esp_hidd_dev_input_set()`: esp_hid tracks only
  the last link. Four links (`LINKS_MAX`): the chosen device stays connected
  while another pairs. `CONFIG_BT_CTRL_BLE_MAX_ACT` and
  `CONFIG_BT_NIMBLE_MAX_CONNECTIONS` must stay EQUAL (a NimBLE table is
  indexed by connection handle; v0.18.1 crashed).
- Advertising: none while a link is securing or a code is wanted; with a
  computer connected only in the pairing window. Discoverable only in the
  window.
- **Connections page, one chosen device (v0.25.0, Tom 2026-12-31: the Sticky in
  his pocket types on his PC, phone or tablet)**: the owner taps the saved device
  to type to (`ble_keyboard_choose`, NVS `kbd`/`target`); only that link counts
  (`computer_link`), the others are disconnected, and outside the pairing window
  the radio's accept list holds only it. Never "whoever connected last", never
  switch by itself; a newly paired device is chosen only if none was (Tom, 2027-01-01: pairing the phone
  for its app made the Sticky type a code on the phone). Forgetting the chosen one
  leaves none chosen. In the pairing window other saved devices may connect but
  are never typed to. Its name is a key in the title bar of every page that types
  (`app_typing_page`, `ui_set_target_key`): a tap opens Connections, Back returns.
  Tested on his PC: away at once, back in about 0.1 s, nothing arrives meanwhile.
- Forget: `ble_gap_unpair` refuses while advertising, so advertising is
  stopped around it.
- Typing: ready when the computer turned the keyboard report on (SUBSCRIBE,
  incl. RESTORE), or a saved computer's link has been secure 300 ms; right
  after a first pairing it waits up to 10 s, then types anyway. Never skip a
  key release; every job starts and ends with all keys up. An early tap is
  queued ("Types when the computer connects"). The title bar says how a job
  ended (`ble_keyboard_on_done` -> `app_type_done`).
- Typing speed (v0.24.2; Tom: a setting to match what the PC can handle): a
  menu under Typing Settings, NVS `speed`: Slow 60 ms a report, Normal 1 / Fast
  2 / Fastest 4 reports per connection interval. The order of the reports never
  changes. Default Normal since v0.24.4 (Tom, 2027-01-01: at Fastest
  6 of 25 quick lines of 48 characters were wrong, at Normal none; "^C" for "6C"
  and "fjl-q" for "FJL_q" show the PC read Shift late); the
  log says which at start. Don't blame apps for a slow or lost key without
  evidence.
- A double tap types once (v0.24.5, Tom 2027-01-01: the Sticky sits on a desk, an
  accidental second tap could put a password in a chat; replaces his earlier
  "three quick taps = three times"): a tap within 1 s and 60 px of the one before,
  ignored ones included, is a double tap (`ui_display_double_tap`), and keys that
  type ignore it ("Double tap ignored"), also when the first tap opened the page.
  Media keys and keys that don't type are not affected. Slower taps: up to 8
  jobs in a queue (`s_job`), all dropped when the link is lost or on the wipe
  hook; without a computer only one tap waits. Queued short jobs get no log
  line of their own (back-to-back times would tell a password's length).
- NVS `kbd`: `layout` is the KEYBOARD layout, `gatt` the GATT layout. An
  unreleased 0.24.0 build mixed them up and set a US Sticky to German: check
  for a used key before adding one.
- Key order (`press_key`, v0.24.1): each key is two reports, one per connection
  interval: its Shift (Ctrl...) alone, which also releases the key before, then
  the key. Shift is down a full interval before its key; capitals cost no extra
  time (Tom: generated passwords typed too slowly). Done as a precaution for slow apps and remote
  desktops. Tom saw "User Name" arrive as "User name" once in Notepad
  (2026-12-31); before this change 27 of 27 were right in a plain text box, so
  lost Shift is not proven. Notepad 11 has an Autocorrect setting: check it.
- Battery level (Tom, 2026-12-31): told when a computer connects, then only
  when it passes 75, 50, 25, 10 or 5 %; the gauge is read every 10 minutes
  (`battery_tick`). Windows reads it only when pairing and then relies on
  notifications (seen on Tom's PC: stuck at 0 %).
- Anything that moves the GATT handles (a service, characteristic or
  descriptor added before the keyboard's) breaks saved pairings: raise
  `GATT_LAYOUT`, so `forget_old_layout` drops them and takes a new address, and
  tell Tom to pair again. Avoid it.
- The UI stays Bluetooth-free: `ui_bluetooth_screen.c` shows a view the app
  fills (`main/app_bluetooth.c`), polled twice a second, labels changed only
  when they differ. Type notes ("Typed", "No device chosen") go in the
  title bar (`ui_bar_note`).
- Device names (v0.15.2, Tom: "Work PC"...): Edit beside a saved device, then
  Rename (our key grid, 20 characters, printable ASCII) or Forget.
  NVS namespace `btnames`, key = the address as 12 hex digits; removed on
  Forget; shown instead of "Device N (...AC:2D)" and in "Connected to ...".
- Entry page (Tom, 2026-12-16): big keys - a 2 x 3 grid beside the entry
  (Login, Username, Password, Show Password, QR Code, Back), montserrat 28,
  no "Type" in the names.
- Typing Settings (v0.24.2, Tom 2026-12-31; Connections page, NVS `typing`):
  speed, what to press after a user name (Tab / Enter / Nothing), after a
  password (Enter / Nothing; also New Password's Type It) and after a 2FA code
  (Tab / Enter / Nothing). Defaults Tab, Enter, Nothing. Login types exactly user name + key + password + key:
  Tom had added safeguards taken out again ("Stop trying to outguess the user.
  Just type what its told to type the way it is told to type it"). His users are
  savvy: offer the setting, don't override it.

## Macro Pad (v0.11.0; editor v0.15.0)
- Tom, 2026-12-16: simple shortcuts (copy, paste, volume) are NOT what a
  macro pad is for - keys must be easy to define and do real work: long
  text, multi-step sequences. Samples must show that.
- Keys from `vault/macros.txt` (read each time the page opens,
  `vault_read_text`, up to 64 KB), else `macro_defaults` in
  `components/ble/macro.c`. Format in `macro.h`:
  `Label = "text"{Ctrl+C}{Wait 500}`; `{Wait N}` up to 30000 ms (split
  into 2550 ms steps); up to `MACRO_STEPS_MAX` 2048 presses a key
  (= `ble_keyboard_send`'s limit, ~1,000 characters); host-tested in
  `test_macro.c`. Shortcut letters press the key that types that letter on
  the chosen layout (Ctrl+Z on German = the Y key position).
- The web page's **Macro Pad keys** is a visual editor (no hand-written
  file): keys on 4 x 3 pages like the Sticky, each a list of steps - Type
  Text (multi-line: line breaks become {Enter}), Open a Program or Website
  ({Win+R}{Wait}"target"{Enter}), Press Keys, Wait, Media Key, or "As
  written" for anything it can't show. Load From / Send to the Sticky over
  USB (the file manager's put/get, `putFile` / `getFile`), Open a File /
  Save a Copy, drafts kept in localStorage. It reads files back into the
  same steps (round trip of the samples is exact - check after changing
  either side). `tools/make_site.py` fills the page's samples from
  `macro_defaults`, so they never drift.
- Media keys (v0.12.0): a consumer-control report (ID 2) after the keyboard
  report in the HID map; `{Mute}` etc. compile to `KEY_MEDIA_MOD` steps.
  Changing the report map later means computers must pair again.
- `macro_compile` -> keystrokes -> `ble_keyboard_send` (text typing goes the
  same way). 4 x 3 keys a page (landscape), < > for more, up to 48. Errors
  ("Line 7: Unknown key") go in the title bar.
- Later (planned): editing the keys over Bluetooth, without the cable.

## New Password (v0.13.0)
- Home tile "New Password" (`main/app_generator.c`): 16 to 256
  characters (Tom, 2026-12-31: 32 was too short, and a key that steps through
  the lengths is poor: it opens a menu, `ui_choice_screen_show`; the choice is
  kept in NVS) from the hardware RNG (rejection sampling, at least one lower,
  upper, digit, symbol), no look-alikes (0 O o 1 l I |), symbols every layout
  types. Shown big, typed with Type It. Nothing saved (the vault is read
  only); wiped on leaving and by the wipe hook.

## Emergency QR (v0.14.0)
- "QR Code" key on a password's page (`show_qr` in `main/app.c`,
  `ui_qr_screen_show`): the password as a QR code, or a Wi-Fi join code
  (`WIFI:T:WPA;S:..;P:..;;`, `\ ; , : "` escaped) when the entry's URL is
  `wifi:<network name>`. Closes itself after `UI_QR_SECONDS` (15) so it
  doesn't stay on the e-paper. Encoded with LVGL's bundled qrcodegen into
  our own L8 canvas (not `lv_qrcode`, which keeps an unzeroed copy of the
  data); stack buffers and pixels are zeroed. Up to QR version 10.

## Clock
- 2FA needs UTC: the web flasher's "Set the clock" sends `time <unix s>`
  over USB serial (`main/console.c`, answer `time ok`). The PCF8563 clock
  chip keeps it (`bsp_rtc_*`). BLE time sync: no (Windows / Android
  offer none without an app; Tom declined a phone app, 2026-12-17).
- Clock over Wi-Fi (v0.18.0, `main/clock_sync.c`): no Wi-Fi settings of its
  own - after an unlock, the vault's entries with URL `wifi:<network>`
  (the QR Code key's Wi-Fi entries) are copied to PSRAM, scanned for,
  the strongest known one joined (WPA2+, `WIFI_STORAGE_RAM`), SNTP from
  pool.ntp.org / time.google.com, clock chip set, Wi-Fi stopped and
  deinitialised. At most once a day (NVS `clock`/`last`), a failed try
  waits an hour (`tried`). Station only, nothing listens; copies wiped
  after and by the wipe hook. Never log a network password.

## USB file manager
Tom, 2026-12-16: no more swapping the SD card; replace the vault file safely.
- `main/files.c` (commands in `files.h`), driven by the flasher page's
  "Files on the Sticky" (Web Serial, 115200, a line per command, base64
  chunks of 3 KB each acked). Only plain names in `vault/` (no folders).
- A send is held in PSRAM, checked (size + SHA-256; a `.kdbx` must pass
  `kdbx_parse_header`, so a KDBX 3 file or Argon2 > 6 MB is refused), written
  as `<name>.part`, read back and checked, then swapped in (`.bak` of the
  old one, rename, delete `.bak`); `recover()` undoes a swap cut off by a
  power loss. Never write the vault in place.
- Replacing or deleting a `.kdbx` locks the vault under `ui_lock()`
  (`app_vault_file_changed()`), refused while an unlock runs (`app_busy()`).
  The page sends a `.kdbx` as `vault.kdbx`.
- USB is a cable, not a radio: no Wi-Fi / BLE file transfer for the vault.
- **USB lock (v0.24.0, `main/usb_lock.c`)**: files, `logdump` and `owner` work
  only while unlocked or in Dev Mode; else "<command> fail Unlock the Sticky
  first." (the page waits and asks again). Always allowed: `time`, and sending
  the first `.kdbx` to a card without one. Limits to be honest about: the card
  can still be pulled out and read (the vault file is encrypted), live log
  lines still print on the port, and USB flashing / reading the chip's memory
  is only stopped by flash encryption + Secure Boot.
- **Dev Mode** (Tom, 2026-12-31: a button, so Claude can work on it): home page
  key, only while unlocked; USB open while locked, kept across restarts (NVS
  `devmode`/`start`), 24 hours, shown on the PIN page and lock screen. It never
  bypasses the PIN. Ask Tom to turn it on before reading the log over COM3.
- Host-tested: `tools/host_tests/test_files.c` (stubs in `files_stubs/`).

## Tests
- Plain-C logic (TOTP, KeePass parsing, the USB file manager; keymaps later) has no ESP
  hardware calls and is host-tested: `tools/host_tests/run.sh <mbedtls dir>`
  (CI uses mbedTLS 3.6.2, the version in ESP-IDF 5.4). TOTP is checked
  against the RFC 4226 / RFC 6238 test values; the vault against KeePass
  files made by pykeepass (`tools/host_tests/kdbx/make_fixtures.py`,
  password "correct horse 9!"), plus damaged / cut files and XML fuzzing.

## Toolchain
- Outside code is pinned (v0.24.0): GitHub Actions by commit, ESP-IDF and
  mbedTLS by tag + commit check, and esp-web-tools by SHA-256, served from our
  own site (`tools/make_site.py`), never from a CDN.
- ESP-IDF v5.4.2, target esp32s3. LVGL 9.6.1 from GitHub via
  `components/ui/idf_component.yml`; `dependencies.lock` is committed.
- Building on Windows: git's line-ending conversion makes the LVGL download
  fail its hash check ("component lvgl is corrupted"). Set
  `$env:GIT_CONFIG_COUNT=1; $env:GIT_CONFIG_KEY_0="core.autocrlf";
  $env:GIT_CONFIG_VALUE_0="false"` before `idf.py build`, and delete
  `managed_components/lvgl` and the ComponentManager cache if it already failed.
- CI (`.github/workflows/build.yml`) installs ESP-IDF from GitHub (cached;
  not the Docker image - Docker Hub rate limits failed builds) and builds
  every push, and keeps the
  firmware (incl. a merged `sticky-vault-factory.bin` to flash at 0x0).
- Web flasher (Tom, 2026-12-16: "like the other CYD projects"):
  https://tomtombombadil.github.io/Sticky-Vault/ - `web/index.html` +
  `tools/make_site.py`, deployed by CI's `pages` job on every push to main
  (ESP Web Tools, chipFamily ESP32-S3) with the SEPARATE pieces from
  `flash_args` (bootloader, partition table, OTA data, app) and
  `new_install_prompt_erase: true` (an unticked "Erase device" box; the
  page says leave it unticked). NEVER false: ESP Web Tools then erases the
  whole flash on every install of firmware without Improv Serial (v0.15.1
  got this wrong; Tom's PIN was asked for again after v0.17.0) - and never
  the merged factory image: merge_bin fills the gap at 0x9000
  (NVS) with 0xFF, which wiped the PIN set-up, device key, pairings and
  settings on every update (fixed v0.15.1; Tom, 2026-12-16: a reflash must
  keep the PIN - asking for the old one is right, a new one is not).
  `make_site.py` refuses a piece that overlaps NVS. A new PIN always needs
  the master password (`vault_set_pin` only after `vault_unlock_password`).
  Keep its "What this build does" list current with each change.
- "The Sticky's log" on the flasher page (2026-12-17): Web Serial view of
  everything the firmware prints, with Copy - ask Tom for it when
  something fails on his hardware (or read it over the COM port with
  `logdump` when the Sticky is plugged into this PC). So logs must never hold secrets.
- Bump `VERSION` (semantic versioning) with every firmware change on main.

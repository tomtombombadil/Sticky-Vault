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
  encryption"): Argon2id 6 MB, parallelism 1, rounds raised until the
  one-time unlock after an edit takes as long as he accepts (the Sticky
  shows "Opened in N s" on Choose a PIN, and the home page always shows
  the last one, kept in NVS - Tom missed the one-off message), plus a long master password. Don't recommend
  weaker settings; AES-KDF only as a fallback (weak against GPUs). TOTP from KeePassXC's `otp` field or `TOTP Seed` /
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
- Nearby Devices (v0.16.0, Connect Phone v0.17.0; Tom, 2026-12-16: "a user can be paired with
  their PC, and detect their phone in their pocket as a second factor" -
  replaces v0.10's "a paired computer must be connected"): a page from the
  Bluetooth page's "Nearby Devices" key. Up to 3 trusted devices
  (`components/ble/ble_nearby.c`, NVS `nearby`), heard by a passive scan
  (observer role, 30 ms of every 100 ms, only while unlock needs it or the
  page is open). A phone changes its address, so "Add a Phone" opens a
  pairing window (`ble_keyboard_pair_nearby`; a connected computer steps
  aside): the phone pairs with the passkey like a computer, the Sticky keeps
  its identity address + IRK, deletes the bond and disconnects; the page
  then tells the owner to Forget "Sticky Vault" on the phone. Its rotating
  addresses are resolved with `ble_rpa.c` (Core spec ah(), host-tested
  against the spec's sample data). "Add From Scan" lists fixed-address
  devices (watches, tags) heard in the last 30 s. Modes (NVS
  `unlock`/`presence`): 0 anywhere, 1 PIN only while one was heard in the
  last 30 s (checked before the PIN, no try counted), 2 + `bsp_secure_sleep`
  after 15 s unheard while unlocked (was 60; Tom, 2026-12-17: lock soon after the phone leaves). No trusted device = not required (no
  lock-out); the master password always works. Limits to tell Tom: iPhones
  advertise all the time; some Android phones / watches only now and then,
  so they may not count as nearby.
- **v0.22.0 (Tom, 2026-12-19, v0.21.0 test):** Windows never connected
  while pairing was open (no connection in the Sticky's log, "Try again"
  at once), and Tom: "Only one side should confirm the pairing". He chose
  (card) "Just click Connect on the PC": computers pair with NO code
  (Just Works, IO cap NoInputNoOutput, MITM off - set only while the
  computer window is open; otherwise Display + Yes/No + MITM). The gate
  is the window: a NEW pairing (peer not among the bonds saved when the
  link connected, `link_t.known`) counts only while the computer window
  is open, first one only; any other new pairing is deleted at once and
  the link dropped. Phones keep code comparison. Back to the public
  address always (v0.21's random static address is erased from NVS).
  "Add a Phone" drops the phone right after it learns its key, which
  Android shows as a failed pairing - to redo.
- Audit fixes (v0.21.0, Tom asked for a full review 2026-12-19): an open
  vault now locks (secure sleep) after 5 idle minutes on USB power too -
  before, the cable kept it open forever; a locked Sticky on USB stays on.
  The Wi-Fi clock sync waits while a pairing or typing is going on (shared
  radio). A refused deep sleep restarts (the screen and card were already
  off). The card is unmounted under the SPI lock before sleep.
- **v0.21.0 - keyboard rewritten (Tom, 2026-12-19: "doesn't work worth
  crap ... write the code correctly")**. Tom's v0.20 log: after an erase
  his PC (still holding its old pairing) started a pairing every ~2 s
  and the Sticky refused each (window closed) - the stale-bond loop.
  Now: (1) a Sticky with no saved computers uses a random static address
  kept in NVS (`kbd`/`addr`; `choose_address`), so after any erase the PC
  sees a new device; one with saved computers on the public address keeps
  it. (2) The Bluetooth page says "A computer is trying to pair..." when a
  pairing was refused outside the window (`pair_refused_recently`).
  (3) The HID database stays esp_hid's (it typed on Tom's PC in v0.15;
  handles unchanged, pairings stay valid), but key reports are notified
  by us (`ble_gatts_notify_custom`) to the computer's own link, handles
  from the Report Reference descriptors (`register_cb` wraps esp_hid's
  registration callback). Never `esp_hidd_dev_input_set()`: esp_hid
  tracks only the LAST link and marks "not connected" when any link drops.
  (4) Two links (`LINKS_MAX` 2): the computer stays connected while
  another device pairs (v0.20 kicked it; Windows reconnected in a loop).
  Advertising: none while any link is still securing or a code is up;
  with a computer connected only in the pairing window. (5) Typing:
  ready when the keyboard report is on (SUBSCRIBE incl. RESTORE), or a
  saved computer's link has been secure 300 ms; after a first pairing it
  waits up to 10 s for the subscribe, then types anyway. One log line per
  job: reports sent / retried / failed + last error. (6) Housekeeping and
  start-up run on our own `ble_tick` task (6 KB), not the esp_timer task
  or esp_hid's 4 KB event task. Flasher (same release): Get the Sticky's
  log resends `logdump` until it starts, keeps a partial log, and Copy /
  Download refuse an empty box (Tom got a 0-byte file).
- **v0.20.0 - the keyboard rebuilt on ESP-IDF's esp_hid_device example**
  (Tom, 2026-12-17: v0.19's password keys "click but do NOTHING"; told to
  stop patching and follow a proven reference, as close to stock as
  possible). ONE Bluetooth link (the computer's, or a phone while it is
  being added); no advertising while connected; key reports through the
  stock `esp_hidd_dev_input_set()`; the example's security settings plus
  `sm_sc_only` and our own owner-confirmed pairing window (the example
  auto-accepts: never). Cause of "nothing typed": v0.18.4-v0.19 waited for
  BLE_GAP_EVENT_SUBSCRIBE, which a saved Windows computer never sends again
  on reconnect (it remembers; NimBLE's CCCD restore didn't fire) - taps
  waited 10 s and were dropped with no message. Never gate typing on the
  subscribe event again: only right after a first pairing it waits for it
  (up to 10 s). The title bar now reports how a job ended ("Typed", "Not
  typed: no computer connected", `ble_keyboard_on_done` ->
  `app_type_done`). Every key report is logged by number and result,
  never its key. Connect Phone is PAUSED (Tom chose, 2026-12-17): linked
  `nearby` entries become listened-for at start (`ble_nearby_unlink_all`,
  bonds deleted); the Nearby page has Add a Phone / Add From Scan / mode.
  During any pairing window a saved computer that reconnects is dropped
  until the window closes; opening the computer window drops the
  connected computer. The notes below about two links describe v0.17-v0.19.
- Three kinds of trusted device (Tom, 2026-12-17: Android user, no phone
  app wanted, offer all three - "someone out there will refuse to pair
  this with their phone"): **Connect Phone** (v0.17.0) pairs like a
  keyboard and STAYS connected (bond kept, `linked` in the `nearby` entry;
  the Sticky never types to it; present while connected + 2 s grace, so
  Auto Lock acts within seconds; 2 s supervision timeout asked; on
  Android the owner turns on "Use on-screen keyboard" once, or the phone
  hides its own keyboard), **Listen For Phone** (the IRK flow above) and
  **Add From Scan** (tags, watches). Two links (`LINKS_MAX`,
  `CONFIG_BT_NIMBLE_MAX_CONNECTIONS=2`): the computer and a connected
  phone; a link's role is set once it is secure. No advertising while a
  link is still new (pairing / securing) - v0.17.0 advertised again at once
  on connect and Tom's PC pairing broke (Windows asked for the code, the
  Sticky showed none); fixed v0.18.1. Also v0.18.1 (a phone pairing crashed v0.17.0):
  `CONFIG_BT_NIMBLE_MAX_CCCDS=48` (default 8 overflowed with 2 HID hosts and
  the round-robin store deleted the oldest bond) and a 7 KB NimBLE host
  stack (the GAP callback writes NVS). The boot log names a crash /
  watchdog / brownout that ended the last run. Reports are notified
  to the computer's link only (`send_report`, handles from the Report
  Reference descriptors) - esp_hid's `input_set` sends to whichever link
  connected last, never use it. One computer at a time (a second one is
  dropped; a newly paired one takes over).
- v0.18.2 (Tom's v0.18.1 log): (1) the crash when a phone connected while
  the PC was: NimBLE's `slave_conn[]` / `g_max_*[]` are indexed by the
  controller's connection handle and sized MAX_CONNECTIONS + 1; the S3
  controller numbers links by activity (adv + scan + links), so the phone
  got handle 3 and `slave_conn[3] = 1` overwrote `ble_gap_update_entries`
  (crash in `ble_gap_update_timer`). `CONFIG_BT_CTRL_BLE_MAX_ACT` and
  `CONFIG_BT_NIMBLE_MAX_CONNECTIONS` must stay EQUAL (both 5); our own
  limit is `LINKS_MAX` 2. (2) No advertising while the computer is
  connected unless a pairing window is open or a Connect Phone is away
  (`adv_wanted`, re-checked every second): Tom's PC dropped its link
  ~12-15 s after each connect (reason 520) while the Sticky kept
  advertising. (3) A saved computer coming back during the phone's window
  keeps its link if the other one stays free (v0.18.1 kicked it every
  second, crowding out the phone); a new pairing counts only on the link
  its code was shown for (`s_pair_conn`). (4) IO capability Display +
  Yes/No: phones and Windows show the same code as the Sticky (numeric
  comparison) - the owner taps Codes Match / Codes Differ (the device
  pages' first two keys) - because with display only Tom's Android phone
  showed its own code and pairing failed (SM error 4). (5) Connection
  parameters (`tune_link`, up to 4 tries 5 s apart): the computer 7.5-15 ms,
  latency 0; a connected phone 30-50 ms, 2 s timeout.
- v0.18.3 (Tom's v0.18.2 test): Forget left the computer saved -
  `ble_gap_unpair` returns BLE_HS_EBUSY while advertising or scanning, so
  never use it: `ble_keyboard_unpair` terminates the link and deletes the
  store records itself (Forget on both pages). Code comparison: the Sticky
  beeps and its text says to tap Codes Match AND click Connect on the
  other device within 30 s (Tom only clicked on the PC; NimBLE's 30 s SM
  timeout then failed it, status 13). Never auto-accept on the Sticky: its
  own confirmation is what stops a stranger pairing during the window.
  Flasher: Web Serial sets RTS off before DTR (both in one call reset the
  Sticky through the auto-reset circuit when the log or files opened).
- v0.18.4 (the research in `docs/BLUETOOTH.md` - read it before any BLE
  change): typing waits until the PC link is secure AND the host has
  subscribed to the keyboard report (BLE_GAP_EVENT_SUBSCRIBE, incl.
  RESTORE; `kbd_sub`), +300 ms; a tap while a saved computer reconnects is
  queued for up to 10 s (`ESP_ERR_NOT_FINISHED` -> "Types when the
  computer connects"). Advertising: limited-discoverable only while a
  pairing window is open, otherwise connectable non-discoverable; 20-30 ms
  while pairing and for 30 s after start / a disconnect, else 100-150 ms.
  `CONFIG_BT_NIMBLE_SM_LVL=2` (HID characteristics need encryption; 3
  doesn't compile in IDF 5.4.2's ble_svc_hid.c). `ble_keyboard_unpair`
  pauses the scan and advertising and calls `ble_gap_unpair` (clears the
  radio's resolving list), records deleted directly if that fails.
  `ble_nearby_pause_scan` while typing / unpairing (the pause doesn't count
  as unheard); the nearby scan accepts radio-resolved identity addresses
  (types 2 / 3). Not done yet: a fresh random identity address after the
  bond store is wiped (docs/BLUETOOTH.md item 6).
- v0.18.5 (Tom, v0.18.4: Windows showed the code with only Connect and he
  expected to type it): the IO capability is set per window -
  `ble_keyboard_pair` (computers) Display Only = passkey entry, the owner
  types the Sticky's code on the PC; `ble_keyboard_pair_nearby` (phones)
  Display + Yes/No = numeric comparison (Codes Match). NimBLE reads
  `ble_hs_cfg.sm_io_cap` when each pairing starts. Bonds: 7 = 3 computers (oldest trimmed after a new one) + 3
  phones + 1 spare; the Bluetooth page lists computers only. A phone app
  (always-on link + clock) was offered and declined (Tom: no app).
- v0.18.6 (Tom, v0.18.5: Windows said "Try again" at once, no code):
  computers are back to Display + Yes/No (numeric comparison) - Windows
  offers Display + Yes/No, so a display-only Sticky got a code-less (Just
  Works) pairing, which is refused. (Overturned in v0.22.0: that "Try again" came before any connection.)
  The screen says "Nothing to type", Connect on the PC + Codes Match here;
  a refused code-less pairing is explained on the Bluetooth page. Every link
  event is logged in words (disconnect reasons, security outcome + SM
  error, connection parameters). Load off core 0 (Bluetooth): the nearby
  scan uses the radio's duplicate filter, restarted every 5 s (it passed
  every advertisement up, each AES-checked), and runs only for listened-for
  devices (not Connect Phones); the touch task runs on core 1; advertising
  beside a connected computer is 500-700 ms. PC link asks 11.25-15 ms, 5 s
  timeout; 2 / 4 / 6 keys per interval.
- Pairing rebuilt (v0.19.0; Tom, 2026-12-17: the v0.18 pairing "doesn't
  work, is confusing, is WAY harder than it should be ... It should behave
  like all their other bluetooth devices"; no typing on the Sticky, ideally
  no typing at all): each step is its own page (`ui_pair_screen.c`,
  `ui_pair_wait_show`) with fixed keys, driven by `pair_poll` in
  `main/app_bluetooth.c`: Ready to pair (Cancel) -> the code page
  (`ui_pair_code_show`: the code alone, 120 px, centred, then "Does this
  code match the one on the computer?", keys "No, don't connect" |
  "Yes, connect" - Tom's exact words, 2026-12-17) -> Pairing... -> "Paired"
  and nothing else (Done) or Not paired with the reason (Try Again / Done).
  The Bluetooth page's keys never change (Pair with Computer, Keyboard, Typing,
  Nearby Devices); Connect Phone / Listen For Phone use the same pages.
  IO capability Display + Yes/No for every window (numeric comparison with
  Windows and Android; a keyboard-only device gets a code to type there).
  Never Keyboard Only (Tom refused typing on the Sticky) and never Display
  Only (Windows then pairs code-less). `ble_keyboard_answer_code`,
  `status.code_kind / code / code_answered / pair_result`. Never auto-accept.
  One pairing at a time (Tom: "Make sure the same code is not offered to
  other nearby devices ... Another device connecting would be
  catastrophic"): once a code is up for one link, other pairings are
  refused, other new links dropped, advertising stops, and the window
  closes after that one pairing whatever the outcome. The code font
  `components/ui/ui_font_code_120.c` is digits + space only (Montserrat
  SemiBold, OFL, via lv_font_conv).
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
  long-press or drag anywhere); only the changed area is converted;
  refreshes coalesce. Keys give a short buzzer click.
- Sleep shows a non-secret lock screen (padlock, "Locked", "Tap the AI
  button to wake") via `bsp_set_sleep_screen`, after the wipe hooks (Tom:
  put something on the screen, not blank white). Plain white, no grey
  bands (Tom, 2026-12-16).
- No scrolling: long lists page with < > keys (6 rows / 3 codes a page).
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
- AI button: a tap (on release, under 1 s) locks and sleeps, a tap wakes
  (Tom, 2026-12-16; was a 2-second hold). Held 3 s: "Restarting..." screen,
  wipe hooks, `bsp_restart()` (latch held through the reset), like a phone
  (Tom, 2026-12-16). The press that woke or restarted the board is ignored
  until let go.
- PC preview (Claude's side, Linux): `tools/preview/build.sh
  managed_components/lvgl <out>` renders the screens with the same rules.
  Re-render and look after any screen change.

## Bluetooth keyboard (v0.8.0)
- Read `docs/BLUETOOTH.md` (Windows / Android / NimBLE pitfalls, researched
  2026-12-17) before changing any Bluetooth code, and keep it current.
- `components/ble`: `ble_keyboard.c` (NimBLE + esp_hid, HID report ID 1,
  8 bytes) and `keymap.c` (US / UK / German / French, host-tested in
  `tools/host_tests/test_keymap.c`: every printable ASCII types on every
  layout). Adding a layout = a table there plus a test.
- Security: LE Secure Connections with a code (MITM): numeric comparison
  (both screens show it, the owner confirms on both), or passkey entry
  from a keyboard-only device; bonding. Computers: Just Works since
  v0.22.0 (Tom's choice), only inside the window. Pairing is
  refused unless a pairing page's 2-minute window is open
  (`ble_keyboard_pair`); Cancel closes it. Text is typed only over a
  bonded + encrypted + authenticated link; an unsecured link is dropped
  after 20 s. Max 3 computers (oldest dropped). The typed copy is wiped after
  typing and by the wipe hook; never log what is typed.
- The UI stays Bluetooth-free: `ui_bluetooth_screen.c` shows a view the app
  fills (`main/app_bluetooth.c`), polled twice a second, labels changed only
  when they differ. Type notes ("Typed", "No computer connected") go in the
  title bar (`ui_bar_note`).
- Device names (v0.15.2, Tom: "Work PC", "My Phone"...): tap a saved
  device's row to name it (our key grid, 20 characters, printable ASCII).
  NVS namespace `btnames`, key = the address as 12 hex digits; removed on
  Forget; shown instead of "Device N (...AC:2D)" and in "Connected to ...".
- Reliable typing (v0.15.3, Tom's first test: the first Type repeated the
  last letter ~100 times - a lost key release - and hung): reports go no
  faster than the connection interval, a failed report is retried (never
  skip a release while the link lasts), each job starts and ends with "all
  keys up", typing waits 1.5 s after a link becomes secure, and NimBLE has
  24 msys-1 buffers. Speed (v0.18.2, Tom: v0.18.1 was "like watching paint
  dry"): a key's press and release are queued together, then one
  connection interval (1, 2 or 4 keys per interval as it is <16, <32 or
  longer ms); Slow = 60 ms gaps. The log says "typed N keys in M ms (K a
  second, link interval I ms)" - counts only, never what was typed.
- Entry page (Tom, 2026-12-16): big keys - a 2 x 3 grid beside the entry
  (Login, Username, Password, Show Password, QR Code, Back), montserrat 28,
  no "Type" in the names.
- Typing: Login = user name, Tab, password, Enter; a tapped 2FA row
  types the digits only (no Enter).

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
- Home tile "New Password" (`main/app_generator.c`): 16 / 20 / 24 / 32
  characters from the hardware RNG (rejection sampling, at least one lower,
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
  No unlock is needed for file commands (the card itself can be pulled out
  and read anyway; the file is encrypted).
- Host-tested: `tools/host_tests/test_files.c` (stubs in `files_stubs/`).

## Tests
- Plain-C logic (TOTP, KeePass parsing, the USB file manager; keymaps later) has no ESP
  hardware calls and is host-tested: `tools/host_tests/run.sh <mbedtls dir>`
  (CI uses mbedTLS 3.6.2, the version in ESP-IDF 5.4). TOTP is checked
  against the RFC 4226 / RFC 6238 test values; the vault against KeePass
  files made by pykeepass (`tools/host_tests/kdbx/make_fixtures.py`,
  password "correct horse 9!"), plus damaged / cut files and XML fuzzing.

## Toolchain
- ESP-IDF v5.4.2, target esp32s3. LVGL 9.6.1 from GitHub via
  `components/ui/idf_component.yml`; `dependencies.lock` is committed.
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
  something fails on his hardware. So logs must never hold secrets.
- Bump `VERSION` (semantic versioning) with every firmware change on main.

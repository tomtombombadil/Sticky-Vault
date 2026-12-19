# Bluetooth on the Sticky: what works, what bites

A practical guide for the Sticky Vault's Bluetooth LE keyboard (HID over GATT)
on Windows PCs and Android phones, with NimBLE on the ESP32-S3 (ESP-IDF
v5.4.2). Written 2026-12-17 after the v0.17 - v0.18 hardware tests. Each
point says how sure it is:

- **[source]** checked in the NimBLE / ESP-IDF v5.4.2 source we build with
  (`esp-nimble` commit `0225775`, the submodule of IDF v5.4.2).
- **[spec]** Bluetooth Core / HOGP specification or Microsoft's published
  accessory guidelines.
- **[reported]** seen by other developers (forums, issue trackers); likely but
  not proven for our setup.
- **[test]** our best reading; confirm on Tom's hardware with the log.

## 1. Pairing method and IO capabilities

| Sticky IO cap | Windows (KeyboardDisplay) | Android (DisplayYesNo / KeyboardDisplay) |
|---|---|---|
| NoInputNoOutput | Just Works (one click, no code) | Just Works |
| DisplayOnly | Passkey: Windows asks you to type the Sticky's code | Passkey entry; some phones show their own code instead and fail (Tom's phone, SM error 4) |
| **DisplayYesNo (ours)** | **Numeric comparison**: both show the same code, confirm on both | **Numeric comparison** |

- [spec] With LE Secure Connections and both sides able to show a code and
  answer yes/no, the method is numeric comparison. Both sides must confirm
  **within the 30 s Security Manager timeout**, counted from the start of
  pairing - not from when the code appears. A missed tap on either side ends
  in SM timeout / "try connecting your device again".
- Just Works is what the popular Arduino `ESP32-BLE-Keyboard` libraries use
  and why they "just pair". For a device that types passwords it is not good
  enough (no protection against a man in the middle while pairing). Keep
  MITM + Secure Connections only; the owner-opened pairing window plus the
  code comparison is the protection.
- [spec] Microsoft: accessories should support Secure Connections and never
  accept an encryption key under 8 octets; use the largest (16). NimBLE with
  `sm_sc_only = 1` does this.
- [measured, Tom's Windows PC, 2026-12-17] DisplayOnly on the Sticky
  (v0.18.5) did NOT give Windows' "type the code" box: Windows answered
  "Try again" at once, with no code anywhere - it paired as Just Works
  (Windows offered DisplayYesNo for this pairing), which the Sticky
  refuses. So the table's DisplayOnly row is wrong for Windows' Settings
  pairing: keep DisplayYesNo for computers too. Windows then shows the code
  with a Connect button - nothing to type; the Sticky's screen must say so.
- [measured, Tom's PC + Sticky log, 2026-12-19] The entry above was a
  guess, and probably wrong: in v0.21.0 Windows also said "Try again" at
  once, and the Sticky's log showed Windows had NOT connected at all - so
  that answer comes before any pairing and says nothing about the IO
  capability. v0.15 (Display Only, public address) paired with this same
  PC by typing the Sticky's code there. Tom wants one side to confirm and
  chose one click on the PC: v0.22.0 pairs computers Just Works (no code),
  only inside the Sticky's pairing window (a new pairing outside it is
  deleted at once), and goes back to the public address (v0.21's random
  static address was the one new thing when Windows stopped connecting).
- [v0.19.0] The comparison is its own page on the Sticky: the code big and
  centred, "Does this code match the one on the computer?", No, don't
  connect / Yes, connect - like pairing two phones. Only one device can be
  pairing: once its code is up, other pairings are refused, other new
  links dropped and advertising stopped. A numeric-comparison code comes
  from that link's own key exchange (both sides' public keys and nonces),
  so it is new each time and no other device would show it. Tom refused typing on the Sticky (Keyboard Only), and
  Display Only gives Windows no PIN box (code-less pairing, refused).
- Never auto-accept the comparison on the Sticky. Beep and show clear text
  ("Does this code match the one on the computer?").

## 2. GATT security level: let the HID service demand encryption

- [source] `ble_svc_hid.c` adds `READ_ENC` / `READ_AUTHEN` (and the write
  equivalents) to every HID characteristic only when
  `MYNEWT_VAL(BLE_SM_LVL)` is 2 or 3. IDF's `CONFIG_BT_NIMBLE_SM_LVL`
  defaults to **0**, so with our `sdkconfig.defaults` the Report Map, the
  input reports and their CCCDs can be read and subscribed **without
  encryption**.
- [spec] HOGP requires the HID service to be used over an encrypted link.
  The normal flow is: host reads the Report Map, gets "Insufficient
  Authentication", and starts pairing / encryption itself. That is how
  Windows and Android expect a keyboard to behave.
- Recommendation: `CONFIG_BT_NIMBLE_SM_LVL=3` (authenticated + encrypted;
  level 4 is not handled by `ble_svc_hid.c`'s `#if`). Attribute handles do
  not change, so existing pairings stay valid. [test] Pair a PC and the phone
  again after the change to be sure.

## 3. Bonds that only one side still has (stale bonds)

Two cases, both look like "it won't connect":

1. **The Sticky forgot, the PC did not** (flasher "Erase device", NVS wiped,
   or Forget on the Sticky). [reported] Windows keeps auto-connecting and asks
   for encryption with the old key; the Sticky answers "key missing" and the
   link drops. Windows shows the device as *Paired* but never *Connected*, and
   **Add a device does not list it again** because Windows thinks it already
   has it. Only *Remove device* in Windows' Bluetooth settings clears it.
   - Firmware help: when the bond store is empty and NVS has no saved
     identity, use a fresh **static random address** (generated once, kept in
     NVS next to the bonds) instead of the chip's public address. After a
     wipe the Sticky is then a *new* device to Windows and pairs at once; the
     old entry is harmless. [reported] Windows caches LE devices by address
     (Microsoft Q&A: `FromBluetoothAddressAsync` returns null after unpair
     until the address changes).
   - **Done in v0.21.0** (`choose_address` in `ble_keyboard.c`). Seen on
     Tom's PC (log, 2026-12-19): after an erase Windows started a new
     pairing every ~2 s on its own (numeric comparison, action 4) and the
     Sticky refused each because the window was closed. The Bluetooth page
     now says so.
2. **The PC/phone forgot, the Sticky did not.** [source] NimBLE raises
   `BLE_GAP_EVENT_REPEAT_PAIRING`; returning `RETRY` after deleting the old
   bond lets it pair again. We allow that only while the pairing window is
   open - correct, but the on-screen text should tell the owner to open the
   window first.

## 4. Forgetting a device properly

- [source] `ble_store_util_delete_peer()` deletes the keys and CCCDs from the
  store but **does not remove the peer's IRK from the controller's resolving
  list**. Only `ble_gap_unpair()` does, and it returns `BLE_HS_EBUSY` while
  advertising or scanning is active (this is why v0.18.2's Forget failed).
- [source] When a bond is written, `ble_store_write_peer_sec()` adds the
  peer's IRK to the controller list (`ble_hs_pvcy_add_entry`, which also
  briefly *stops advertising and scanning* - `ble_gap_preempt`). The list is
  rebuilt from the store only at the next start.
- So, to Forget: stop advertising (`ble_gap_adv_stop`) and the nearby scan
  (`ble_gap_disc_cancel`), call `ble_gap_unpair()`, then restart both. Using
  `ble_store_util_delete_peer()` alone leaves a stale resolving entry until
  reboot; if that phone pairs again with a new IRK the controller keeps the
  old one (adding an existing identity is refused) and the phone stops being
  recognised.
- [source] Same trap in **Listen For Phone**: pairing puts the phone's IRK in
  the controller list, then the bond is deleted, but the IRK stays until
  reboot. With address resolution on (NimBLE turns it on at start, device
  privacy mode), scan reports for that phone then arrive **already resolved**
  - address type `BLE_ADDR_PUBLIC_ID` (2) or `BLE_ADDR_RANDOM_ID` (3) with the
  identity address - not as an RPA. Code that only matches RPAs against the
  IRK, or only accepts types 0/1 as fixed, will not see the phone until the
  Sticky restarts. Either remove the entry (`ble_gap_unpair` as above) or
  accept types 2/3 as "identity address = match".

## 5. Advertising

- [spec] Microsoft: accessories meant to bond with Windows should use
  **Limited Discoverable** mode and limit General Discoverable.
- Advertise as discoverable **only while the pairing window is open**
  (`BLE_HS_ADV_F_DISC_LTD`, `BLE_GAP_DISC_MODE_LTD`, fast interval 20-30 ms).
  Outside the window advertise **connectable but non-discoverable**
  (`disc_mode = NON`, no discoverable flag) so saved PCs and phones can
  reconnect but Windows' *Add a device* and Android's *Pair new device* don't
  list a Sticky that will refuse them. [test] Today the Sticky advertises
  general-discoverable all the time; adding it in Windows while the window is
  closed is a sure "try connecting your device again".
- Reconnection speed: [reported] Apple's QA1931 (the only published numbers)
  - 20 ms for the first 30 s, then 152.5 ms / 211.25 ms / 318.75 ms ... Do a
  fast burst (20-30 ms for 30 s) after boot, wake and every disconnect, then
  slow down.
- Optional, nice for Windows: **Swift Pair** - Microsoft vendor data
  (company ID 0x0006) in the advertisement during the pairing window makes
  Windows pop up "New keyboard found - Connect". Layout on Microsoft's
  "Bluetooth Swift Pair" page (LE-only payload, RSSI byte 0x80, must be the
  last AD element). Only during the window.
- Don't advertise while a link is still pairing / securing (v0.17 broke
  Windows pairing that way) - keep.
- Advertising while a PC is connected: only when a second link is really
  wanted. Keep the rule from v0.18.2 [test - Tom's PC dropped with 520 while
  we advertised; not confirmed to be the cause].

## 6. Typing: when is the PC really listening?

- [source] `ble_gatts_notify_custom()` sends whether or not the host has
  subscribed to that report (it never checks the CCCD). A report sent before
  Windows enables notifications is **silently dropped by Windows**.
- [reported] Nordic's nRF Desktop keyboards gate the first report on the
  subscription and still add a 500 ms first-report delay for this reason.
- [source] On a bonded reconnect NimBLE restores the saved CCCDs as soon as
  the link is encrypted and raises `BLE_GAP_EVENT_SUBSCRIBE` (reason
  `RESTORE`); on a first pairing the event comes when Windows writes the CCCD
  after discovery, which can be seconds later while the HID driver installs.
- So: track `BLE_GAP_EVENT_SUBSCRIBE` for the keyboard (and media) input
  report handles, `cur_notify == 1` on the computer's link. Start typing only
  then (plus ~100-300 ms); don't use a fixed delay after encryption. If the
  owner taps Type before that, **queue** the job and start it when the link
  is ready (give up after ~10 s with a note), rather than refusing it - "the
  first taps were ignored".
- Send rate: at most a few reports per connection event; retry a report the
  stack has no buffer for and **never drop a key release**. Start and end
  every job with an all-keys-up report.

## 7. Connection parameters

- [spec] HOGP: fast interval range 7.5-50 ms; a host may reject an update
  and the device should wait before asking again. Microsoft: accessories
  should support parameter requests and **cope with whatever Windows picks**.
- [reported] Windows commonly gives HID devices 7.5-15 ms on its own;
  Android's choice varies by phone (often 30-50 ms, briefly 7.5 ms during
  discovery).
- Ask once the role is known: PC 7.5-15 ms, latency 0, timeout 4-5 s. A
  phone that is only "present": 30-50 ms (or longer), latency 0-4, timeout
  ~2 s (timeout must exceed `(1 + latency) x interval x 2`).
- Pace typing from the interval actually in use (`conn_itvl` after
  `BLE_GAP_EVENT_CONN_UPDATE`), and log it - the log line "typed N keys in M
  ms (link interval I ms)" is how we check on Tom's PC.
- [test] One radio serves the PC link, the phone link, the nearby scan and
  advertising. A 7.5 ms PC link plus a 30 % duty scan means skipped PC
  connection events. Pause the nearby scan while typing.

## 8. Several links at once (NimBLE on the S3)

- [source] NimBLE's per-link tables are sized `MAX_CONNECTIONS + 1` but
  indexed by the controller's connection handle; the S3 controller numbers
  handles across all activities (advertising, scanning, links). Keep
  `CONFIG_BT_NIMBLE_MAX_CONNECTIONS == CONFIG_BT_CTRL_BLE_MAX_ACT` (both 5
  today; each controller activity costs ~830 bytes) and limit real links in
  our code (`LINKS_MAX`). IDF's Kconfig help says the two must be set
  together.
- [source] `CONFIG_BT_NIMBLE_MAX_CCCDS` must cover every bonded host's
  subscriptions (~5 each for our HID map); when the store is full the
  round-robin status callback deletes the **oldest bond**, which may be the
  phone. 48 is enough for 7 bonds.
- [source] `esp_hid`'s own GAP listener assumes one link (it tracks the last
  connected handle). Send reports with `ble_gatts_notify_custom()` to the
  computer's handle only - never `esp_hidd_dev_input_set()`.

## 9. Privacy and addresses

- The Sticky: keep a stable identity (public, or the static random address
  from section 3). Don't run the Sticky on rotating RPAs as a HID peripheral;
  it adds failure modes and the device sits on a desk anyway.
- Phones always use rotating RPAs. A *bonded* phone (Connect Phone) is
  resolved by the controller from its IRK, so `peer_id_addr` in the
  connection descriptor is its identity address - match trusted phones on
  `peer_id_addr`, never `peer_ota_addr`.
- Distribute ENC + ID keys both ways (we do), so the PC/phone also has our
  IRK and identity.

## 10. HID report map and Windows' cache

- [reported] Windows (and Android, Linux) cache the GATT table and the HID
  Report Map of a bonded device. Changing the report map, or adding /
  removing services so handles move, needs **Remove device + pair again** on
  every host. A Service Changed indication (`ble_svc_gatt_changed(1,
  0xFFFF)`) helps with moved handles but Windows has been seen to keep an old
  report map anyway.
- So: freeze the report map. If it must change, say so in the release notes
  ("pair your computers again") and consider a new static address (section
  3) so hosts see a new device.
- [reported] Windows wants the Battery and Device Information services next
  to HID (esp_hid adds both; keep them). A real PnP ID: the pid.codes test
  VID/PID is fine for us.

## 11. Android specifics

- A phone paired as a HID host ("Connect Phone") makes Android treat the
  Sticky as a physical keyboard and hide the on-screen one until the owner
  turns on *Settings > System > Keyboard > Physical keyboard > Use on-screen
  keyboard* (wording varies by maker).
- Android pairs from *Pair new device*, which lists discoverable devices only
  (limited or general) - another reason to be discoverable only in the
  pairing window.
- Many Android phones don't advertise while idle, so "Listen For Phone" may
  not hear them; Connect Phone (a live link) is the reliable presence signal.

## 12. USB serial (CH343) without resetting the Sticky

- The CH343's DTR / RTS drive the usual two-transistor auto-reset: EN (reset)
  is pulled low while **RTS is on and DTR is off**; IO0 (boot) low while DTR
  on and RTS off; both on or both off = run normally.
- [reported] On Windows the CH34x / CP210x drivers turn **both** on when the
  port opens - harmless. The danger is the moment in between when we switch
  them off: drop **RTS first, then DTR**, as two separate `setSignals` calls
  (v0.18.3). One call with both may drop DTR first = a reset pulse.
- Never set `requestToSend: true` on its own; leave the lines off while the
  port is open. The boot log's reset reason tells whether a page reset it.
- Flashing is the only time we want a reset; ESP Web Tools does its own.

## 13. Checklist when Bluetooth misbehaves

1. Get the Sticky's log (flasher page, *The Sticky's log*): reset reason,
   connect / disconnect reasons, pairing steps, link interval, typed-keys
   line.
2. NimBLE logs HCI disconnect reasons as 512 + the HCI code: 531 (0x13) =
   the host closed it; 520 (0x08) = supervision timeout (out of range, or
   the radio too busy to serve the link); 573 (0x3D) = MIC failure and 517 /
   518 (0x05 / 0x06) = authentication failure / key missing - both point to
   a stale bond.
3. Stale bond suspected: Windows *Remove device*, Sticky *Forget*, then pair
   with the window open.
4. Typing lost at the start: check the subscription gate (section 6).

## Sources

- ESP-IDF v5.4.2 / esp-nimble `0225775`: `ble_gap.c` (`ble_gap_unpair`),
  `ble_store.c` (`ble_store_write_peer_sec`), `ble_hs_pvcy.c`,
  `ble_hs_misc.c` (`ble_hs_misc_restore_irks`), `ble_gattc.c`
  (`ble_gatts_notify_custom`), `services/hid/src/ble_svc_hid.c`,
  `components/esp_hid/src/nimble_hidd.c`, `components/bt/host/nimble/Kconfig.in`.
- [Microsoft Bluetooth accessory guidelines - pairing, bonding and connecting](https://learn.microsoft.com/en-us/windows-hardware/design/accessory-guidelines/bluetooth-accessory-guidelines/bluetooth-accessory-guidelines-pairing-bonding-connecting)
  and the [guidelines PDF v1.0](https://learn.microsoft.com/en-us/windows-hardware/design/accessory-guidelines/bluetooth-accessory-guidelines/microsoft_bluetooth_accessory_guidelines_version_1.0.pdf)
- [Microsoft Swift Pair](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/bluetooth-swift-pair)
- [Bluetooth HID over GATT Profile 1.0](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/HOGP_v1.0/out/en/index-en.html)
- [Apple QA1931: advertising and connection parameters](https://developer.apple.com/library/archive/qa/qa1931/_index.html)
- [Nordic nRF Desktop HID service: reports before re-subscription are dropped](https://developer.nordicsemi.com/nRF_Connect_SDK/doc/2.3.0/nrf/applications/nrf_desktop/doc/hids.html)
- [Microsoft Q&A: ESP32-S3 NimBLE keyboard stable on Windows only with HID + Battery + Device Information](https://learn.microsoft.com/en-us/answers/questions/1388027/esp32-bluetooth-connection-disconnect-and-reconnec)
- [Microsoft Q&A: Windows keeps an LE device by address after unpair](https://learn.microsoft.com/en-gb/answers/questions/1685221/bluetooth-le-bluetoothledevice-frombluetoothaddres)
- [Nordic DevZone: Windows keeps an old HID report map](https://devzone.nordicsemi.com/f/nordic-q-a/124385/is-it-possible-to-change-hid-descriptor-dynamically-after-softreset-with-the-same-bonded-device/548906)
- [CircuitPython issue 10739: ESP32-S3 HID won't reconnect until Windows forgets it](https://github.com/adafruit/circuitpython/issues/10739)
- [morserino32-trainer: Windows drivers raise DTR and RTS on open](https://github.com/cdaller/morserino32-trainer)

## v0.20.0: rebuilt on ESP-IDF's esp_hid_device example

- Typing must not wait for BLE_GAP_EVENT_SUBSCRIBE. A bonded Windows host
  writes the keyboard report's CCCD once, at the first pairing, and never
  again on reconnects; NimBLE is supposed to restore it from its store
  (reason RESTORE) but on Tom's PC it didn't (stored under the address the
  PC used then - Windows uses changing private addresses), so v0.18.4 -
  v0.19.0 dropped every tap after 10 s. `ble_gatts_notify_custom` /
  `esp_hidd_dev_input_set` send whatever NimBLE's CCCD state is, and the
  host accepts them. Only right after a first pairing does the Sticky wait
  for the subscribe (Windows is still loading the keyboard driver).
- One link, as the example: `esp_hidd_dev_input_set` notifies the link that
  connected last, so a second link (Connect Phone) would steal the key
  reports. Connect Phone is paused.
- Logged: every connect / disconnect (reason in words), security outcome,
  connection parameters, MTU, subscribe, each key report's number and
  result (never the key), failed notifications (BLE_GAP_EVENT_NOTIFY_TX).

# Bluetooth on the Sticky: what works, what bites

A practical guide for the Sticky Vault's Bluetooth LE keyboard (HID over GATT)
on Windows PCs, with NimBLE on the ESP32-S3 (ESP-IDF v5.4.2). Written
2026-12-17, corrected 2026-12-31.

**The PC used for the tests of 2026-12-16 to 19 had bad Bluetooth.** What was
"measured" on it has been taken out. Parts about phones describe features
removed in v0.23.0, kept for when they come back. Each point says how sure it
is:

- **[source]** checked in the NimBLE / ESP-IDF v5.4.2 source we build with
  (`esp-nimble` commit `0225775`, the submodule of IDF v5.4.2).
- **[spec]** Bluetooth Core / HOGP specification or Microsoft's published
  accessory guidelines.
- **[reported]** seen by other developers (forums, issue trackers); likely but
  not proven for our setup.
- **[test]** our best reading; confirm on Tom's hardware with the log.

## 1. Pairing method and IO capabilities

| Sticky IO cap | What Windows does |
|---|---|
| **KeyboardOnly (ours, v0.23.0)** | **Passkey entry**: Windows shows a code, the owner types it on the Sticky |
| DisplayYesNo | Numeric comparison: both show a code, confirm on BOTH |
| DisplayOnly | Passkey entry the other way: type the Sticky's code in Windows |
| NoInputNoOutput | Just Works: no code, no protection |

- [source] With our side KeyboardOnly, NimBLE's responder table
  (`ble_sm_sc_resp_ioa` in `ble_sm_sc.c`) gives BLE_SM_IOACT_INPUT for every
  peer that has a display or a keyboard, and no code only for a peer with
  neither. That last one is refused (`on_enc_change`).
- Tom, 2026-12-31: one side confirms, and it is the person holding the
  Sticky. With numeric comparison Windows always needs its own click, so the
  code is typed on the Sticky, like on any Bluetooth keyboard. A stranger's
  computer that connects in the window shows its code on its own screen.
- [spec] The Security Manager gives up 30 s after the last pairing message,
  so the code has to be typed within about 30 s.
- Just Works is what popular Arduino keyboard libraries use. Not for a device
  that types passwords.
- [spec] Microsoft: support Secure Connections, 16-octet keys. NimBLE with
  `sm_sc_only = 1` does this.
- One device pairs at a time: once a code is wanted, other pairings are
  refused and advertising stops.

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
- We use `CONFIG_BT_NIMBLE_SM_LVL=2` (3 doesn't compile in IDF 5.4.2's
  `ble_svc_hid.c`); `ble_keyboard.c` itself refuses unauthenticated links.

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
   - **Done in v0.21.0** (`choose_address` in `ble_keyboard.c`).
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
  list a Sticky that will refuse them.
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
- Advertising while a PC is connected: only in the pairing window.
- [measured, v0.25.0] With several saved devices the accept list
  (`ble_gap_wl_set` with the chosen device's identity address,
  `BLE_HCI_ADV_FILT_CONN`) keeps the others from connecting: Windows 11 stayed
  away for 20 s and was back within 0.2 s of being chosen. The list can't change
  while advertising. [test] A phone uses rotating addresses, which the controller
  resolves with the bonded IRK before looking at the list; not yet tried with one.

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
  `BLE_GAP_EVENT_CONN_UPDATE`), and log it - the "typed" log
  line (a range and the speed, never a short job's length) is how we check on Tom's PC.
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
- [source] `CONFIG_BT_NIMBLE_MAX_CCCDS` (64 since v0.25.0) must cover every bonded host's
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
- [measured, 2026-12-31] Windows 11 read the battery level once, when pairing,
  and not on later connections; it needs notifications. Turning them on moved
  the keyboard's handles by one, hence `GATT_LAYOUT` 2 (pair again).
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
- [seen, Pixel 10a with GrapheneOS, 2027-01-02] That switch is missing there. The setting still exists:
  `adb shell settings put secure show_ime_with_hard_keyboard 1` does what the switch does, and worked there.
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

## Subscriptions after a reconnect

On a good PC (log of 2026-12-31, v0.21.0) NimBLE restores a saved computer's
subscriptions as soon as the link is encrypted ("keyboard reports on
(remembered)"). `ble_gatts_notify_custom` sends whatever that state is, so a
saved computer is also typed to 300 ms after its link is secure.

## The phone app's service (a test, branch claude/phone-test)

- Registered after the keyboard's services (handles 57 to 62), so the keyboard's stay at
  38 / 45 and no computer pairs again. [measured]
- [measured] Windows 11 doesn't see a service added later to a saved device until it gets
  "Service Changed". The Sticky sends it once per device for the new handles only; Windows
  then shows it within 2 s and typing goes on. Not `ble_svc_gatt_changed()`: it forgets the
  range at a restart.
- NimBLE reports the confirmation of an indication only with its client code built in
  (`BLE_GATTC`, off here): a link still up 3 s later counts as told.
- A remembered notification switch comes back on before the app listens. So the app writes
  "ready" (one byte 1) at every connection and the Sticky asks only then.
- [measured, a PC standing in for the phone] With another device chosen, the app's link
  stays, gets no typing, and after a drop is back and answered in under 1 s. Answers take
  about 30 ms. [test] Everything on a real phone: locked, in a pocket, after hours. Android
  may also hide its on-screen keyboard while the app keeps the Sticky connected.

## The phone app's service (v0.27.0, Phone Key v0.28.0)

After the keyboard's services, so their handles don't move. Every message fits the smallest packet
(20 bytes). "Ask" (Sticky to phone, notifications) and "answer" (phone to Sticky, writes; paired,
code-checked, encrypted links only):

| Ask | Answer |
|---|---|
| 16 random bytes: are you there? | the same 16 bytes |
| `10` + `1` locked / `0` unlocked | nothing |
| `11` + `1` this phone is a key / `0` it isn't | nothing |
| `12` + `1` scan a 2FA code now / `0` not any more (also told when the app connects and after a code was added; a refused code leaves it at `1`) | `30`, offset (2 bytes, low first), total length (2), then up to 15 bytes of the QR code's text, in order, until all is sent. A part is never 16 or 17 bytes long in all: those lengths mean something else. Refused unless wanted. |
| `13` + the result: `0` added, `1` already there, `2` a kind it can't use, `3` not saved | nothing |
| `20` + 16 bytes: the Phone Key's question | `21` + 16 bytes, or `03` = I have no key |
| `23` + 16 bytes: the same, and make the key if there is none | as above |
| | `01`: the app listens now; `02`: lock the Sticky; `04`: the owner left the scan page, stop waiting for a code (refused unless one is wanted) |
| `24` + `0`: nobody waits for the key any more (only to an app that said `06`) | nothing |
| | `06`, instead of `21`: I'm asking my owner first, wait up to 45 s more. Then `21`, or `07` = the owner said no: that ends it, also if another phone could still answer. Both refused unless this phone was asked |

- "Ask before unlocking" (app 1.7, `UnlockAsk.java`; 0.33.0) is the app's own switch; the Sticky doesn't know it. The question
  comes with the first digit, so the owner can tap while typing. A yes counts 30 s for the same question on the same
  connection (a wrong PIN, adding a phone); whoever connects anew needs a new one. An older Sticky refuses `06` and waits 10 s.
- An app before 0.5 sends a 17-byte question back as it came: "the app is too old".
- Android uses the Sticky as a keyboard too and may connect without telling the app (within 60 ms):
  the app looks for itself on `ACL_CONNECTED`.
- The app's link gets its own pace (`calm_links`, v0.33.2): a phone must call at every interval whether or not there is
  anything to say, and latency only spares the Sticky. Android chose 48.75 ms (20 times a second). Now 180-200 ms while locked,
  400-500 ms while unlocked, 30-50 ms while a scanned code is sent; not in the first 6 s, and never on the device typed to.
- Signal at the Sticky in Tom's house (2027-01-01): desk -34 to -51 dBm, hall -63 to -73, kitchen and
  basement mostly -82 to -93. The link never dropped, so only the signal tells that the phone left.

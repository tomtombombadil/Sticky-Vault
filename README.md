# Sticky Vault

Sticky Vault turns the **Seeed Studio reTerminal Sticky** into a password keeper for your
desk. Unlock it with a PIN, tap an entry, and it types your user name and password on your
computer, phone or tablet, like a Bluetooth keyboard. It also shows and types 2FA codes,
makes new passwords, and has a macro pad.

Nothing goes to a cloud, and there is no account. Your passwords stay in a **KeePass** file
that you own and edit on your computer with the free app
[KeePassXC](https://keepassxc.org).

| | |
|---|---|
| ![The lock screen with the PIN keypad](docs/images/lock-screen.png) | ![The home page](docs/images/home.png) |
| ![An entry with its keys](docs/images/password.png) | ![2FA codes](docs/images/2fa-codes.png) |

> **Please read [How safe is it?](#how-safe-is-it) before you trust it with your real
> passwords.** This is a hobby project in active development. No outside expert has checked
> its security.

**On this page:** [Getting started](#getting-started) ·
[Everyday use](#everyday-use) · [Locking](#locking) · [Your phone as a guard](#your-phone-as-a-guard) ·
[How safe is it?](#how-safe-is-it) · [The safest way to use it](#the-safest-way-to-use-it) ·
[If something gets lost](#if-something-gets-lost) · [Problems](#problems)

## Getting started

You need a reTerminal Sticky, a microSD card in it, a USB cable, and a computer with Chrome
or Edge.

1. **Install.** Open **https://tomtombombadil.github.io/Sticky-Vault/**, plug in the Sticky
   and click Install. Leave "Erase device" unticked when you update: that keeps your PIN,
   pairings and settings.
2. **Prepare your KeePass file.** In KeePassXC, go to Database Settings, Security, Encryption
   Settings and choose:
   - Format **KDBX 4**, encryption AES-256 or ChaCha20
   - Key derivation **Argon2id**, memory **6 MB or less** (the usual 64 MB doesn't fit in the
     Sticky), parallelism 1
   - Transform rounds: start at 20. More is safer but makes the first unlock after every edit
     slower. The Sticky shows how long it took.
   - Protect it with a **long master password**: five or six random words. Key files don't work
     on the Sticky.
3. **Send it to the Sticky.** On the same web page, use **Files on the Sticky**. Your file goes
   over the cable, not over the internet.
4. **Set the clock** on the web page. 2FA codes need the right time.
5. **Unlock.** Type the master password once on the Sticky, then choose a PIN of 4 to 8 digits.
   From then on, the PIN opens it.
6. **Pair your computer, phone or tablet.** On the Sticky, open Connections and tap Pair New
   Device. On the other device, add a Bluetooth device and choose "Sticky Vault". It shows a
   6-digit code: type that on the Sticky. That's all.

**Changing a password:** edit the file in KeePassXC and send it to the Sticky again. The Sticky
only reads the file. Keep a backup of it: the Sticky is not a backup.

## Everyday use

**Typing a login.** Click into the field on your computer first, then tap a key on the Sticky.
It types **wherever the cursor is**.

- **Login** types the user name, Tab, the password and Enter. **Username** and **Password** type
  one of them.
- **Show Password** shows it on the screen. **QR Code** shows it for a phone's camera, for 15
  seconds.
- **2FA Codes** lists your codes. Tap one to type it. Add them to your entries in KeePassXC.
- **New Password** makes a random one, 16 to 256 characters long. Save it in KeePassXC too: the
  Sticky doesn't keep it.
- **Macro Pad** keys type long text or run whole sequences. Build them on the web page.

**Where does it type?** Pair up to 8 devices, then choose one on the **Connections** page. Only
that one is typed to, and its name is at the top of every page that types. It never switches by
itself.

**Typing Settings** (on the Connections page) set the speed and whether it presses Tab or Enter
afterwards. **Normal** speed is the safe choice. If characters go missing or come out wrong, pick
a slower one.

**Double taps are ignored.** A second tap on the same spot within a second types nothing, so a
nervous finger can't put your password in a chat.

## Locking

Locking wipes everything decrypted from the Sticky's working memory. There are several ways, and
they back each other up:

| How | When |
|---|---|
| Tap the **AI button**, or **Lock** on the home page | You leave your desk |
| Turn it **face down** for two seconds | Someone walks up |
| **Auto-Lock**: no taps for a while | You forgot. 30 minutes unless you change it, on the home page |
| The **phone app**: its button, or your phone leaving the room | You forgot, or you were called away |

**On USB power** it never sleeps: the keypad is always there, so you unlock it in the morning and
after lunch. **On battery** it sleeps when it locks, and by itself after 5 minutes. Tap the AI
button to wake it. Hold the AI button for 3 seconds to restart it.

You can put your name and phone number on the lock screen, on the web page.

## Your phone as a guard

*New and still being tested. Android only. Needs version 0.27.0 or later on the Sticky.*

The small phone app watches over the Sticky. **It can only lock it, never unlock it, and it holds
no passwords.**

1. Pair the phone with the Sticky, like any other device (see above).
2. On the phone, install the app from
   [Releases](https://github.com/tomtombombadil/Sticky-Vault/releases) (the newest "Phone test").
   Android asks whether to allow an app from outside the Play Store.
3. On the Sticky's Connections page, choose the **phone** once. Open the app and tap **Start**.
4. When it says Connected, choose your **computer** again. Both stay connected.

- The big button is **green** when the Sticky is locked, **red** when it's open (tap to lock),
  and **gray** when it isn't connected and can't know.
- **When your phone leaves, the Sticky locks itself** after about 10 seconds. Choose "Leaves the
  room", "Leaves the floor" or "Off" under Auto-Lock. It goes by signal strength, and walls and
  bodies change that, so try it in your own place. If it locks while you sit there, choose "Leaves
  the floor".
- It works only if the phone was near after you unlocked. Without your phone, your PIN works as
  always, but the Sticky won't lock when you leave.
- It follows one device with the app. Don't install it on a second one yet.

## How safe is it?

The short answer: it protects well against people who pass your desk, and against someone who
finds only the memory card. It does **not** yet protect well against a skilled thief who has the
Sticky in hand.

### What protects you

- **Your passwords are encrypted on the card.** The KeePass file can't be read without your master
  password. Anyone can pull the card out and copy the file, so the master password must be long.
- **The PIN is a shortcut, not the real key.** It only works on your Sticky. After 5 wrong PINs the
  Sticky asks for the master password.
- **The secrets exist only while it's open.** Locking wipes them from working memory and redraws
  the screen.
- **Bluetooth is encrypted, and only you can pair.** A new device can pair only in the 2 minutes
  after you tap Pair New Device, and only with the code typed on the Sticky.
- **USB is locked while the Sticky is locked.** The files and the log can't be read over the cable
  by asking the Sticky. The next part says what this doesn't stop.
- **It hardly uses the internet.** Wi-Fi is on only for a few seconds a day to set the clock, and
  only if your vault has an entry for your Wi-Fi.
- **The log holds no secrets**: no passwords, PINs or names of entries.

### What doesn't, and what helps

**1. A thief with the right tools can get past the PIN.**
With a USB cable and free software, they can copy the Sticky's memory and try every PIN on their
own computer, where the limit of 5 tries doesn't count. All PINs, even 8 digits, can be tried in
minutes. Together with the file on the card, that opens your vault.
*What helps:* keep the Sticky where you'd keep a house key. If it's stolen, act at once:
[see below](#if-something-gets-lost). Locking it doesn't help here, and neither does a longer PIN.
*What's coming:* making your phone half of the key, so the PIN alone is no longer enough.

**2. While it's open, anyone at your desk can use it.**
They can read your passwords or have them typed.
*What helps:* lock it when you get up. Let Auto-Lock and your phone catch the times you forget.

**3. It types wherever the cursor is.**
If a chat window is in front, your password goes into the chat, and the Enter after it sends it.
*What helps:* look at the screen before you tap. Double taps are ignored. For extra care, set
"After the password" to **Nothing** in Typing Settings: a mistyped password then isn't sent
right away.

**4. It can't protect you from a computer with a virus.**
Whatever the Sticky types, a spying program on that computer can read, as with any keyboard.
*What helps:* type only on devices you trust. 2FA limits the damage.

**5. Your passwords and 2FA codes are in the same place.**
That's handy, but whoever opens the vault has both.
*What helps:* for your most important accounts, such as your email and your bank, keep the 2FA
somewhere else, for example in a phone app or on a security key.

**6. Someone could install changed software on it.**
With the Sticky in hand, they could install a version that remembers your PIN, and give it back.
The Sticky can't detect this. It can be locked against it, but only permanently, and then you could
never run anything else on it. We chose to keep it open.
*What helps:* if it was out of your hands, install it again from the website **before** you enter
your PIN.

**7. Not everything on the card is encrypted.**
Your Macro Pad keys are a plain text file.
*What helps:* never put a password in a macro.

**8. Dev Mode opens the USB port.**
Anyone with a cable can then read and replace the files, even while the Sticky is locked. It's for
working on the software, turns itself off after 24 hours, and the lock screen says when it's on.
*What helps:* leave it off.

**9. The phone's signal can be wrong.**
A phone left on the desk keeps the Sticky open when you leave. And the signal is no proof against a
skilled attacker.
*What helps:* see it as a safety net, next to locking it yourself and Auto-Lock.

## The safest way to use it

No single feature covers everything. Together they cover each other's gaps:

1. A **long master password** protects the file on the card.
2. A **PIN that isn't a birthday** stops people who try a few guesses.
3. **Lock it** when you get up: AI button or face down.
4. Put the **app on your phone** and keep the phone on you. It catches the times you forget.
5. Keep **Auto-Lock** at 30 minutes or less. It catches the days your phone stays on the desk.
6. Keep the **2FA of your most important accounts** somewhere else. Then an opened vault alone isn't
   enough to get into them.
7. Leave **Dev Mode off**, and keep passwords out of macros.
8. Keep a **backup** of your KeePass file, and remember your master password.

## If something gets lost

**The Sticky is stolen or lost.** Don't rely on the PIN. Do this the same day:

1. Open the copy of your KeePass file on your computer. Change your most important passwords first:
   email, bank, and anything that can reset other accounts.
2. Set up 2FA again for the accounts whose codes were in the vault.
3. Remove "Sticky Vault" from the Bluetooth settings of your devices.
4. Change the master password of your KeePass file. This protects new copies, not the stolen one.

**Your phone is lost.** The app can't unlock anything. Open the Sticky with your PIN, and remove the
phone on the Connections page (Edit, Forget).

**You forgot the PIN.** After 5 wrong tries it asks for the master password, and then you choose a new
PIN.

**You forgot the master password.** Nobody can recover it. That's the point of it.

## Problems

- **It doesn't type.** Look at the name at the top of the page: is it the right device? Tap it to
  choose another.
- **Characters are missing or wrong.** Choose a slower speed in Typing Settings. If always the same
  symbols are wrong, set the device's keyboard layout (US, UK, German or French) on the Connections
  page.
- **The device can't connect any more.** Remove "Sticky Vault" from its Bluetooth settings and forget
  the device on the Sticky, then pair again.
- **2FA codes are refused.** Set the clock on the web page.
- **Something else.** On the web page, **Get the Sticky's log** and add it to an
  [issue](https://github.com/tomtombombadil/Sticky-Vault/issues). Issues are public, so read the log
  first: it can contain Bluetooth addresses and the names of files on the card.

## What's coming

Next is the phone as half of the key. The whole list is in [docs/TODO.md](docs/TODO.md).

## For developers

How to build it, and how it's put together: [docs/DEVELOPING.md](docs/DEVELOPING.md).

MIT license. Third-party code is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

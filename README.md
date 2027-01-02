# Sticky Vault

Sticky Vault turns the **Seeed Studio reTerminal Sticky** into a password keeper for your
desk. Unlock it with a PIN, tap an entry, and it types your user name and password on your
computer, phone or tablet, like a Bluetooth keyboard. It also shows and types 2FA codes,
makes new passwords, and has a macro pad.

Nothing goes to a cloud, and there is no account. Your passwords stay in a **KeePass** file
that you own and edit on your computer with a free app:
[KeePass](https://keepass.info) or [KeePassXC](https://keepassxc.org). Both work.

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
2. **Prepare your KeePass file.** In **KeePass**, go to File, Database Settings, Security.
   In **KeePassXC**, go to Database, Database Security, Encryption Settings. Choose:
   - Format **KDBX 4**, encryption AES-256 or ChaCha20
   - Key derivation **Argon2id**, memory **6 MB or less** (the usual 64 MB doesn't fit in the
     Sticky), parallelism 1
   - Transform rounds (KeePass calls them iterations) **20**. More rounds add less than one more random character in the password.
   - A **master password made by chance**: at least **five random words**, or 12 random characters.
     Each extra random word makes it thousands of times harder to crack. Capitals and symbols aren't needed with words.
     KeePassXC makes both (the dice button beside the password); KeePass makes random characters. Don't make one up yourself: a sentence or
     a word with swapped letters and a "!" is what guessing programs try first, however long it is.
     Write it on paper and keep that somewhere safe. Key files don't work on the Sticky.

   **Expect a wait of about 20 seconds** (at 20 rounds) the first time the Sticky opens the file, after every
   changed file you send, and when you type the master password. Unlocking with your PIN is fast.
3. **Send it to the Sticky.** On the same web page, use **Files on the Sticky**. Your file goes
   over the cable, not over the internet.
4. **Set the clock** on the web page. 2FA codes need the right time.
5. **Unlock.** Type the master password once on the Sticky, then choose a PIN of 4 to 8 digits.
   From then on, the PIN opens it.
6. **Pair your computer, phone or tablet.** On the Sticky, open Connections and tap Pair New
   Device. On the other device, add a Bluetooth device and choose "Sticky Vault". It shows a
   6-digit code: type that on the Sticky. That's all.

**Changing a password:** edit the file in KeePass or KeePassXC and send it to the Sticky again. The Sticky
only reads the file. Keep a backup of it: the Sticky is not a backup.

## Everyday use

**Typing a login.** Click into the field on your computer first, then tap a key on the Sticky.
It types **wherever the cursor is**.

- **Login** types the user name, Tab, the password and Enter. **Username** and **Password** type
  one of them.
- **Show Password** shows it on the screen. **QR Code** shows it for a phone's camera, for 15
  seconds.
- **Finding a password:** they are in alphabetical order, and **A-Z** jumps to a letter. Hold one for half a second to
  make it a favorite: favorites come first. Hold it again to undo that. The **house** always goes back to the home page.
- **2FA Codes** shows 11 codes at a time, in alphabetical order. Tap one to type it. **A-Z** jumps to a letter.
  The black key in the top left corner is the device it types to; tap it to choose another.
  To keep a code at the front, hold it for half a second and tap **Make It a Favorite** (or tap **Options**, then
  the code). **Rename** is there too: it changes the name on the Sticky only, not in KeePass. The easy way to add one is to
  [scan it with your phone](#add-2fa-codes-with-your-phones-camera). Without the phone app, copy the text key the
  website shows beside its QR code. In KeePass: edit the entry, **Tools** (bottom left), **OTP Generator Settings**.
  In KeePassXC: right-click the entry, **TOTP**, **Set up TOTP**. Then send the file to the Sticky again.
- **New Password** makes a random one, 16 to 256 characters long. Save it in your KeePass file too: the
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
| **Auto-Lock**: no taps for a while | You forgot. 30 minutes unless you change it: home page, **Lock Settings** |
| The **phone app**: its button, or your phone leaving the room | You forgot, or you were called away |

**On USB power** it never sleeps: the keypad is always there, so you unlock it in the morning and
after lunch. **On battery** it sleeps when it locks, and by itself after 5 minutes. Tap the AI
button to wake it. Hold the AI button for 3 seconds to restart it.

You can put your name and phone number on the lock screen, on the web page.

## Your phone as a guard

*New. Android only. Needs version 0.27.0 or later on the Sticky.*

![The app: locked, unlocked, and adding a 2FA code](docs/images/phone-app.png)

The small phone app does three things: it **locks** the Sticky when you forget, it **scans 2FA codes**,
and, if you want, it becomes **half of the key**. It never unlocks the Sticky by itself, and your passwords never go to
the phone. A 2FA code you scan passes through it, but isn't kept there.

1. Pair the phone with the Sticky, like any other device (see above).
2. On the phone, install the app from
   [the newest release](https://github.com/tomtombombadil/Sticky-Vault/releases/latest) (the file ending in `.apk`).
   Android asks whether to allow an app from outside the Play Store.
3. On the Sticky's Connections page, choose the **phone** once. Open the app and tap **Turn on**.
4. When it says Connected, choose your **computer** again. Both stay connected.

- The big card shows a vault door: closed on **green** when the Sticky is locked, open on **red** when it isn't (tap to lock),
  and **gray** when it isn't connected and can't know.
- **When your phone leaves, the Sticky locks itself** after about 10 seconds. Choose "Leaves the
  room", "Leaves the floor" or "Off" under Lock Settings. It goes by signal strength, and walls and
  bodies change that, so try it in your own place. If it locks while you sit there, choose "Leaves
  the floor".
- It works only if the phone was near after you unlocked. Without your phone, your PIN works as
  always, but the Sticky won't lock when you leave.
- For this it follows one device with the app. With the app on a second one too, it may watch the
  wrong one.

### Add 2FA codes with your phone's camera

*Needs version 0.29.1 on the Sticky and app 0.9.*

1. On the Sticky, tap **2FA Codes**, then **Add Code**.
2. In the app on your phone, tap **Scan the 2FA QR code** and point the camera at the code on the website.
3. The Sticky shows the new code in its list, and the app turns green. If something went wrong, both say why,
   and you can scan another code right away: tap **Try again**. **Done** ends it on both.

**A scanned code works at once, but it's only on the Sticky.** If the Sticky breaks or gets lost, so does the
code. So move it to your KeePass file when you're at your computer:

1. Hold the code for half a second, then tap **Move to KeePass**.
2. In KeePass, open the entry, then **Tools**, **OTP Generator Settings**, and click in the shared secret box for
   time-based codes. (KeePassXC: right-click the entry, **TOTP**, **Set up TOTP**.)
3. Tap **Type It** on the Sticky. Save the file and send it to the Sticky.

Once the Sticky finds the code in the file, it deletes its own copy. A favorite stays a favorite. Do this
before you change your master password: waiting codes may not open with the new one.

Use the website's own QR code. Google Authenticator's export of several codes doesn't work.

### Phone Key: your phone as half of the key

*Needs version 0.28.2 on the Sticky and app 0.7.*

With the Phone Key on, the Sticky opens only with **your PIN and your phone nearby**. You do nothing
extra: type the PIN, and the Sticky asks the phone by itself. Without the phone, a thief can't open it
even with the right PIN.

**Turn it on:** home page, **Lock Settings**, **Unlock with**, **Add a Phone or Tablet**, then your PIN. The Sticky
restarts once, to wipe the old key that worked with the PIN alone. You can add up to 4 phones and
tablets; any one of them is enough.

The app shows a big key: **green** when this phone is a key, **red** when it isn't or when its key was
deleted. Tap it for what to do.

**Don't uninstall the app while the phone is a key.** Uninstalling it, or clearing its storage, deletes the
phone's key for good; installing the app again doesn't bring it back. To update, install the new version
over the old one: that keeps the key. To stop using a phone, first unlock the Sticky and choose **PIN Only**
under **Lock Settings**, **Unlock with**. A second phone or tablet added as a key is a good spare.

**Know your master password first.** It's the way in when the phone is lost, its battery is empty, or the
app was uninstalled (that deletes the phone's key). The Sticky offers it when the phone doesn't answer.

### A security key as half of the key

*New. Needs version 0.32.0 on the Sticky and app 1.5.*

A security key, such as a YubiKey, can do the same as the Phone Key. After your PIN, hold the security key to the back of
your phone, and the Sticky opens. Nothing is installed on your computer.

**What you need:** a FIDO2 security key that works over NFC, and a phone with NFC that runs the Sticky Vault app. The
phone only passes the answer on. It doesn't have to be a key itself.

**Add it:** home page, **Lock Settings**, **Unlock with**, **Add a Security Key**, then your PIN. The app on your phone
then asks for the security key's own PIN and has you hold the key to the phone twice. The Sticky restarts once. You can add
up to 4 security keys.

**Unlock with it:** type your PIN on the Sticky. Your phone shows a message: tap it and hold the security key to the
phone. You don't need the security key's own PIN for this.

- **If your phone is a key too, either one is enough.** A phone that is a key answers by itself, so you only need the
  security key when that phone isn't there.
- **With a new phone**, you first have to pair it, and that needs an open Sticky. So you type your master password once.
- **If you lose a security key,** unlock the Sticky another way, choose **PIN Only** under **Unlock with**, and add the
  ones you still have again. A lost key alone opens nothing: your PIN and your Sticky are needed too.

## How safe is it?

The short answer: it protects well against people who pass your desk, and against someone who
finds only the memory card. Against a skilled thief who has the Sticky in hand, it protects you only
with the [Phone Key](#phone-key-your-phone-as-half-of-the-key) or a
[security key](#a-security-key-as-half-of-the-key) turned on.

### What protects you

- **Your passwords are encrypted on the card.** The KeePass file can't be read without your master
  password. Anyone can pull the card out and copy the file, so the master password must be long.
- **Scanned 2FA codes, and names you give to codes, are encrypted too**, in their own file on the card, as strongly as the KeePass file.
  The Sticky accepts one only from your paired phone, and only while it shows Add Code (or says why the last one
  wasn't added).
- **The PIN is a shortcut, not the real key.** It only works on your Sticky. With the Phone Key
  on, it only works with your phone nearby, too. After 5 wrong PINs the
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

**1. Without a Phone Key or security key, a thief with the right tools can get past the PIN.**
With a USB cable and free software, they can copy the Sticky's memory and try every PIN on their
own computer, where the limit of 5 tries doesn't count. All PINs, even 8 digits, can be tried in
minutes. Together with the file on the card, that opens your vault. A longer PIN doesn't help.
*What helps:* turn on the [Phone Key](#phone-key-your-phone-as-half-of-the-key). The copied memory is
then useless without your phone: only half of the key is in it. What remains: a thief who has copied
the Sticky's memory **and** gets near your phone could trick it into answering. So if the Sticky is stolen,
remove "Sticky Vault" from your phone's Bluetooth settings at once, and
[do the rest](#if-something-gets-lost).
A [security key](#a-security-key-as-half-of-the-key) **instead of** the Phone Key closes that gap: it answers only when
someone holds it to a phone. With both turned on, the gap stays, because either one is enough.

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
4. Put the **app on your phone**, turn on the **Phone Key**, and keep the phone on you. A stolen Sticky
   then stays shut, and it locks itself when you forget.
5. Keep **Auto-Lock** at 30 minutes or less. It catches the days your phone stays on the desk.
6. Keep the **2FA of your most important accounts** somewhere else. Then an opened vault alone isn't
   enough to get into them.
7. Leave **Dev Mode off**, and keep passwords out of macros.
8. Keep a **backup** of your KeePass file, and remember your master password.

## If something gets lost

**The Sticky is stolen or lost.** First remove "Sticky Vault" from the Bluetooth settings of your phone and
other devices. With the Phone Key on, the thief is then left with an encrypted file, and you have time.
Without it, don't rely on the PIN: do this the same day.

1. Open the copy of your KeePass file on your computer. Change your most important passwords first:
   email, bank, and anything that can reset other accounts.
2. Set up 2FA again for the accounts whose codes were in the vault.
3. Change the master password of your KeePass file. This protects new copies, not the stolen one.

**Your phone is lost.** With the Phone Key on, open the Sticky with your master password and tap **New PIN**:
the lost phone is then no longer a key, and you can add a new one. Then remove the phone on the Connections
page (Edit, Forget). Without the Phone Key, just remove the phone.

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
- **Your phone's own keyboard no longer appears** while the Sticky is connected: Android thinks you have a real keyboard.
  On most phones you can turn it back on under Settings, System, Keyboard, Physical keyboard, **Use on-screen keyboard**.
  Some phones don't show that switch, such as those with GrapheneOS.
- **2FA codes are refused.** Set the clock on the web page.
- **Something else.** On the web page, **Get the Sticky's log** and add it to an
  [issue](https://github.com/tomtombombadil/Sticky-Vault/issues). Issues are public, so read the log
  first: it can contain Bluetooth addresses and the names of files on the card.

## What's coming

The whole list is in [docs/TODO.md](docs/TODO.md).

## For developers

How to build it, and how it's put together: [docs/DEVELOPING.md](docs/DEVELOPING.md).

MIT license. Third-party code is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

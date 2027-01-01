# What's left to do

As of 2027-01-01, version 0.27.0. Most important first within each part.

## Security

1. **The phone as half of the key.** Today a skilled thief can copy the Sticky's memory and try
   every PIN. With this, the PIN opens the vault only together with your phone or tablet. The master
   password stays the way in when the phone is lost. Needs: a secret kept in the phone's own secure
   storage, and a way to add and remove phones.
2. **Security keys as the other half** (YubiKey, Feitian, Hirsch and others; USB or NFC, held to the
   phone or plugged into the computer). First: the [test page](https://tomtombombadil.github.io/Sticky-Vault/keytest.html)
   has to work with real keys. Firefox on Windows gave an error; Edge is untested.
3. **A secret inside the chip** for the PIN, so that a copied memory is useless without that very
   Sticky. Written and tested on the computer (pull request 50). Setting it up writes one key into the
   chip for good; other firmware still works. Only with the owner's clear yes.
4. **Really wipe the old PIN record.** After 5 wrong PINs it is marked as deleted, but may stay in the
   memory chip until that space is used again.
5. **Signed updates from a file**, so the Sticky can check where an update comes from.
6. **An outside look** at the security, before calling it ready for everyone.

## Phone app

1. **Use it for a few days.** Does the Sticky ever lock while you sit at your desk? How much of the
   phone's battery does it use? Does it survive a night, and a restart of the phone?
2. **2FA codes by camera**: scan the QR code with the phone and send it to the Sticky.
3. **Several phones and tablets**: the Sticky should watch the one you carry.
4. **Turn the test app into a real one**: a proper name, no test texts and no list of events.
5. Smart watches: later, maybe.

## The Sticky

1. **Wake faster on battery.** It takes 5 to 6 seconds; more than half of that is drawing the screen.
2. **Fastest typing** drops and alters characters on Tom's computer. Which program was it, and does it
   happen in others? Normal and Fast were right.
3. **Auto-Lock after 30 minutes**: watch it happen once.
4. **One unexplained restart** on 2026-12-31, while tapping a password. It hasn't come back. The
   Sticky now notes where it happens.
5. Edit the Macro Pad keys without the cable.

## Decided against

- Locking the chip to our firmware for good (flash encryption, Secure Boot): an option at most. See
  [PRODUCTION.md](PRODUCTION.md).
- Erasing the PIN after some days without use: not for now.

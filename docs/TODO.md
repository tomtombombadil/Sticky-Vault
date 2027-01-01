# What's left to do

As of 2027-01-01, version 0.28.0. Most important first within each part.

## Security

1. **The Phone Key's last gap.** A thief with the Sticky's copied memory who gets near the phone can make
   it answer. Changing the question after every unlock doesn't stop that; asking on the phone ("Unlock?")
   would, as a choice.
2. **Security keys as the other half** (YubiKey, Feitian, Hirsch and others; USB or NFC, held to the
   phone or plugged into the computer). First: the [test page](https://tomtombombadil.github.io/Sticky-Vault/keytest.html)
   has to work with real keys. Firefox on Windows gave an error; Edge is untested.
3. **A secret inside the chip** for the PIN, so that a copied memory is useless without that very
   Sticky. Written and tested on the computer (pull request 50). Setting it up writes one key into the
   chip for good; other firmware still works. Only with the owner's clear yes.
4. **Signed updates from a file**, so the Sticky can check where an update comes from.
5. **An outside look** at the security, before calling it ready for everyone.

## Phone app
0. **A spare way in when the phone's key is gone** (Tom, 2027-01-01: uninstalled the app to update it and was
   locked out): uninstalling deletes the key and Android can't prevent that. Idea: a recovery code, shown once
   when a phone is added and kept on paper, that takes the phone's place next to the PIN.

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

# What's left to do

As of 2027-01-02, version 0.32.0. Most important first within each part.

## Security

1. **The Phone Key's last gap.** A thief with the Sticky's copied memory who gets near the phone can make
   it answer. Changing the question after every unlock doesn't stop that; asking on the phone ("Unlock?")
   would, as a choice.
2. **Security keys as the other half**: written (0.32.0, app 1.5), over NFC. Left: try it on the real Sticky with every
   key, and plugging the key into the phone's USB-C port. Not through the computer: nothing may have to be installed there. The [test page](https://tomtombombadil.github.io/Sticky-Vault/keytest.html)
   was tried with real keys (2027-01-01, Firefox on Windows): Feitian A4B and K9 and three YubiKey Series 5
   pass. Identiv / Hirsch uTrust FIDO2 passes too, but only if `hmac-secret` is asked for when the entry is made (else it
   answers 0xFF and Windows asks for the PIN for ever), so our own code must always do that.
3. **A secret inside the chip** for the PIN, so that a copied memory is useless without that very
   Sticky. Written and tested on the computer (pull request 50). Setting it up writes one key into the
   chip for good; other firmware still works. Only with the owner's clear yes.
4. **Signed updates from a file**, so the Sticky can check where an update comes from.
5. **An outside look** at the security, before calling it ready for everyone.

## Phone app

1. **Use it for a few days.** Does the Sticky ever lock while you sit at your desk? How much of the
   phone's battery does it use? Does it survive a night, and a restart of the phone?
2. **Several phones and tablets**: the Sticky should watch the one you carry.
3. Smart watches: later, maybe.
4. **The phone's own keyboard disappears while the Sticky is connected**, because Android takes the Sticky for a keyboard.
   Most phones have a switch for it; GrapheneOS doesn't. Add a button to that switch, tell users in the README, and see
   if the Sticky can avoid it on phones it isn't typing on.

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

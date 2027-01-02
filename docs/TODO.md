# What's left to do

As of 2027-01-02, version 0.33.0. Most important first within each part.

## Security

1. **A secret inside the chip** for the PIN, so that a copied memory is useless without that very
   Sticky. Written and tested on the computer (pull request 50). Setting it up writes one key into the
   chip for good; other firmware still works. Only with the owner's clear yes.
2. **Signed updates from a file**, so the Sticky can check where an update comes from.
3. **An outside look** at the security, before calling it ready for everyone.

## Phone app

1. **Use it for a few days.** Does the Sticky ever lock while you sit at your desk? How much of the
   phone's battery does it use? (Tom, 2027-01-02: 53 % of what the phone had used. 0.33.2 slows the
   Bluetooth link; compare over a whole day.) Does it survive a night, and a restart of the phone?
2. **Several phones and tablets**: the Sticky should watch the one you carry.
3. Smart watches: later, maybe.

## The Sticky

1. **Fastest typing** drops and alters characters on Tom's computer. Which program was it, and does it
   happen in others? Normal and Fast were right.
2. **Auto-Lock after 30 minutes**: watch it happen once.
3. **One unexplained restart** on 2026-12-31, while tapping a password. It hasn't come back. The
   Sticky now notes where it happens.
4. Edit the Macro Pad keys without the cable.

## Decided against

- Locking the chip to our firmware for good (flash encryption, Secure Boot): an option at most. See
  [PRODUCTION.md](PRODUCTION.md).
- Security keys (YubiKey and others) as half of the key: they need a phone to read them, and that phone can be the key
  itself. See [SPEC.md](SPEC.md).
- Erasing the PIN after some days without use: not for now.

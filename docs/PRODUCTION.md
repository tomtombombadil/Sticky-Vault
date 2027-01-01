# Flash encryption and Secure Boot: a plan to decide on

Status: **decided by Tom, 2027-01-01: an option at most, never the default, not being
worked on.** "This is a device made to be tinkered with. Eliminating that doesn't sound
great." A locked Sticky runs only firmware signed with its owner's key, for good. The work
goes into other ways to make it secure, which leave it open to any firmware.

## What it is for

Today someone who steals the Sticky and has the tools can copy its memory over USB
and guess the PIN on their own computer, where the five tries don't count. A short PIN
falls quickly. They can also install changed firmware that waits for the PIN.

- **Flash encryption**: a copy of the memory is useless; only this chip has the key.
- **Secure Boot**: the Sticky starts only firmware signed with our key.
- They belong together: each leaves a hole without the other.

Neither protects an unlocked Sticky, nor the SD card (the vault file there is protected
by the master password). Unlocking with a phone (SPEC) also stops guessing from a copied
memory, for those who use it, and can be undone. It doesn't stop changed firmware.

## What it costs

- **Permanent.** It can't be taken back, and a mistake halfway can leave a dead Sticky.
- **The website can't install firmware on it any more.** Updates then come as a signed
  file that the running Sticky checks and installs itself. This has to exist first.
- **The signing key.** Lost: no update ever again. Stolen: others can sign firmware.
- PIN, pairings and settings start over once (the settings area gets encrypted too).
- Finding faults gets harder: no trying out a build over USB. Development needs a Sticky
  without it.

## Order

1. Signed updates by file: over USB from the web page or from the SD card, into the spare
   app slot (the partition table has two), going back by itself if the new one fails to
   start. Useful anyway, and works without the permanent part.
2. A separate production configuration: flash encryption in release mode, Secure Boot v2,
   encrypted settings (the `nvs_keys` partition is already there), debugging port off, USB
   download limited to Espressif's secure mode, no older firmware accepted.
3. Try it in an emulator (QEMU supports it for the ESP32-S3), as far as that goes.
4. Tom's Sticky, only when he says so: there is no spare, so a mistake can cost it.

## For Tom to decide

1. Do it at all? Recommendation: step 1 yes, the rest when development has calmed down.
2. Accept the risk to his only Sticky? Recommendation: not before steps 1 to 3 work.
3. Where does the signing key live? Recommendation: two offline copies (for example USB
   sticks in different places), never on GitHub; you sign each release yourself.
4. For other users: a choice each makes, or only on Stickys sold ready-made?

// Sticky Vault - USB file manager for the SD card's vault folder (Tom,
// 2026-12-16: get files onto the Sticky without swapping the card, and
// replace the vault file safely). The web flasher page drives it over the
// USB serial port; every answer is one line that starts with the command.
//
//   ls                        -> "ls <bytes> <name>" per file, "ls end <free bytes>"
//   put <bytes> <sha256> <n>  -> "put ready"; then
//   data <base64>             -> "data ok <bytes so far>" (one per line, <= 3 KB)
//   end                       -> "put ok <name>" once checked, written, read
//                                back and swapped in; else "put fail <why>"
//   cancel                    -> "cancel ok"
//   rm <name>                 -> "rm ok <name>" / "rm fail <why>"
//   get <name>                -> "get size <bytes>", "got <base64>" lines,
//                                "get end <sha256>"
//
// While the Sticky is locked and Dev Mode is off (usb_lock.h) each answers
// "<command> fail Unlock the Sticky first.", except what sends the first
// .kdbx to a card without one.
//
// Replacing or deleting a .kdbx locks the vault and goes back to the unlock
// page, so the next unlock runs on the new file.
#pragma once

#include <stdbool.h>

// Handles one command line; false if it isn't a file command.
bool files_handle(char *line);

// Call about once a second: drops a send that stopped part-way.
void files_tick(void);

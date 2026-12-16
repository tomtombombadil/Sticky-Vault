// Sticky Vault - the owner's name and contact shown on the lock screen
// ("Property of ... Please contact if found: ..."), set over USB from the
// web flasher page. Kept in NVS; not secret.
#pragma once

#include <stdbool.h>

#define OWNER_MAX 48  // characters each, printable ASCII

// Loads the saved details and hands them to the lock screen. After NVS.
void owner_init(void);

// USB console commands (true if the line was one of them):
//   owner?                     -> "owner ok <name>\t<contact>"
//   owner <name>\t<contact>    -> saves them (either may be empty) -> "owner ok ..."
bool owner_handle(const char *line);

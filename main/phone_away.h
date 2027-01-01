// Sticky Vault - has the phone left? (Tom, 2027-01-01: he walks away and the Sticky
// locks.) Goes by signal strength: in his house the Bluetooth link itself held from the
// 2nd floor to the basement. Measured there, phone in a pocket: desk -34 to -51 dBm,
// hall -63 to -73, a floor down -81 to -93. Plain C, host-tested with that walk.
#pragma once

#include <stdbool.h>

#define AWAY_ROOM_DBM  -60  // out of the room
#define AWAY_FLOOR_DBM -78  // a floor away
#define AWAY_SECONDS   10   // this long, so passing behind a body doesn't count
#define GONE_SECONDS   20   // no link at all this long

typedef struct {
    bool near;    // it was here since the unlock: a phone left at home locks nothing
    int seconds;  // weaker than the limit, or gone, for so long
} phone_away_t;

// Once a second. open = unlocked; dbm = the phone's signal, 0 = not connected; limit =
// one of the above, 0 = off. True: it left, lock now.
bool phone_away_step(phone_away_t *s, bool open, int dbm, int limit);

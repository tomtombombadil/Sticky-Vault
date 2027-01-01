// Sticky Vault - see phone_away.h.
#include "phone_away.h"

#define NEAR_MARGIN 6  // dB better than the limit: really here

bool phone_away_step(phone_away_t *s, bool open, int dbm, int limit)
{
    if (!open || limit == 0) {
        *s = (phone_away_t){0};
        return false;
    }
    if (dbm != 0 && dbm >= limit) {
        s->seconds = 0;
        if (dbm >= limit + NEAR_MARGIN) s->near = true;
        return false;
    }
    if (!s->near) return false;
    if (++s->seconds < (dbm == 0 ? GONE_SECONDS : AWAY_SECONDS)) return false;
    *s = (phone_away_t){0};
    return true;
}

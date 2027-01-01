// The walk-away lock, against a real walk (Tom's house, 2027-01-01).
#include "phone_away.h"

#include <stdio.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

// From the Sticky's log: second, dBm (kept until the next one).
static const int k_walk[][2] = {
    {150, -38}, {159, -34}, {165, -38}, {171, -42}, {180, -51}, {185, -44}, {226, -50}, {231, -63}, {236, -67},
    {244, -72}, {249, -67}, {288, -73}, {293, -79}, {299, -84}, {304, -88}, {322, -93}, {329, -89}, {358, -93},
    {364, -88}, {391, -84}, {399, -88}, {423, -92}, {428, -88}, {433, -93}, {438, -88}, {443, -82}, {448, -88},
    {454, -81}, {468, -74}, {473, -57}, {478, -43}, {495, -39}, {503, -50}, {508, -42}};
#define WALK (sizeof k_walk / sizeof k_walk[0])

static int walk(int limit)  // the second it locks, 0 = never
{
    phone_away_t s = {0};
    for (size_t i = 0; i + 1 < WALK; i++) {
        for (int t = k_walk[i][0]; t < k_walk[i + 1][0]; t++) {
            if (phone_away_step(&s, true, k_walk[i][1], limit)) return t;
        }
    }
    return 0;
}

static int hold(phone_away_t *s, int dbm, int limit, int seconds)  // times it locks
{
    int n = 0;
    while (seconds--) n += phone_away_step(s, true, dbm, limit);
    return n;
}

int main(void)
{
    const int room = walk(AWAY_ROOM_DBM), floor = walk(AWAY_FLOOR_DBM);
    printf("the walk: left the desk at 231 s, the floor at 293 s; locks at %d s (room), %d s (floor)\n", room, floor);
    CHECK(room >= 231 && room <= 245);    // in the hall, not at the desk
    CHECK(floor >= 293 && floor <= 306);  // on the stairs or in the kitchen, not in the hall
    CHECK(walk(0) == 0);

    phone_away_t s = {0};
    CHECK(hold(&s, -90, AWAY_ROOM_DBM, 600) == 0);  // never near since the unlock
    CHECK(hold(&s, 0, AWAY_ROOM_DBM, 600) == 0);    // no phone at all
    CHECK(hold(&s, -40, AWAY_ROOM_DBM, 5) == 0);
    CHECK(hold(&s, -70, AWAY_ROOM_DBM, AWAY_SECONDS - 1) == 0);  // a short dip
    CHECK(hold(&s, -40, AWAY_ROOM_DBM, 1) == 0);
    CHECK(hold(&s, -70, AWAY_ROOM_DBM, AWAY_SECONDS - 1) == 0);  // starts over
    CHECK(hold(&s, -40, AWAY_ROOM_DBM, 1) == 0);
    CHECK(hold(&s, 0, AWAY_ROOM_DBM, GONE_SECONDS - 1) == 0);  // a short break in the link
    CHECK(hold(&s, 0, AWAY_ROOM_DBM, 1) == 1);
    CHECK(hold(&s, 0, AWAY_ROOM_DBM, 600) == 0);  // once
    hold(&s, -40, AWAY_ROOM_DBM, 5);
    phone_away_step(&s, false, -40, AWAY_ROOM_DBM);  // locked: forgets the phone was near
    CHECK(hold(&s, -70, AWAY_ROOM_DBM, 600) == 0);
    printf(fails ? "phone_away: %d FAILED\n" : "phone_away: ok\n", fails);
    return fails != 0;
}

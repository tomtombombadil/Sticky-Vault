// The messages about a security key: round trips, and nothing wrong gets through.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "key_msg.h"

#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

int main(void)
{
    srand(3);
    key_question_t q[4];
    for (size_t i = 0; i < sizeof q; i++) ((uint8_t *)q)[i] = (uint8_t)rand();
    const uint8_t lens[4] = {64, 48, 192, 96};
    for (int i = 0; i < 4; i++) q[i].cred_len = lens[i];
    uint8_t out[KEY_MSG_MAX], a[2][32], want[64];
    for (int i = 0; i < 64; i++) want[i] = (uint8_t)rand();
    CHECK(key_msg_unlock(q, 4, out) == 2 + 4 * 65 + 64 + 48 + 192 + 96 && out[0] == 1 && out[1] == 4);
    CHECK(memcmp(out + 2, q[0].salt, 64) == 0 && out[66] == 64 && memcmp(out + 67, q[0].cred, 64) == 0);
    CHECK(memcmp(out + 131, q[1].salt, 64) == 0 && out[195] == 48);
    CHECK(key_msg_unlock(q, 0, out) == 0 && key_msg_unlock(q, 5, out) == 0);
    q[1].cred_len = 193;
    CHECK(key_msg_unlock(q, 2, out) == 0);
    q[1].cred_len = 0;
    CHECK(key_msg_unlock(q, 2, out) == 0 && key_msg_unlock(q, 1, out) == 131);

    uint8_t in[KEY_MSG_BACK_MAX + 1] = {1};
    size_t which = 9;
    memcpy(in + 1, q[0].salt, 8);
    in[9] = 2;
    memcpy(in + 10, want, 64);
    CHECK(key_msg_unlock_answer(q, 3, in, 74, &which, a) && which == 2 && memcmp(a, want, 64) == 0);
    CHECK(!key_msg_unlock_answer(q, 2, in, 74, &which, a));  // no such key
    for (size_t n = 0; n < sizeof in; n++) CHECK(n == 74 || !key_msg_unlock_answer(q, 3, in, n, &which, a));
    for (int i = 0; i < 9; i++) {  // another kind, or to another question
        in[i] ^= 1;
        CHECK(!key_msg_unlock_answer(q, 3, in, 74, &which, a));
        in[i] ^= 1;
    }
    CHECK(!key_msg_add_answer(q, in, 74, a));

    CHECK(key_msg_add(q, out) == 65 && out[0] == 2 && memcmp(out + 1, q[0].salt, 64) == 0);
    for (size_t cred = 0; cred < 194; cred++) {
        key_question_t k = q[0];
        in[0] = 2;
        memcpy(in + 9, want, 64);
        in[73] = (uint8_t)cred;
        for (size_t i = 0; i < cred && 74 + i < sizeof in; i++) in[74 + i] = (uint8_t)(i + 1);
        const bool ok = cred >= 1 && cred <= 192;
        CHECK(key_msg_add_answer(&k, in, 74 + cred, a) == ok);
        if (ok) CHECK(k.cred_len == cred && memcmp(k.cred, in + 74, cred) == 0 && memcmp(a, want, 64) == 0);
        CHECK(!key_msg_add_answer(&k, in, 73 + cred, a) && (cred == 0 || !key_msg_add_answer(&k, in, 75 + cred, a)));
    }
    printf("key_msg: ok\n");
    return 0;
}

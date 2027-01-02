#include "key_msg.h"

#include <string.h>

enum { UNLOCK = 1, ADD = 2, SALTS = 64, ID = 8 };

size_t key_msg_unlock(const key_question_t *q, size_t n, uint8_t out[KEY_MSG_MAX])
{
    if (n == 0 || n > KEY_MSG_KEYS) return 0;
    size_t at = 0;
    out[at++] = UNLOCK;
    out[at++] = (uint8_t)n;
    for (size_t i = 0; i < n; i++) {
        if (q[i].cred_len == 0 || q[i].cred_len > KEY_MSG_CRED_MAX) return 0;
        memcpy(out + at, q[i].salt, SALTS);
        at += SALTS;
        out[at++] = q[i].cred_len;
        memcpy(out + at, q[i].cred, q[i].cred_len);
        at += q[i].cred_len;
    }
    return at;
}

size_t key_msg_add(const key_question_t *q, uint8_t out[KEY_MSG_MAX])
{
    out[0] = ADD;
    memcpy(out + 1, q->salt, SALTS);
    return 1 + SALTS;
}

bool key_msg_unlock_answer(const key_question_t *q, size_t n, const uint8_t *in, size_t len, size_t *which,
                           uint8_t answer[2][32])
{
    if (len != 1 + ID + 1 + SALTS || in[0] != UNLOCK || memcmp(in + 1, q[0].salt, ID) != 0 || in[1 + ID] >= n) return false;
    *which = in[1 + ID];
    memcpy(answer, in + 1 + ID + 1, SALTS);
    return true;
}

bool key_msg_add_answer(key_question_t *q, const uint8_t *in, size_t len, uint8_t answer[2][32])
{
    const size_t head = 1 + ID + SALTS + 1;
    if (len <= head || in[0] != ADD || memcmp(in + 1, q->salt, ID) != 0) return false;
    const size_t cred = in[head - 1];
    if (cred == 0 || cred > KEY_MSG_CRED_MAX || len != head + cred) return false;
    memcpy(answer, in + 1 + ID, SALTS);
    memset(q->cred, 0, sizeof q->cred);
    memcpy(q->cred, in + head, cred);
    q->cred_len = (uint8_t)cred;
    return true;
}

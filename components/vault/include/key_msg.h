// What the Sticky and the phone app say to each other about a security key. Plain C, host-tested.
// The app's side: KeyAsk.java. Nothing in a question is secret; an answer is (wipe it).
//
//   To the app, unlock:  1, n, n times: salt (32), next salt (32), length, credential
//   To the app, add:     2, salt (32), next salt (32)
//   Back, unlock:        1, the question's first 8 salt bytes, which (0 to n - 1), two answers (64)
//   Back, added:         2, the same 8, two answers (64), length, credential
// The 8 bytes tell an answer to this question from a late one to the question before.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KEY_MSG_KEYS     4
#define KEY_MSG_CRED_MAX 192
#define KEY_MSG_MAX      (2 + KEY_MSG_KEYS * (64 + 1 + KEY_MSG_CRED_MAX))
#define KEY_MSG_BACK_MAX (1 + 8 + 64 + 1 + KEY_MSG_CRED_MAX)

typedef struct {
    uint8_t salt[2][32];  // what it is asked now, and the next time
    uint8_t cred_len;
    uint8_t cred[KEY_MSG_CRED_MAX];
} key_question_t;

// Returns the length, 0 if it can't be.
size_t key_msg_unlock(const key_question_t *q, size_t n, uint8_t out[KEY_MSG_MAX]);
size_t key_msg_add(const key_question_t *q, uint8_t out[KEY_MSG_MAX]);  // its salts only
// Checks every length. False: not an answer to this question.
bool key_msg_unlock_answer(const key_question_t *q, size_t n, const uint8_t *in, size_t len, size_t *which,
                           uint8_t answer[2][32]);
bool key_msg_add_answer(key_question_t *q, const uint8_t *in, size_t len, uint8_t answer[2][32]);  // fills cred

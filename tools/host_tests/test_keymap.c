// Host tests for components/ble/keymap.c: every printable ASCII character
// types on every layout, and known keys per layout.
#include <stdio.h>
#include <string.h>

#include "keymap.h"

static int s_fail;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); s_fail++; } } while (0)

static int is(keymap_t m, uint32_t ch, uint8_t mod, uint8_t usage, int count)
{
    keystroke_t k[2];
    const int n = keymap_char(m, ch, k);
    return n == count && k[0].mod == mod && k[0].usage == usage &&
           (count == 1 || (k[1].mod == 0 && k[1].usage == KEY_SPACE));
}

int main(void)
{
    for (int m = 0; m < KEYMAP_COUNT; m++) {
        for (uint32_t ch = 0x20; ch < 0x7F; ch++) {
            keystroke_t k[2];
            if (keymap_char((keymap_t)m, ch, k) == 0) {
                printf("FAIL %s can't type '%c'\n", keymap_name((keymap_t)m), (char)ch);
                s_fail++;
            }
        }
        // No two characters on the same key + modifier (a table typo).
        for (uint32_t a = 0x21; a < 0x180; a++) {
            keystroke_t ka[2];
            if (keymap_char((keymap_t)m, a, ka) != 1) continue;
            for (uint32_t b = a + 1; b < 0x180; b++) {
                keystroke_t kb[2];
                if (keymap_char((keymap_t)m, b, kb) == 1 && kb[0].mod == ka[0].mod && kb[0].usage == ka[0].usage) {
                    printf("FAIL %s: U+%04X and U+%04X on one key\n", keymap_name((keymap_t)m), (unsigned)a, (unsigned)b);
                    s_fail++;
                }
            }
        }
    }
    // US
    CHECK(is(KEYMAP_US_ANSI, 'a', 0, 0x04, 1));
    CHECK(is(KEYMAP_US_ANSI, 'Z', KEY_MOD_SHIFT, 0x1D, 1));
    CHECK(is(KEYMAP_US_ANSI, '@', KEY_MOD_SHIFT, 0x1F, 1));
    CHECK(is(KEYMAP_US_ANSI, '\t', 0, KEY_TAB, 1));
    CHECK(is(KEYMAP_US_ANSI, '\n', 0, KEY_ENTER, 1));
    CHECK(keymap_char(KEYMAP_US_ANSI, 0xE9, (keystroke_t[2]){0}) == 0);  // é
    // UK
    CHECK(is(KEYMAP_UK_ISO, '"', KEY_MOD_SHIFT, 0x1F, 1));
    CHECK(is(KEYMAP_UK_ISO, '@', KEY_MOD_SHIFT, 0x34, 1));
    CHECK(is(KEYMAP_UK_ISO, 0xA3, KEY_MOD_SHIFT, 0x20, 1));  // £
    CHECK(is(KEYMAP_UK_ISO, '\\', 0, 0x64, 1));
    CHECK(is(KEYMAP_UK_ISO, '#', 0, 0x32, 1));
    // German
    CHECK(is(KEYMAP_DE_QWERTZ, 'z', 0, 0x1C, 1));
    CHECK(is(KEYMAP_DE_QWERTZ, 'Y', KEY_MOD_SHIFT, 0x1D, 1));
    CHECK(is(KEYMAP_DE_QWERTZ, '@', KEY_MOD_ALTGR, 0x14, 1));
    CHECK(is(KEYMAP_DE_QWERTZ, 0xDF, 0, 0x2D, 1));          // ß
    CHECK(is(KEYMAP_DE_QWERTZ, 0xFC, 0, 0x2F, 1));          // ü
    CHECK(is(KEYMAP_DE_QWERTZ, '^', 0, 0x35, 2));           // dead
    CHECK(is(KEYMAP_DE_QWERTZ, '`', KEY_MOD_SHIFT, 0x2E, 2));
    CHECK(is(KEYMAP_DE_QWERTZ, '{', KEY_MOD_ALTGR, 0x24, 1));
    CHECK(is(KEYMAP_DE_QWERTZ, '-', 0, 0x38, 1));
    // French
    CHECK(is(KEYMAP_FR_AZERTY, 'a', 0, 0x14, 1));
    CHECK(is(KEYMAP_FR_AZERTY, 'q', 0, 0x04, 1));
    CHECK(is(KEYMAP_FR_AZERTY, 'z', 0, 0x1A, 1));
    CHECK(is(KEYMAP_FR_AZERTY, 'w', 0, 0x1D, 1));
    CHECK(is(KEYMAP_FR_AZERTY, 'm', 0, 0x33, 1));
    CHECK(is(KEYMAP_FR_AZERTY, 'r', 0, 0x15, 1));
    CHECK(is(KEYMAP_FR_AZERTY, ',', 0, 0x10, 1));
    CHECK(is(KEYMAP_FR_AZERTY, '1', KEY_MOD_SHIFT, 0x1E, 1));
    CHECK(is(KEYMAP_FR_AZERTY, '@', KEY_MOD_ALTGR, 0x27, 1));
    CHECK(is(KEYMAP_FR_AZERTY, '~', KEY_MOD_ALTGR, 0x1F, 2));
    CHECK(is(KEYMAP_FR_AZERTY, 0xE9, 0, 0x1F, 1));          // é
    // UTF-8
    const char *s = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\xC3";
    CHECK(keymap_next_utf8(&s) == 'a');
    CHECK(keymap_next_utf8(&s) == 0xE9);
    CHECK(keymap_next_utf8(&s) == 0x20AC);
    CHECK(keymap_next_utf8(&s) == 0x1F600);
    CHECK(keymap_next_utf8(&s) == 0xFFFD);
    CHECK(keymap_next_utf8(&s) == 0);
    CHECK(keymap_untypable(KEYMAP_US_ANSI, "p@ss w0rd!\t") == 0);
    CHECK(keymap_untypable(KEYMAP_US_ANSI, "caf\xC3\xA9 \xE2\x82\xAC") == 2);
    CHECK(keymap_untypable(KEYMAP_FR_AZERTY, "caf\xC3\xA9 \xE2\x82\xAC") == 0);
    printf(s_fail ? "keymap: %d FAILED\n" : "keymap: all passed\n", s_fail);
    return s_fail ? 1 : 0;
}

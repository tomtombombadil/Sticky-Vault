// Sticky Vault - text to keyboard key presses, by the computer's keyboard
// layout. A Bluetooth keyboard sends key positions (HID usages), not
// letters: the computer turns them into letters with its own layout, so the
// Sticky must press the keys that make the wanted letter on that layout.
// Plain C, no hardware: host-tested (tools/host_tests/test_keymap.c).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    KEYMAP_US_ANSI = 0,
    KEYMAP_UK_ISO,
    KEYMAP_DE_QWERTZ,
    KEYMAP_FR_AZERTY,
    KEYMAP_COUNT,
} keymap_t;

// HID modifier bits (first byte of a keyboard report).
#define KEY_MOD_CTRL  0x01
#define KEY_MOD_SHIFT 0x02
#define KEY_MOD_ALT   0x04
#define KEY_MOD_GUI   0x08
#define KEY_MOD_ALTGR 0x40  // Right Alt

// A few HID usages the app needs by name.
#define KEY_ENTER     0x28
#define KEY_ESCAPE    0x29
#define KEY_BACKSPACE 0x2A
#define KEY_TAB       0x2B
#define KEY_SPACE     0x2C

typedef struct {
    uint8_t mod;
    uint8_t usage;
} keystroke_t;

const char *keymap_name(keymap_t map);  // "US", "UK", "German", "French"

// The key presses that type one Unicode character on `map` (a dead key is
// followed by Space). Returns how many (1 or 2), or 0 if the layout can't
// type it.
int keymap_char(keymap_t map, uint32_t ch, keystroke_t out[2]);

// Decodes one UTF-8 character from *s and moves *s past it. Returns 0 at
// the end of the string; a broken sequence gives U+FFFD (which no layout
// types).
uint32_t keymap_next_utf8(const char **s);

// How many characters of `text` the layout can't type (checked before
// typing anything, so a password is never typed half right).
size_t keymap_untypable(keymap_t map, const char *text);

#ifdef __cplusplus
}
#endif

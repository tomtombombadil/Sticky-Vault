// Sticky Vault - macros: what a Macro Pad key types. Plain C, no hardware:
// host-tested (tools/host_tests/test_macro.c).
//
// The macros file (vault/macros.txt on the SD card, edited on the PC) has
// one key per line:   Label = what it types
//   "text"            types the text (\" for a quote, \\ for a backslash)
//   {Ctrl+Shift+Esc}  a key with modifiers: Ctrl, Shift, Alt, AltGr,
//                     Win (also GUI, Cmd); keys: A-Z, 0-9, F1-F24, Enter,
//                     Esc, Tab, Space, Backspace, Delete, Insert, Home, End,
//                     PageUp, PageDown, Up, Down, Left, Right, PrintScreen,
//                     or any single character, e.g. {Ctrl+/}
//   {Wait 500}        pause, in milliseconds (up to 30000)
//   {Mute}            media keys: Mute, VolumeUp, VolumeDown, PlayPause,
//                     NextTrack, PrevTrack, Stop, BrightnessUp,
//                     BrightnessDown (no modifiers)
// Parts follow each other:   Sign = "Best regards,"{Enter}"Tom"
// Lines starting with # and empty lines are skipped. Up to MACRO_MAX keys.
#pragma once

#include <stddef.h>

#include "keymap.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MACRO_MAX        48
#define MACRO_LABEL_MAX  24   // characters shown on a key
#define MACRO_STEPS_MAX  2048 // key presses one macro may send (ble_keyboard_send's limit)
#define MACRO_WAIT_MAX   30000 // longest {Wait N}, in milliseconds

// A pause step: mod = KEY_WAIT_MOD, usage = 10 ms units.
#define KEY_WAIT_MOD 0xFF
// A media key step: mod = KEY_MEDIA_MOD, usage = consumer usage (< 0x100).
#define KEY_MEDIA_MOD 0xFE

typedef struct {
    char label[MACRO_LABEL_MAX + 1];
    const char *source;  // the part after '=' (points into the file text)
    int line;            // 1-based line in the file
} macro_t;

// Splits the file text into macros (the text is changed in place: each
// source is cut at its line end, so keep the text while the macros are
// used). Returns how many; lines without '=' or with an empty label are
// skipped and the first such line is put in *bad_line (0 if none).
size_t macro_parse_file(char *text, macro_t *out, size_t max, int *bad_line);

// Turns a macro's source into key presses for `map`. Returns how many, or
// -1 if the source is wrong (*error = a short reason, e.g.
// "Unknown key: Foo") or -2 if the layout can't type a character.
int macro_compile(const char *source, keymap_t map, keystroke_t *out, size_t max, const char **error);

// The macros used when there is no macros file.
extern const char macro_defaults[];

#ifdef __cplusplus
}
#endif

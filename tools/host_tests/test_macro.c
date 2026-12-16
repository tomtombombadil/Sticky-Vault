// Host tests for the macro parser and compiler (components/ble/macro.c).
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "macro.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static int compile(const char *src, keymap_t map, keystroke_t *out, const char **err)
{
    return macro_compile(src, map, out, MACRO_STEPS_MAX, err);
}

int main(void)
{
    keystroke_t ks[MACRO_STEPS_MAX];
    const char *err;

    // File parsing.
    char file[] = "# comment\n\nCopy = {Ctrl+C}\r\n  Sign  =  \"Hi\"{Enter}  \nno equals here\n = {Tab}\n"
                  "A very long label that is cut off = {Tab}\n";
    macro_t m[8];
    int bad = -1;
    size_t n = macro_parse_file(file, m, 8, &bad);
    CHECK(n == 3);
    CHECK(strcmp(m[0].label, "Copy") == 0 && strcmp(m[0].source, "{Ctrl+C}") == 0 && m[0].line == 3);
    CHECK(strcmp(m[1].label, "Sign") == 0 && strcmp(m[1].source, "\"Hi\"{Enter}") == 0);
    CHECK(strlen(m[2].label) == MACRO_LABEL_MAX);
    CHECK(bad == 5);

    // Defaults all compile on every layout.
    static char defaults[4096], d2[4096];
    assert(strlen(macro_defaults) < sizeof defaults);
    strcpy(defaults, macro_defaults);
    n = macro_parse_file(defaults, m, 8, &bad);
    CHECK(n == 8 && bad == 0);
    strcpy(d2, macro_defaults);
    macro_t all[MACRO_MAX];
    n = macro_parse_file(d2, all, MACRO_MAX, &bad);
    CHECK(n == 12);
    for (keymap_t map = 0; map < KEYMAP_COUNT; map++) {
        for (size_t i = 0; i < n; i++) CHECK(compile(all[i].source, map, ks, &err) > 0);
    }

    // Shortcuts: Ctrl+C presses the key that types c on the layout.
    CHECK(compile("{Ctrl+C}", KEYMAP_US_ANSI, ks, &err) == 1 && ks[0].mod == KEY_MOD_CTRL && ks[0].usage == 0x06);
    CHECK(compile("{ctrl + shift + esc}", KEYMAP_US_ANSI, ks, &err) == 1 &&
          ks[0].mod == (KEY_MOD_CTRL | KEY_MOD_SHIFT) && ks[0].usage == 0x29);
    CHECK(compile("{Ctrl+A}", KEYMAP_FR_AZERTY, ks, &err) == 1 && ks[0].usage == 0x14);  // A is on Q
    CHECK(compile("{Ctrl+Z}", KEYMAP_DE_QWERTZ, ks, &err) == 1 && ks[0].usage == 0x1C);  // Z is on Y
    CHECK(compile("{Win+L}", KEYMAP_US_ANSI, ks, &err) == 1 && ks[0].mod == KEY_MOD_GUI && ks[0].usage == 0x0F);
    CHECK(compile("{F5}", KEYMAP_US_ANSI, ks, &err) == 1 && ks[0].mod == 0 && ks[0].usage == 0x3E);
    CHECK(compile("{F13}", KEYMAP_US_ANSI, ks, &err) == 1 && ks[0].usage == 0x68);
    CHECK(compile("{Alt+F4}", KEYMAP_US_ANSI, ks, &err) == 1 && ks[0].mod == KEY_MOD_ALT && ks[0].usage == 0x3D);
    CHECK(compile("{Ctrl++}", KEYMAP_US_ANSI, ks, &err) == 1 && (ks[0].mod & KEY_MOD_CTRL) && ks[0].usage == 0x2E);
    CHECK(compile("{+}", KEYMAP_US_ANSI, ks, &err) == 1 && ks[0].mod == KEY_MOD_SHIFT && ks[0].usage == 0x2E);
    CHECK(compile("{Up}{Down}{Left}{Right}", KEYMAP_US_ANSI, ks, &err) == 4 && ks[3].usage == 0x4F);

    // Text and mixes.
    CHECK(compile("\"Hi\"{Enter}\"there\"", KEYMAP_US_ANSI, ks, &err) == 8);
    CHECK(ks[0].mod == KEY_MOD_SHIFT && ks[0].usage == 0x0B && ks[2].usage == 0x28);
    CHECK(compile("\"say \\\"x\\\" \\\\\"", KEYMAP_US_ANSI, ks, &err) == 9);
    CHECK(compile("\"\xC3\xA9\"", KEYMAP_FR_AZERTY, ks, &err) == 1);  // é is a key on French
    CHECK(compile("\"\xC3\xA9\"", KEYMAP_US_ANSI, ks, &err) == -2);

    // Media keys.
    CHECK(compile("{Mute}{volumeup}", KEYMAP_US_ANSI, ks, &err) == 2 && ks[0].mod == KEY_MEDIA_MOD &&
          ks[0].usage == 0xE2 && ks[1].usage == 0xE9);

    // Waits.
    CHECK(compile("{Win+R}{Wait 500}\"cmd\"{Enter}", KEYMAP_US_ANSI, ks, &err) == 6);
    CHECK(ks[1].mod == KEY_WAIT_MOD && ks[1].usage == 50);
    CHECK(compile("{Wait 3000}", KEYMAP_US_ANSI, ks, &err) == 2 && ks[0].usage == 255 && ks[1].usage == 45);
    CHECK(compile("{Wait 2550}", KEYMAP_US_ANSI, ks, &err) == 1 && ks[0].usage == 255);
    CHECK(compile("{Wait 0}", KEYMAP_US_ANSI, ks, &err) == 1 && ks[0].usage == 0);
    CHECK(compile("{Wait 30000}", KEYMAP_US_ANSI, ks, &err) == 12);
    CHECK(compile("{Wait 30001}", KEYMAP_US_ANSI, ks, &err) == -1 && err != NULL);
    // A long text (a real macro): 900 characters type as 900+ key presses.
    {
        static char longsrc[1000];
        longsrc[0] = '"';
        for (int i = 1; i <= 900; i++) longsrc[i] = (char)('a' + i % 26);
        strcpy(longsrc + 901, "\"");
        CHECK(compile(longsrc, KEYMAP_US_ANSI, ks, &err) >= 900);
    }

    // Errors.
    CHECK(compile("Hello", KEYMAP_US_ANSI, ks, &err) == -1 && err != NULL);
    CHECK(compile("\"open", KEYMAP_US_ANSI, ks, &err) == -1);
    CHECK(compile("{Ctrl+C", KEYMAP_US_ANSI, ks, &err) == -1);
    CHECK(compile("{Hyper+C}", KEYMAP_US_ANSI, ks, &err) == -1);
    CHECK(compile("{Banana}", KEYMAP_US_ANSI, ks, &err) == -1);
    CHECK(compile("{}", KEYMAP_US_ANSI, ks, &err) == -1);
    CHECK(compile("", KEYMAP_US_ANSI, ks, &err) == -1);
    CHECK(macro_compile("\"abcdef\"", KEYMAP_US_ANSI, ks, 3, &err) == -1);

    if (fails) return 1;
    printf("macro: all passed\n");
    return 0;
}

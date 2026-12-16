// Sticky Vault - text to key presses for the US, UK, German and French
// keyboard layouts. See keymap.h.
//
// Each layout is a list of keys (HID usage) with the character the key
// gives alone, with Shift and with AltGr (right Alt), and which of those are
// dead keys (they wait for the next key, so Space follows to get the mark
// itself). Letters come from a 26-letter string: the letter each of the
// keys a..z (usages 0x04..0x1D) types on that layout.
#include "keymap.h"

#include <string.h>

typedef struct {
    uint8_t usage;
    uint16_t ch[3];  // alone, Shift, AltGr (0 = nothing)
    uint8_t dead;    // bit 0 alone, bit 1 Shift, bit 2 AltGr
} key_t_;

typedef struct {
    const char *name;
    const char *letters;  // 26: the letter on keys a..z; '.' = not a letter there
    const key_t_ *keys;
    size_t count;
} layout_t;

#define DEAD_ALONE 1
#define DEAD_SHIFT 2
#define DEAD_ALTGR 4

static const key_t_ k_us[] = {
    {0x1E, {'1', '!', 0}, 0},  {0x1F, {'2', '@', 0}, 0},  {0x20, {'3', '#', 0}, 0},
    {0x21, {'4', '$', 0}, 0},  {0x22, {'5', '%', 0}, 0},  {0x23, {'6', '^', 0}, 0},
    {0x24, {'7', '&', 0}, 0},  {0x25, {'8', '*', 0}, 0},  {0x26, {'9', '(', 0}, 0},
    {0x27, {'0', ')', 0}, 0},  {0x2D, {'-', '_', 0}, 0},  {0x2E, {'=', '+', 0}, 0},
    {0x2F, {'[', '{', 0}, 0},  {0x30, {']', '}', 0}, 0},  {0x31, {'\\', '|', 0}, 0},
    {0x33, {';', ':', 0}, 0},  {0x34, {'\'', '"', 0}, 0}, {0x35, {'`', '~', 0}, 0},
    {0x36, {',', '<', 0}, 0},  {0x37, {'.', '>', 0}, 0},  {0x38, {'/', '?', 0}, 0},
};

static const key_t_ k_uk[] = {
    {0x1E, {'1', '!', 0}, 0},     {0x1F, {'2', '"', 0}, 0},      {0x20, {'3', 0xA3, 0}, 0},
    {0x21, {'4', '$', 0x20AC}, 0}, {0x22, {'5', '%', 0}, 0},     {0x23, {'6', '^', 0}, 0},
    {0x24, {'7', '&', 0}, 0},     {0x25, {'8', '*', 0}, 0},      {0x26, {'9', '(', 0}, 0},
    {0x27, {'0', ')', 0}, 0},     {0x2D, {'-', '_', 0}, 0},      {0x2E, {'=', '+', 0}, 0},
    {0x2F, {'[', '{', 0}, 0},     {0x30, {']', '}', 0}, 0},      {0x32, {'#', '~', 0}, 0},
    {0x33, {';', ':', 0}, 0},     {0x34, {'\'', '@', 0}, 0},     {0x35, {'`', 0xAC, 0}, 0},
    {0x36, {',', '<', 0}, 0},     {0x37, {'.', '>', 0}, 0},      {0x38, {'/', '?', 0}, 0},
    {0x64, {'\\', '|', 0}, 0},
};

static const key_t_ k_de[] = {
    {0x14, {0, 0, '@'}, 0},        {0x08, {0, 0, 0x20AC}, 0},     {0x10, {0, 0, 0xB5}, 0},
    {0x1E, {'1', '!', 0}, 0},      {0x1F, {'2', '"', 0xB2}, 0},   {0x20, {'3', 0xA7, 0xB3}, 0},
    {0x21, {'4', '$', 0}, 0},      {0x22, {'5', '%', 0}, 0},      {0x23, {'6', '&', 0}, 0},
    {0x24, {'7', '/', '{'}, 0},    {0x25, {'8', '(', '['}, 0},    {0x26, {'9', ')', ']'}, 0},
    {0x27, {'0', '=', '}'}, 0},    {0x2D, {0xDF, '?', '\\'}, 0},
    {0x2E, {0xB4, '`', 0}, DEAD_ALONE | DEAD_SHIFT},
    {0x2F, {0xFC, 0xDC, 0}, 0},    {0x30, {'+', '*', '~'}, 0},    {0x32, {'#', '\'', 0}, 0},
    {0x33, {0xF6, 0xD6, 0}, 0},    {0x34, {0xE4, 0xC4, 0}, 0},
    {0x35, {'^', 0xB0, 0}, DEAD_ALONE},
    {0x36, {',', ';', 0}, 0},      {0x37, {'.', ':', 0}, 0},      {0x38, {'-', '_', 0}, 0},
    {0x64, {'<', '>', '|'}, 0},
};

static const key_t_ k_fr[] = {
    {0x08, {0, 0, 0x20AC}, 0},     {0x10, {',', '?', 0}, 0},      {0x33, {'m', 'M', 0}, 0},
    {0x1E, {'&', '1', 0}, 0},      {0x1F, {0xE9, '2', '~'}, DEAD_ALTGR},
    {0x20, {'"', '3', '#'}, 0},    {0x21, {'\'', '4', '{'}, 0},   {0x22, {'(', '5', '['}, 0},
    {0x23, {'-', '6', '|'}, 0},    {0x24, {0xE8, '7', '`'}, DEAD_ALTGR},
    {0x25, {'_', '8', '\\'}, 0},   {0x26, {0xE7, '9', '^'}, 0},   {0x27, {0xE0, '0', '@'}, 0},
    {0x2D, {')', 0xB0, ']'}, 0},   {0x2E, {'=', '+', '}'}, 0},
    {0x2F, {'^', 0xA8, 0}, DEAD_ALONE | DEAD_SHIFT},
    {0x30, {'$', 0xA3, 0xA4}, 0},  {0x32, {'*', 0xB5, 0}, 0},     {0x34, {0xF9, '%', 0}, 0},
    {0x35, {0xB2, 0, 0}, 0},       {0x36, {';', '.', 0}, 0},      {0x37, {':', '/', 0}, 0},
    {0x38, {'!', 0xA7, 0}, 0},     {0x64, {'<', '>', 0}, 0},
};

#define N(a) (sizeof(a) / sizeof((a)[0]))

static const layout_t k_layouts[KEYMAP_COUNT] = {
    [KEYMAP_US_ANSI] = {"US", "abcdefghijklmnopqrstuvwxyz", k_us, N(k_us)},
    [KEYMAP_UK_ISO] = {"UK", "abcdefghijklmnopqrstuvwxyz", k_uk, N(k_uk)},
    [KEYMAP_DE_QWERTZ] = {"German", "abcdefghijklmnopqrstuvwxzy", k_de, N(k_de)},
    [KEYMAP_FR_AZERTY] = {"French", "qbcdefghijkl.noparstuvzxyw", k_fr, N(k_fr)},
};

const char *keymap_name(keymap_t map)
{
    return map < KEYMAP_COUNT ? k_layouts[map].name : "?";
}

static const uint8_t k_level_mod[3] = {0, KEY_MOD_SHIFT, KEY_MOD_ALTGR};

int keymap_char(keymap_t map, uint32_t ch, keystroke_t out[2])
{
    if (map >= KEYMAP_COUNT || ch == 0) return 0;
    if (ch == '\n') { out[0] = (keystroke_t){0, KEY_ENTER}; return 1; }
    if (ch == '\t') { out[0] = (keystroke_t){0, KEY_TAB}; return 1; }
    if (ch == ' ') { out[0] = (keystroke_t){0, KEY_SPACE}; return 1; }
    const layout_t *l = &k_layouts[map];
    for (int i = 0; i < 26; i++) {
        const char c = l->letters[i];
        if (c == '.') continue;
        if (ch == (uint32_t)c) { out[0] = (keystroke_t){0, (uint8_t)(0x04 + i)}; return 1; }
        if (ch == (uint32_t)(c - 'a' + 'A')) {
            out[0] = (keystroke_t){KEY_MOD_SHIFT, (uint8_t)(0x04 + i)};
            return 1;
        }
    }
    for (size_t k = 0; k < l->count; k++) {
        for (int level = 0; level < 3; level++) {
            if (l->keys[k].ch[level] != ch) continue;
            out[0] = (keystroke_t){k_level_mod[level], l->keys[k].usage};
            if (l->keys[k].dead & (1 << level)) {
                out[1] = (keystroke_t){0, KEY_SPACE};
                return 2;
            }
            return 1;
        }
    }
    return 0;
}

uint32_t keymap_next_utf8(const char **s)
{
    const uint8_t *p = (const uint8_t *)*s;
    if (*p == 0) return 0;
    uint32_t ch;
    int more;
    if (p[0] < 0x80) { ch = p[0]; more = 0; }
    else if ((p[0] & 0xE0) == 0xC0) { ch = p[0] & 0x1F; more = 1; }
    else if ((p[0] & 0xF0) == 0xE0) { ch = p[0] & 0x0F; more = 2; }
    else if ((p[0] & 0xF8) == 0xF0) { ch = p[0] & 0x07; more = 3; }
    else { *s += 1; return 0xFFFD; }
    for (int i = 1; i <= more; i++) {
        if ((p[i] & 0xC0) != 0x80) {  // cut short: skip what we read
            *s += i;
            return 0xFFFD;
        }
        ch = (ch << 6) | (p[i] & 0x3F);
    }
    *s += 1 + more;
    return ch;
}

size_t keymap_untypable(keymap_t map, const char *text)
{
    size_t bad = 0;
    keystroke_t ks[2];
    uint32_t ch;
    while ((ch = keymap_next_utf8(&text)) != 0) {
        if (keymap_char(map, ch, ks) == 0) bad++;
    }
    return bad;
}

// Sticky Vault - macros. See macro.h.
#include "macro.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

const char macro_defaults[] =
    "# Sticky Vault macros: one key per line, Label = what it types.\n"
    "# Make your own on the web flasher page (Macro Pad keys), which sends\n"
    "# them to vault/macros.txt on the Sticky. Change the sample text to yours.\n"
    "Sign Off = \"Best regards,\"{Enter}{Enter}\"Your Name\"{Enter}\"Your Job Title\"{Enter}\"Your Phone Number\"\n"
    "Out of Office = \"Thank you for your message. I am out of the office until Monday and will reply when I am back. For anything urgent, please call the front office.\"\n"
    "Home Address = \"Your Name\"{Enter}\"123 Main Street\"{Enter}\"Your Town, ST 12345\"\n"
    "Meeting Link = \"Here is the link for our meeting: https://meet.example.com/your-room\"\n"
    "Dated Notes = {Win+R}{Wait 600}\"notepad\"{Enter}{Wait 1500}{F5}{Enter}{Enter}\n"
    "Command Prompt = {Win+R}{Wait 600}\"cmd\"{Enter}\n"
    "Wi-Fi Details = {Win+R}{Wait 600}\"cmd /k netsh wlan show interfaces\"{Enter}\n"
    "Network Check = {Win+R}{Wait 600}\"cmd /k ping -n 4 8.8.8.8\"{Enter}\n"
    "Bluetooth Settings = {Win+R}{Wait 600}\"ms-settings:bluetooth\"{Enter}\n"
    "Open a Website = {Win+R}{Wait 600}\"https://www.wikipedia.org\"{Enter}\n"
    "Screen to Paint = {PrintScreen}{Wait 500}{Win+R}{Wait 600}\"mspaint\"{Enter}{Wait 2500}{Ctrl+V}\n"
    "Mute and Lock = {Mute}{Wait 200}{Win+L}\n";

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    char *end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) *--end = 0;
    return s;
}

size_t macro_parse_file(char *text, macro_t *out, size_t max, int *bad_line)
{
    size_t n = 0;
    int line_no = 0;
    if (bad_line) *bad_line = 0;
    char *line = text;
    while (line != NULL && *line != 0 && n < max) {
        line_no++;
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        char *s = trim(line);
        if (*s != 0 && *s != '#') {
            char *eq = strchr(s, '=');
            if (eq == NULL) {
                if (bad_line && !*bad_line) *bad_line = line_no;
            } else {
                *eq = 0;
                char *label = trim(s);
                char *source = trim(eq + 1);
                if (*label == 0) {
                    if (bad_line && !*bad_line) *bad_line = line_no;
                } else {
                    size_t len = strlen(label);
                    if (len > MACRO_LABEL_MAX) len = MACRO_LABEL_MAX;
                    memcpy(out[n].label, label, len);
                    out[n].label[len] = 0;
                    out[n].source = source;
                    out[n].line = line_no;
                    n++;
                }
            }
        }
        line = next;
    }
    return n;
}

typedef struct {
    const char *name;
    uint8_t usage;
} named_key_t;

static const named_key_t k_keys[] = {
    {"Enter", 0x28},     {"Return", 0x28},   {"Esc", 0x29},        {"Escape", 0x29},  {"Backspace", 0x2A},
    {"Tab", 0x2B},       {"Space", 0x2C},    {"PrintScreen", 0x46}, {"PrtSc", 0x46},  {"ScrollLock", 0x47},
    {"Pause", 0x48},     {"Insert", 0x49},   {"Home", 0x4A},       {"PageUp", 0x4B},  {"PgUp", 0x4B},
    {"Delete", 0x4C},    {"Del", 0x4C},      {"End", 0x4D},        {"PageDown", 0x4E}, {"PgDn", 0x4E},
    {"Right", 0x4F},     {"Left", 0x50},     {"Down", 0x51},       {"Up", 0x52},      {"Menu", 0x65},
    {"CapsLock", 0x39},
};

static const struct {
    const char *name;
    uint8_t bit;
} k_mods[] = {
    {"Ctrl", KEY_MOD_CTRL}, {"Control", KEY_MOD_CTRL}, {"Shift", KEY_MOD_SHIFT}, {"Alt", KEY_MOD_ALT},
    {"Option", KEY_MOD_ALT}, {"AltGr", KEY_MOD_ALTGR}, {"Win", KEY_MOD_GUI},     {"GUI", KEY_MOD_GUI},
    {"Cmd", KEY_MOD_GUI},   {"Command", KEY_MOD_GUI}, {"Super", KEY_MOD_GUI},   {"Meta", KEY_MOD_GUI},
};

static const named_key_t k_media[] = {
    {"Mute", 0xE2},      {"VolumeUp", 0xE9},  {"VolUp", 0xE9},       {"VolumeDown", 0xEA},
    {"VolDown", 0xEA},   {"PlayPause", 0xCD}, {"Play", 0xCD},        {"NextTrack", 0xB5},
    {"Next", 0xB5},      {"PrevTrack", 0xB6}, {"Previous", 0xB6},    {"Stop", 0xB7},
    {"BrightnessUp", 0x6F}, {"BrightnessDown", 0x70},
};

// One {...} group. Returns the steps added or -1.
static int compile_group(const char *body, size_t len, keymap_t map, keystroke_t *out, size_t room,
                         const char **error)
{
    char buf[48];
    if (len == 0 || len >= sizeof buf) {
        *error = "Empty or too long {...}";
        return -1;
    }
    memcpy(buf, body, len);
    buf[len] = 0;
    char *s = trim(buf);

    if (strncasecmp(s, "Wait", 4) == 0 && (s[4] == ' ' || s[4] == 0)) {
        char *end;
        const long ms = strtol(s + 4, &end, 10);
        if (end == s + 4 || *trim(end) != 0 || ms < 0 || ms > MACRO_WAIT_MAX) {
            *error = "Wait needs 0 to 30000 (ms)";
            return -1;
        }
        // A step waits up to 2550 ms (255 x 10 ms); longer waits take more.
        long units = (ms + 9) / 10;
        int n = 0;
        do {
            if (room < (size_t)n + 1) goto full;
            const long part = units > 255 ? 255 : units;
            out[n++] = (keystroke_t){KEY_WAIT_MOD, (uint8_t)part};
            units -= part;
        } while (units > 0);
        return n;
    }

    for (size_t i = 0; i < sizeof k_media / sizeof k_media[0]; i++) {
        if (strcasecmp(s, k_media[i].name) == 0) {
            if (room < 1) goto full;
            out[0] = (keystroke_t){KEY_MEDIA_MOD, k_media[i].usage};
            return 1;
        }
    }

    // Modifier+Modifier+Key; a lone "+" is the plus key ({Ctrl++}).
    uint8_t mod = 0;
    char *part = s;
    while (true) {
        char *plus = part[0] != 0 && part[1] != 0 ? strchr(part + 1, '+') : NULL;
        if (plus == NULL) break;
        *plus = 0;
        char *name = trim(part);
        bool found = false;
        for (size_t i = 0; i < sizeof k_mods / sizeof k_mods[0]; i++) {
            if (strcasecmp(name, k_mods[i].name) == 0) {
                mod |= k_mods[i].bit;
                found = true;
            }
        }
        if (!found) {
            *error = "Unknown modifier";
            return -1;
        }
        part = plus + 1;
    }
    char *key = trim(part);
    if (room < 1) goto full;
    for (size_t i = 0; i < sizeof k_keys / sizeof k_keys[0]; i++) {
        if (strcasecmp(key, k_keys[i].name) == 0) {
            out[0] = (keystroke_t){mod, k_keys[i].usage};
            return 1;
        }
    }
    if ((key[0] == 'F' || key[0] == 'f') && isdigit((unsigned char)key[1])) {
        const int f = atoi(key + 1);
        if (f >= 1 && f <= 24 && strspn(key + 1, "0123456789") == strlen(key + 1)) {
            out[0] = (keystroke_t){mod, (uint8_t)(f <= 12 ? 0x3A + f - 1 : 0x68 + f - 13)};
            return 1;
        }
    }
    // A single character: the key that types it on this layout ({Ctrl+C}
    // presses the key marked C, wherever the layout puts it).
    const char *p = key;
    uint32_t ch = keymap_next_utf8(&p);
    if (ch != 0 && *p == 0) {
        if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';  // {Ctrl+C} = Ctrl + the c key, no Shift
        keystroke_t ks[2];
        const int n = keymap_char(map, ch, ks);
        if (n == 0) return -2;
        if (n > (int)room) goto full;
        ks[0].mod |= mod;
        for (int i = 0; i < n; i++) out[i] = ks[i];
        return n;
    }
    *error = "Unknown key";
    return -1;
full:
    *error = "Macro too long";
    return -1;
}

int macro_compile(const char *source, keymap_t map, keystroke_t *out, size_t max, const char **error)
{
    static const char *unused;
    if (error == NULL) error = &unused;
    *error = NULL;
    size_t n = 0;
    const char *s = source;
    while (*s) {
        if (*s == ' ' || *s == '\t') {
            s++;
        } else if (*s == '"') {
            s++;
            while (*s && *s != '"') {
                uint32_t ch;
                if (*s == '\\' && (s[1] == '"' || s[1] == '\\')) {
                    ch = (uint8_t)s[1];
                    s += 2;
                } else {
                    ch = keymap_next_utf8(&s);
                }
                keystroke_t ks[2];
                const int k = keymap_char(map, ch, ks);
                if (k == 0) {
                    *error = "This layout can't type a character";
                    return -2;
                }
                if (n + (size_t)k > max) {
                    *error = "Macro too long";
                    return -1;
                }
                for (int i = 0; i < k; i++) out[n++] = ks[i];
            }
            if (*s != '"') {
                *error = "Missing closing quote";
                return -1;
            }
            s++;
        } else if (*s == '{') {
            const char *end = strchr(s + 1, '}');
            // {Ctrl+}} : a closing brace as the key
            if (end != NULL && end[1] == '}' && end > s + 1 && end[-1] == '+') end++;
            if (end == NULL) {
                *error = "Missing }";
                return -1;
            }
            const int k = compile_group(s + 1, (size_t)(end - s - 1), map, out + n, max - n, error);
            if (k == -2) {
                *error = "This layout can't type a character";
                return -2;
            }
            if (k < 0) return -1;
            n += (size_t)k;
            s = end + 1;
        } else {
            *error = "Text must be in \"quotes\", keys in {braces}";
            return -1;
        }
    }
    if (n == 0) {
        *error = "Nothing to type";
        return -1;
    }
    return (int)n;
}

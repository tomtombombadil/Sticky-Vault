// Sticky Vault - the New Password page: a random password from the ESP32's
// hardware random number generator, shown big and typed on the paired
// computer. Nothing is saved; the password is wiped when the page goes and
// by the board wipe hook.
#include <stdio.h>
#include <string.h>

#include "app_bluetooth.h"
#include "bsp_sticky.h"
#include "esp_random.h"
#include "kdbx.h"
#include "nvs.h"

// No look-alikes (0 O o 1 l I |) so it can be read off the screen; symbols
// that every supported keyboard layout types.
static const char k_lower[] = "abcdefghijkmnpqrstuvwxyz";
static const char k_upper[] = "ABCDEFGHJKLMNPQRSTUVWXYZ";
static const char k_digit[] = "23456789";
static const char k_symbol[] = "!#$%&*+-=?@_";
// As on the length menu. Some sites cut off or refuse long ones, so the
// short ones stay (Tom, 2026-12-31: 32 at most was not enough).
#define LENGTHS 12
static const uint16_t k_lengths[LENGTHS] = {16, 20, 24, 32, 40, 48, 64, 80, 96, 128, 192, 256};
#define NVS_NS "generator"

static char s_password[256 + 1];
static size_t s_length_index = 1;  // 20; the last choice is kept in NVS
static ui_button_cb_t s_back;
static bool s_hooked;

static uint32_t uniform(uint32_t n)
{
    // Rejection sampling: no bias towards the first characters.
    const uint32_t limit = UINT32_MAX - UINT32_MAX % n;
    uint32_t r;
    do {
        r = esp_random();
    } while (r >= limit);
    return r % n;
}

static void generate(void)
{
    const int len = k_lengths[s_length_index];
    char all[sizeof k_lower + sizeof k_upper + sizeof k_digit + sizeof k_symbol];
    snprintf(all, sizeof all, "%s%s%s%s", k_lower, k_upper, k_digit, k_symbol);
    const size_t n_all = strlen(all);
    // Retry until it has at least one of each kind (keeps it uniform among
    // the passwords that qualify).
    while (true) {
        bool lower = false, upper = false, digit = false, symbol = false;
        for (int i = 0; i < len; i++) {
            const char c = all[uniform((uint32_t)n_all)];
            s_password[i] = c;
            lower |= strchr(k_lower, c) != NULL;
            upper |= strchr(k_upper, c) != NULL;
            digit |= strchr(k_digit, c) != NULL;
            symbol |= strchr(k_symbol, c) != NULL;
        }
        s_password[len] = 0;
        if (lower && upper && digit && symbol) break;
    }
}

static void wipe_password(void)
{
    kdbx_wipe(s_password, sizeof s_password);
}

static void length_label(char *out, size_t size)
{
    snprintf(out, size, "Length %u", (unsigned)k_lengths[s_length_index]);
}

static void regenerate(void)
{
    char label[16];
    generate();
    length_label(label, sizeof label);
    ui_generator_screen_update(s_password, label);
}

static void show_page(void);

static void load_length(void)
{
    nvs_handle_t nvs;
    uint16_t length = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &nvs) != ESP_OK) return;
    if (nvs_get_u16(nvs, "length", &length) == ESP_OK) {
        for (size_t i = 0; i < LENGTHS; i++) {
            if (k_lengths[i] == length) s_length_index = i;
        }
    }
    nvs_close(nvs);
}

static void pick_length(size_t index)
{
    if (index >= LENGTHS) return;
    s_length_index = index;
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READWRITE, &nvs) == ESP_OK) {
        if (nvs_set_u16(nvs, "length", k_lengths[index]) == ESP_OK) nvs_commit(nvs);
        nvs_close(nvs);
    }
    generate();
    show_page();
}

static void choose_length(void)
{
    static char text[LENGTHS][6];
    static const char *labels[LENGTHS];
    for (size_t i = 0; i < LENGTHS; i++) {
        snprintf(text[i], sizeof text[i], "%u", (unsigned)k_lengths[i]);
        labels[i] = text[i];
    }
    ui_choice_screen_show("Password Length", labels, LENGTHS, s_length_index, pick_length, show_page);
}

static void type_it(void)
{
    ui_generator_screen_set_note(app_type_password(s_password));
}

static void back(void)
{
    wipe_password();
    if (s_back) s_back();
}

static void show_page(void)
{
    static const ui_generator_actions_t actions = {
        .regenerate = regenerate,
        .choose_length = choose_length,
        .type = type_it,
        .on_back = back,
    };
    char label[16];
    length_label(label, sizeof label);
    app_typing_page(show_page);
    ui_generator_screen_show(s_password, label, &actions);
}

void app_generator_show(ui_button_cb_t on_back)
{
    if (!s_hooked) {
        bsp_register_wipe_hook(wipe_password);
        load_length();
        s_hooked = true;
    }
    s_back = on_back;
    generate();
    show_page();
}

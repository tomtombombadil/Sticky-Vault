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

// No look-alikes (0 O o 1 l I |) so it can be read off the screen; symbols
// that every supported keyboard layout types.
static const char k_lower[] = "abcdefghijkmnpqrstuvwxyz";
static const char k_upper[] = "ABCDEFGHJKLMNPQRSTUVWXYZ";
static const char k_digit[] = "23456789";
static const char k_symbol[] = "!#$%&*+-=?@_";
static const int k_lengths[] = {16, 20, 24, 32};

static char s_password[40];
static int s_length_index = 1;  // 20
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
    snprintf(out, size, "Length %d", k_lengths[s_length_index]);
}

static void regenerate(void)
{
    char label[16];
    generate();
    length_label(label, sizeof label);
    ui_generator_screen_update(s_password, label);
}

static void next_length(void)
{
    s_length_index = (s_length_index + 1) % (int)(sizeof k_lengths / sizeof k_lengths[0]);
    regenerate();
}

static void type_it(void)
{
    ui_generator_screen_set_note(app_type(s_password, NULL, NULL, NULL));
}

static void back(void)
{
    wipe_password();
    if (s_back) s_back();
}

void app_generator_show(ui_button_cb_t on_back)
{
    if (!s_hooked) {
        bsp_register_wipe_hook(wipe_password);
        s_hooked = true;
    }
    s_back = on_back;
    static const ui_generator_actions_t actions = {
        .regenerate = regenerate,
        .next_length = next_length,
        .type = type_it,
        .on_back = back,
    };
    char label[16];
    generate();
    length_label(label, sizeof label);
    ui_generator_screen_show(s_password, label, &actions);
}

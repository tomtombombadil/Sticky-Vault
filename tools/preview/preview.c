// Sticky Vault - PC preview of the screens.
// Renders each screen with LVGL at the Sticky's size, applies the same
// black / white / dot-pattern rules as ui_display.cpp, and writes PGM files.
// Build: tools/preview/build.sh <lvgl dir> <out dir>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lvgl.h"
#include "ui_display.h"
#include "ui_screens.h"
#include "ui_theme.h"

// Landscape 800 x 480 (how the Sticky is used, Tom 2026-12-16); "portrait"
// as the second argument renders 480 x 800.
static int W = 800, H = 480;

static uint8_t s_buf[800 * 480];
static uint32_t s_tick;

void ui_display_request_full_refresh(void) {}
bool ui_display_held(void) { return false; }
void ui_display_hold_above(int below_y) { (void)below_y; }
void ui_display_quick_page(void) {}
void ui_display_suspend_touch(void) {}
void ui_lock(void) {}
esp_err_t ui_display_show_final(void (*build)(void)) { build(); return ESP_OK; }
void ui_lock_screen_preview(void);
void ui_restart_screen_preview(void);
void ui_unlock(void) {}

static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *p)
{
    (void)a;
    (void)p;
    lv_display_flush_ready(d);
}

static uint32_t tick(void) { return s_tick; }

static const uint8_t k_bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

static uint8_t px(int x, int y)
{
    x = x < 0 ? 0 : (x >= W ? W - 1 : x);
    y = y < 0 ? 0 : (y >= H ? H - 1 : y);
    return s_buf[y * W + x];
}

// Same rule as ui_display.cpp white_at().
static int white_at(int x, int y)
{
    uint8_t v = px(x, y);
    if ((v == UI_DARK_GREY || v == UI_LIGHT_GREY) && px(x - 1, y) == v && px(x + 1, y) == v &&
        px(x, y - 1) == v && px(x, y + 1) == v) {
        return k_bayer[y & 3][x & 3] < (v == UI_LIGHT_GREY ? 11 : 5);
    }
    return v >= 0x80;
}

static void shot(const char *dir, const char *name)
{
    for (int i = 0; i < 5; i++) {
        s_tick += 100;
        lv_timer_handler();
    }
    lv_refr_now(NULL);
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.pgm", dir, name);
    FILE *f = fopen(path, "wb");
    fprintf(f, "P5\n%d %d\n255\n", W, H);
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            fputc(white_at(x, y) ? 255 : 0, f);
        }
    }
    fclose(f);
    printf("wrote %s\n", path);
}

static void on_pin(const char *pin, size_t len) { (void)pin; (void)len; }
static void on_button(void) {}
static void on_home(void) { (void)0; }
static void on_text(const char *t) { (void)t; }
static void on_select(size_t i) { (void)i; }

static void list_item(size_t index, const char **title, const char **detail, bool *favorite)
{
    *favorite = index < 2;
    static const char *const names[] = {"Amazon", "Bank & <Co>", "Discord", "GitHub", "Gmail",
                                        "Library card", "Netflix", "School portal", "Steam", "Wi-Fi at home",
                                        "Work VPN", "Zoom", "A very long entry title that will not fit", "Router"};
    static const char *const users[] = {"tom@example.com", "tom", "tomt#1234", "tomt", "tom.example", "",
                                        "tom@example.com", "tbombadil", "tomt", "", "tbombadil", "tom@example.com",
                                        "someone", "admin"};
    *title = names[index % 14];
    *detail = users[index % 14];
}

// The child button whose label reads `text`.
static lv_obj_t *find_button(lv_obj_t *scr, const char *text)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(scr); i++) {
        lv_obj_t *c = lv_obj_get_child(scr, (int32_t)i);
        lv_obj_t *label = lv_obj_get_child_count(c) > 0 ? lv_obj_get_child(c, 0) : NULL;
        if (label != NULL && lv_obj_check_type(label, &lv_label_class) && strcmp(lv_label_get_text(label), text) == 0) {
            return c;
        }
    }
    return NULL;
}

static int s_bt_case;

static void bt_view(ui_bluetooth_view_t *v)
{
    static const char *const names[8] = {"Work PC", "Pixel", "Tablet", "Device 4 (...09:7E)", "Living Room PC",
                                         "Laptop", "WWWWWWWWWWWWWWWWWWWW", "Mom's iPad"};
    v->key[0] = "Pair New\nDevice";
    v->key[1] = "Keyboard\nUS";
    v->key[2] = "Typing\nSettings";
    v->chosen = -1;
    if (s_bt_case == 0) {
        v->status = "Tap Pair New Device to use the Sticky as a keyboard for a computer, phone or tablet.";
        return;
    }
    v->host_count = s_bt_case == 1 ? 3 : 8;
    for (size_t i = 0; i < v->host_count; i++) v->host[i] = names[i];
    v->chosen = s_bt_case == 1 ? 0 : 6;
    v->chosen_state = s_bt_case == 1 ? "Connected" : "Not connected";
    v->status = s_bt_case == 1 ? "Typing goes to Work PC. Tap another device to switch."
                               : "Waiting for WWWWWWWWWWWWWWWWWWWW. It connects by itself when it is near and its "
                                 "Bluetooth is on.";
}

static const char *target_name(void) { return s_bt_case == 0 ? "Work PC" : "WWWWWWWWWWWWWWWWWWWW"; }

static void on_code(uint32_t code) { (void)code; }

static bool fake_clock(int64_t *now)
{
    *now = 1765900000;  // fixed time, so renders don't change
    return true;
}

static bool no_clock(int64_t *now)
{
    *now = 0;
    return false;
}

static void tap_label(const char *text)
{
    lv_obj_t *scr = lv_screen_active();
    for (uint32_t i = 0; i < lv_obj_get_child_count(scr); i++) {
        lv_obj_t *c = lv_obj_get_child(scr, (int32_t)i);
        if (!lv_obj_check_type(c, &lv_button_class) || lv_obj_get_child_count(c) == 0) continue;
        if (strcmp(lv_label_get_text(lv_obj_get_child(c, 0)), text) != 0) continue;
        lv_obj_send_event(c, LV_EVENT_CLICKED, NULL);
        return;
    }
    printf("NO KEY %s\n", text);
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    if (argc > 2 && strcmp(argv[2], "portrait") == 0) {
        W = 480;
        H = 800;
    }
    lv_init();
    lv_tick_set_cb(tick);
    lv_display_t *d = lv_display_create(W, H);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_L8);
    lv_display_set_buffers(d, s_buf, NULL, sizeof(s_buf), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(d, flush_cb);
    lv_display_set_theme(d, lv_theme_mono_init(d, false, &lv_font_montserrat_20));

    ui_screens_init();
    ui_set_home(on_home);
    ui_pin_screen_show("Enter your PIN", on_pin);
    shot(dir, "pin_empty");

    // Type 3 digits by "pressing" keys through the button matrix.
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *pad = lv_obj_get_child(scr, lv_obj_get_child_count(scr) - 1);
    for (uint32_t id = 0; id < 3; id++) {
        lv_buttonmatrix_set_selected_button(pad, id);
        lv_obj_send_event(pad, LV_EVENT_VALUE_CHANGED, NULL);
    }
    shot(dir, "pin_three");
    lv_buttonmatrix_set_selected_button(pad, 11);  // OK with too few digits
    lv_obj_send_event(pad, LV_EVENT_VALUE_CHANGED, NULL);
    shot(dir, "pin_too_short");

    ui_message_screen_show("Sticky Vault",
                           "No KeePass file in the vault folder.\n\n"
                           "Copy your KeePassXC database into the card's \"vault\" folder.",
                           "Try Again", on_button);
    shot(dir, "message");

    ui_text_entry_show("Unlock Vault",
                       "Type your KeePass master password. You only need it once: then a PIN opens the vault.",
                       true, on_text, NULL);
    scr = lv_screen_active();
    lv_obj_t *kb = lv_obj_get_child(scr, lv_obj_get_child_count(scr) - 1);
    for (uint32_t id = 0; id < 5; id++) {
        lv_buttonmatrix_set_selected_button(kb, id);
        lv_obj_send_event(kb, LV_EVENT_VALUE_CHANGED, NULL);
    }
    shot(dir, "password");
    lv_buttonmatrix_set_selected_button(kb, 19);  // Shift: upper case
    lv_obj_send_event(kb, LV_EVENT_VALUE_CHANGED, NULL);
    shot(dir, "password_upper");
    lv_buttonmatrix_set_selected_button(kb, 28);  // 123: symbols page
    lv_obj_send_event(kb, LV_EVENT_VALUE_CHANGED, NULL);
    ui_text_entry_set_note("Wrong master password. Try again.");
    shot(dir, "password_symbols");
    // A long passphrase wraps over the box's lines; then Hide.
    for (uint32_t i = 0; i < lv_obj_get_child_count(scr); i++) {
        lv_obj_t *c = lv_obj_get_child(scr, i);
        if (lv_obj_check_type(c, &lv_textarea_class)) {
            lv_textarea_set_text(c, "correct-horse-battery-staple-orbit-violin-Maple7!-tundra-pickle-42");
        }
    }
    ui_text_entry_set_note("");
    shot(dir, "password_long");
    for (uint32_t i = 0; i < lv_obj_get_child_count(scr); i++) {
        lv_obj_t *c = lv_obj_get_child(scr, i);
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_CLICKABLE) && !lv_obj_check_type(c, &lv_textarea_class) &&
            !lv_obj_check_type(c, &lv_buttonmatrix_class) && lv_obj_get_child_count(c) == 1 &&
            strcmp(lv_label_get_text(lv_obj_get_child(c, 0)), "Hide") == 0) {
            lv_obj_send_event(c, LV_EVENT_CLICKED, NULL);
            break;
        }
    }
    shot(dir, "password_hidden");

    ui_busy_screen_show("Sticky Vault", "Opening the vault...");
    shot(dir, "busy");

    const ui_home_actions_t actions = {on_button, on_button, on_button, on_button, on_button, on_button, on_button, on_button};
    ui_home_screen_show("42 passwords  -  Battery 82%\nFull unlock (after a file change): 14 s", false, &actions);
    shot(dir, "home");
    ui_home_screen_show("42 passwords  -  Battery 82%", true, &actions);
    shot(dir, "home_dev_mode");

    static const uint8_t key[] = "12345678901234567890";
    const ui_totp_entry_t entries[2] = {
        {"Demo (JBSWY3DPEHPK3PXP)", {key, 20, TOTP_SHA1, 6, 30}},
        {"Example 8 digits", {key, 20, TOTP_SHA256, 8, 30}},
    };
    const ui_totp_actions_t totp = {fake_clock, on_select, on_select, on_button, on_button};
    const ui_totp_actions_t totp_no_clock = {no_clock, on_select, on_select, on_button, on_button};
    ui_set_target_key(target_name, on_button);
    ui_totp_screen_show(entries, 2, 0, &totp_no_clock);
    shot(dir, "codes_no_clock");
#define T(n, w, f) {n, {key, 20, TOTP_SHA1, 6, 30}, w, f, 0}
    const ui_totp_entry_t many[14] = {
        T("GitHub", NULL, true), T("Google", "tom@example.com", true), T("Google", "work", true), T("Microsoft", NULL, true),
        T("Amazon", NULL, false), {"Bank of Example", {key, 20, TOTP_SHA1, 8, 60}}, T("Discord", NULL, false),
        T("Dropbox", NULL, false), T("eBay", NULL, false), T("Facebook", NULL, false), T("Fidelity Investments", NULL, false),
        T("LinkedIn", NULL, false), T("PayPal", NULL, false), T("1Shop", NULL, false)};
    ui_totp_screen_show(many, 14, 0, &totp);
    ui_totp_screen_set_note("Typed");
    shot(dir, "codes");
    tap_label("Options");
    shot(dir, "codes_options");
    tap_label("A-Z");
    shot(dir, "codes_letters");
    tap_label("P");
    ui_totp_screen_set_note("Waiting for Tom's work PC");
    shot(dir, "codes_last");
    ui_totp_screen_show(many, 0, 0, &totp);
    shot(dir, "codes_none");

    ui_passwords_screen_show(&(ui_passwords_t){14, list_item, on_select, on_select, on_button}, 0);
    shot(dir, "passwords");
    ui_passwords_screen_show(&(ui_passwords_t){14, list_item, on_select, on_select, on_button}, 12);
    shot(dir, "passwords_last");
    tap_label("Favorite");
    shot(dir, "passwords_pick");
    tap_label("A-Z");
    shot(dir, "passwords_letters");
    ui_passwords_screen_show(&(ui_passwords_t){0, list_item, on_select, on_select, on_button}, 0);
    shot(dir, "passwords_empty");

    const ui_entry_view_t view = {"Bank & <Co>", "tom", "p@ss word!", "https://bank.example/login", "Finance"};
    ui_set_target_key(target_name, on_button);
    const ui_entry_actions_t entry_actions = {on_button, on_button, on_button, on_button, on_button};
    ui_entry_screen_show(&view, &entry_actions);
    shot(dir, "entry");
    lv_obj_send_event(find_button(lv_screen_active(), "Show\nPassword"), LV_EVENT_CLICKED, NULL);
    ui_entry_screen_set_note("No computer connected");
    shot(dir, "entry_shown");
    ui_qr_screen_show("Bank & <Co>", "The password, for a phone's camera to read.", "p@ss word!", on_button);
    shot(dir, "qr_password");
    ui_qr_screen_show("Home Wi-Fi", "Point a phone's camera at it to join the Wi-Fi \"Bombadil House\".",
                      "WIFI:T:WPA;S:Bombadil House;P:correct horse battery staple 9!;;", on_button);
    shot(dir, "qr_wifi");

    static const ui_bluetooth_actions_t bt = {
        .title = "Connections", .view = bt_view, .key = {on_button, on_button, on_button},
        .choose = on_select, .edit = on_select, .on_back = on_home};
    for (s_bt_case = 0; s_bt_case < 3; s_bt_case++) {
        ui_bluetooth_screen_show(&bt);
        shot(dir, s_bt_case == 0 ? "connections_new" : s_bt_case == 1 ? "connections" : "connections_full");
    }

    // The pairing pages, each step its own page.
    ui_pair_wait_show("Pair New Device", "Ready to pair",
                      "On the computer, phone or tablet, open Bluetooth settings, add a new device and choose "
                      "Sticky Vault. It then shows a code to type here.\n\nPairing mode ends in 120 seconds.",
                      "Cancel", on_button, NULL, NULL, NULL);
    shot(dir, "pair_ready");
    ui_pair_pin_show("Pair New Device", "Type the code the other device shows", on_code, on_button, NULL);
    shot(dir, "pair_code_empty");
    scr = lv_screen_active();
    pad = lv_obj_get_child(scr, lv_obj_get_child_count(scr) - 1);
    for (uint32_t id = 0; id < 6; id++) {
        lv_buttonmatrix_set_selected_button(pad, id);
        lv_obj_send_event(pad, LV_EVENT_VALUE_CHANGED, NULL);
    }
    shot(dir, "pair_code");
    ui_pair_wait_show("Pair New Device", "Pairing...", "", "Cancel", on_button, NULL, NULL, NULL);
    shot(dir, "pair_finishing");
    ui_pair_wait_show("Pair New Device", "Paired", "", "Done", on_button, NULL, NULL, NULL);
    shot(dir, "pair_done");
    ui_pair_wait_show("Pair New Device", "Not paired",
                      "That was not the code on the computer, so nothing was paired. Each try gets a new code.",
                      "Done", on_button, "Try Again", on_button, NULL);
    shot(dir, "pair_failed");

    static const char *const macros[] = {"Sign Off", "Out of Office", "Home Address", "Meeting Link",
                                         "Dated Notes", "Command Prompt", "Wi-Fi Details", "Network Check",
                                         "Bluetooth Settings", "Open a Website", "Screen to Paint",
                                         "Mute and Lock", "A Long Label for a Key!"};
    ui_macro_screen_show(macros, 12, on_select, on_button, "Default macros");
    shot(dir, "macros");
    ui_macro_screen_show(macros, 13, on_select, on_button, "Line 7: Unknown key");
    shot(dir, "macros_paged");

    static const ui_generator_actions_t gen = {on_button, on_button, on_button, on_button};
    ui_generator_screen_show("k7#VqP2x!mR9-hZt4@Wc", "Length 20", &gen);
    ui_generator_screen_set_note("Typed");
    shot(dir, "generator");
    ui_generator_screen_update("Xp7!aK2m#Rt9=Hq4_Zc8@Wv3$Nj6&Bd5", "Length 32");
    shot(dir, "generator_32");
    static char long_pw[257];
    for (int i = 0; i < 256; i++) long_pw[i] = "W@k7#Vq2x!mR9-hZt4Wc&%"[i % 22];
    ui_generator_screen_update(long_pw, "Length 256");
    shot(dir, "generator_256");
    static const char *const lengths[] = {"16", "20", "24", "32", "40", "48", "64", "80", "96", "128", "192", "256"};
    ui_choice_screen_show("Password Length", lengths, 12, 1, on_select, on_button);
    shot(dir, "generator_lengths");
    static const char *const speeds[] = {"Slow: 8 characters a second", "Normal: 33 a second", "Fast: 65 a second",
                                         "Fastest: 130 a second"};
    ui_text_entry_show("Rename", "The name the Sticky shows. It stays encrypted, and your KeePass file keeps its own name.",
                       false, on_text, on_button);
    ui_text_entry_set_text("GitHub: tomtombombadil");
    shot(dir, "rename");
    tap_label(LV_SYMBOL_CLOSE);
    shot(dir, "rename_empty");
    ui_choice_screen_show("Typing Speed", speeds, 4, 1, on_select, on_button);
    shot(dir, "typing_speed");
    static const char *const typing[] = {"Speed: Fastest", "After the user name: Nothing", "After the password: Enter",
                                         "After a 2FA code: Nothing"};
    static const char *const locks[] = {"Lock after no taps: 30 minutes", "Lock when phone: Leaves the floor", "Unlock with: PIN + phone"};
    ui_choice_screen_show("Lock Settings", locks, 3, SIZE_MAX, on_select, on_home);
    shot(dir, "lock_settings");
    ui_message_screen_show2("Phone Key", "The Sticky then opens only with your PIN and your phone nearby. Someone who steals "
                            "the Sticky can't open it, even if they find out the PIN.\n\nWithout the phone, your "
                            "master password opens it. Do you still know it?", "Add Phone", on_button, "Back", on_button);
    shot(dir, "phone_key");
    ui_message_screen_show2("Phone Key", "The vault is open. Keep your PIN and phone as they are?\n\n"
                            "If the phone is lost, or its app was installed again, tap New PIN. Then you can "
                            "add a phone again.", "Keep", on_button, "New PIN", on_button);
    shot(dir, "phone_keep");
    ui_busy_screen_show("Sticky Vault", "Done: the Sticky now opens with your PIN and your phone.\n\nWiping the old key and restarting...");
    shot(dir, "phone_done");
    ui_choice_screen_show("Typing Settings", typing, 4, SIZE_MAX, on_select, on_button);
    shot(dir, "typing_settings");

    ui_lock_screen_preview();
    shot(dir, "lock");
    ui_set_dev_mode(true);
    ui_lock_screen_preview();
    shot(dir, "lock_dev_mode");
    ui_set_dev_mode(false);
    ui_set_owner("Tom Bombadil", "555-0100 or tom.bombadil@example.com");
    ui_lock_screen_preview();
    shot(dir, "lock_owner");
    ui_unlock_screen_show(on_pin, on_button);
    shot(dir, "unlock_owner");
    ui_pin_screen_set_note("Wrong PIN. 4 tries left.");
    shot(dir, "unlock_wrong");
    ui_set_owner("", "");
    ui_unlock_screen_show(on_pin, on_button);
    shot(dir, "unlock_plain");
    ui_set_owner("", "555-0100");
    ui_lock_screen_preview();
    shot(dir, "lock_contact_only");
    ui_set_owner("", "");
    ui_restart_screen_preview();
    shot(dir, "restart");
    return 0;
}

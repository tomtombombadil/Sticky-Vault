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
static void on_text(const char *t) { (void)t; }
static void on_select(size_t i) { (void)i; }

static void list_item(size_t index, const char **title, const char **detail)
{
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
    v->key[0] = "Pair New\nDevice";
    v->key[1] = "Keyboard\nUS";
    v->key[2] = "Typing\nNormal";
    v->key[3] = "Nearby\nDevices";
    v->list_heading = "No saved computers";
    switch (s_bt_case) {
    case 0:
        v->status = "Tap Pair New Device to use the Sticky as a keyboard: it types passwords and 2FA codes for you.";
        break;
    case 1:
        v->status = "Connected to Work PC. Ready to type.";
        v->list_heading = "Saved computers: tap one to name it";
        v->host_count = 2;
        v->host[0] = "Work PC";
        v->host[1] = "Device 2\n(...09:7E)";
        v->host_connected[0] = true;
        v->key[1] = "Keyboard\nGerman";
        v->key[2] = "Typing\nSlow";
        break;
    // The Nearby Devices page.
    case 2:
        v->status = "Add your phone or a tag, then the PIN can unlock the Sticky only while it is nearby. "
                    "Connect Phone notices quickest when you leave.";
        v->list_heading = "No trusted devices yet";
        v->key[0] = "Connect\nPhone";
        v->key[1] = "Listen For\nPhone";
        v->key[2] = "Add From\nScan";
        v->key[3] = "PIN Unlock\nAnywhere";
        break;
    default:
        v->status = "The PIN works only while a trusted device is nearby, and the Sticky locks itself "
                    "15 seconds after they are all gone. The master password always works.";
        v->list_heading = "Trusted devices: tap one to name it";
        v->host_count = 3;
        v->host[0] = "My Phone\nConnected";
        v->host_connected[0] = true;
        v->host[1] = "Key Tag\nNear now";
        v->host_connected[1] = true;
        v->host[2] = "My Watch\nHeard 12 min ago";
        v->key[0] = "Connect\nPhone";
        v->key[1] = "Listen For\nPhone";
        v->key[2] = "Add From\nScan";
        v->key[3] = "Near Device\n+ Auto Lock";
        break;
    }
}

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

    const ui_home_actions_t actions = {on_button, on_button, on_button, on_button, on_button, on_button};
    ui_home_screen_show("42 passwords  -  Battery 82%\nFull unlock (after a file change): 14 s", &actions);
    shot(dir, "home");

    static const uint8_t key[] = "12345678901234567890";
    const ui_totp_entry_t entries[2] = {
        {"Demo (JBSWY3DPEHPK3PXP)", {key, 20, TOTP_SHA1, 6, 30}},
        {"Example 8 digits", {key, 20, TOTP_SHA256, 8, 30}},
    };
    ui_totp_screen_show(entries, 2, fake_clock, on_select, on_button);
    ui_totp_screen_set_note("Typed");
    shot(dir, "codes");
    ui_totp_screen_show(entries, 1, no_clock, on_select, on_button);
    shot(dir, "codes_no_clock");

    const ui_totp_entry_t many[5] = {
        {"GitHub", {key, 20, TOTP_SHA1, 6, 30}},
        {"Google (tom.example@gmail.com) with a long name", {key, 20, TOTP_SHA1, 6, 30}},
        {"Microsoft", {key, 20, TOTP_SHA1, 6, 30}},
        {"Bank", {key, 20, TOTP_SHA1, 8, 60}},
        {"Discord", {key, 20, TOTP_SHA1, 6, 30}},
    };
    ui_totp_screen_show(many, 5, fake_clock, on_select, on_button);
    shot(dir, "codes_paged");
    ui_totp_screen_show(many, 0, fake_clock, on_select, on_button);
    shot(dir, "codes_none");

    ui_list_screen_show("Passwords", 14, 0, list_item, on_select, on_button, "");
    shot(dir, "passwords");
    ui_list_screen_show("Passwords", 14, 12, list_item, on_select, on_button, "");
    shot(dir, "passwords_last");
    ui_list_screen_show("Passwords", 0, 0, list_item, on_select, on_button,
                        "The vault has no entries yet. Add some in KeePassXC and copy the file to the card again.");
    shot(dir, "passwords_empty");

    const ui_entry_view_t view = {"Bank & <Co>", "tom", "p@ss word!", "https://bank.example/login", "Finance"};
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
        .title = "Bluetooth", .view = bt_view, .key = {on_button, on_button, on_button, on_button},
        .forget = on_select, .rename = on_select, .back_label = "Home", .on_back = on_button};
    static const ui_bluetooth_actions_t near = {
        .title = "Nearby Devices", .view = bt_view, .key = {on_button, on_button, on_button, NULL},
        .forget = on_select, .rename = on_select, .back_label = "Back", .on_back = on_button};
    for (s_bt_case = 0; s_bt_case < 4; s_bt_case++) {
        static const char *names[] = {"bluetooth_new", "bluetooth_hosts", "nearby_new", "nearby_devices"};
        ui_bluetooth_screen_show(s_bt_case < 2 ? &bt : &near);
        shot(dir, names[s_bt_case]);
    }

    // The pairing pages (v0.19.0), each step its own page.
    ui_pair_wait_show("Pair New Device", "Ready to pair",
                      "On your computer, open Bluetooth settings, choose Add device, then Bluetooth, and click "
                      "Sticky Vault.\n\nPairing mode ends in 120 seconds.", "Cancel", on_button, NULL, NULL, NULL);
    shot(dir, "pair_ready");
    ui_pair_wait_show("Pair New Device", "482 913",
                      "Does your computer show this same code?\n\nIf it does, tap Yes, Pair here and click Connect "
                      "(or Pair) on the computer.", "Yes, Pair", on_button, "No", on_button, NULL);
    shot(dir, "pair_code");
    ui_pair_wait_show("Pair New Device", "Pairing...",
                      "Finishing. If the computer still shows the code, click Connect (or Pair) on it.", "Cancel",
                      on_button, NULL, NULL, NULL);
    shot(dir, "pair_finishing");
    ui_pair_wait_show("Pair New Device", "Paired",
                      "The Sticky is now a keyboard for this computer, and connects to it by itself from now on. "
                      "Open a password and tap Login to type it.", "Done", on_button, NULL, NULL, NULL);
    shot(dir, "pair_done");
    ui_pair_wait_show("Pair New Device", "Not paired",
                      "The code was not confirmed on both the computer and the Sticky within 30 seconds.", "Done",
                      on_button, "Try Again", on_button, NULL);
    shot(dir, "pair_failed");

    ui_message_screen_show2("Device Needed",
                            "The PIN unlocks the Sticky only while one of your trusted devices is nearby, "
                            "and none is heard.\n\nBring your phone close, check its Bluetooth is on, wait "
                            "a moment, then try again.",
                            "Try Again", on_button, "Master Password", on_button);
    shot(dir, "device_needed");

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

    ui_lock_screen_preview();
    shot(dir, "lock");
    ui_set_owner("Tom Bombadil", "555-0100 or tom.bombadil@example.com");
    ui_lock_screen_preview();
    shot(dir, "lock_owner");
    ui_set_owner("", "555-0100");
    ui_lock_screen_preview();
    shot(dir, "lock_contact_only");
    ui_set_owner("", "");
    ui_restart_screen_preview();
    shot(dir, "restart");
    return 0;
}

// Sticky Vault - screens: title bar, PIN keypad, message page, home page,
// 2FA codes, lock screen.
// Black and white; dark grey only as a divider band (Tom's rule: grey is an
// accent, never text or lines).
#include "ui_screens.h"

#include <stdio.h>
#include <string.h>

#include "bsp_sticky.h"
#include "lvgl.h"
#include "ui_display.h"
#include "ui_internal.h"
#include "ui_theme.h"

#define PIN_MIN 4
#define PIN_MAX 8

static char s_pin[PIN_MAX + 1];
static size_t s_pin_len;
static ui_pin_submit_cb_t s_on_submit;
static lv_obj_t *s_dots[PIN_MAX];
static lv_obj_t *s_note;
static lv_obj_t *s_pad;  // the PIN page's keypad
static ui_button_cb_t s_on_first_digit;  // the unlock page's
static ui_button_cb_t s_on_button;

#define KEY_CLICK_HZ 3000
#define KEY_CLICK_MS 6

void ui_secure_zero(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n--) {
        *v++ = 0;
    }
}

void ui_pin_wipe(void)
{
    ui_secure_zero(s_pin, sizeof(s_pin));
    s_pin_len = 0;
}

static esp_err_t show_lock_screen(void);

void ui_screens_init(void)
{
    bsp_register_wipe_hook(ui_pin_wipe);
    // Not a secret, but it must stop before sleep cuts the touch power.
    bsp_register_sleep_hook(ui_display_suspend_touch);
    bsp_set_sleep_screen(show_lock_screen);
}

// A new screen: white, no scrolling, with a black title bar of white text.
bool ui_landscape(void)
{
    return lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
}

lv_obj_t *ui_new_screen(const char *title, lv_coord_t *body_top)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_scrollbar_mode(scr, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_scroll_dir(scr, LV_DIR_NONE);
    lv_obj_set_style_bg_color(scr, ui_grey(UI_WHITE), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    const lv_coord_t bar_h = ui_landscape() ? 56 : 72;
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, LV_PCT(100), bar_h);
    lv_obj_set_style_bg_color(bar, ui_grey(UI_BLACK), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_t *label = lv_label_create(bar);
    lv_label_set_text(label, title);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(label, ui_grey(UI_WHITE), 0);
    lv_obj_center(label);
    *body_top = bar_h;
    return scr;
}

static const char *(*s_target_name)(void);
static ui_button_cb_t s_target_tap;

void ui_set_target_key(const char *(*name)(void), ui_button_cb_t on_tap)
{
    s_target_name = name;
    s_target_tap = on_tap;
}

lv_obj_t *ui_bar_note(lv_obj_t *scr)
{
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const bool wide = ui_landscape();
    if (wide && s_target_name != NULL) {
        // Where a tap types, to be seen before tapping.
        char text[48];
        snprintf(text, sizeof text, LV_SYMBOL_KEYBOARD "  %s", s_target_name());
        lv_obj_t *key = ui_tile(scr, text, &lv_font_montserrat_20, false, ui_call_user_cb, (void *)s_target_tap);
        lv_obj_set_size(key, 280, 44);
        lv_obj_set_pos(key, 8, 6);
        lv_obj_set_style_radius(key, 10, 0);
        lv_obj_set_style_pad_all(key, 0, 0);
        lv_obj_t *label = lv_obj_get_child(key, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_size(label, 256, 24);
        lv_obj_center(label);
    }
    lv_obj_t *note = lv_label_create(scr);
    lv_label_set_text(note, "");
    lv_obj_set_style_text_font(note, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(note, ui_grey(UI_WHITE), 0);
    lv_obj_set_style_text_align(note, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(note, LV_LABEL_LONG_MODE_DOTS);
    const lv_coord_t note_w = wide ? 270 : 150;
    lv_obj_set_width(note, note_w);
    lv_obj_set_pos(note, w - 16 - note_w, wide ? 16 : 24);
    return note;
}

lv_obj_t *ui_text(lv_obj_t *parent, const char *s, const lv_font_t *font)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, s);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, ui_grey(UI_BLACK), 0);
    return label;
}

static void ref_deleted(lv_event_t *e)
{
    lv_obj_t **ref = lv_event_get_user_data(e);
    if (*ref == lv_event_get_target_obj(e)) *ref = NULL;
}

void ui_ref(lv_obj_t **ref)
{
    if (*ref != NULL) lv_obj_add_event_cb(*ref, ref_deleted, LV_EVENT_DELETE, ref);
}

void ui_show(lv_obj_t *scr)
{
    lv_obj_t *old = lv_screen_active();
    lv_screen_load(scr);
    if (old != NULL && old != scr) {
        lv_obj_delete(old);
    }
    ui_display_hold_above(0);
    ui_display_request_full_refresh();  // a new page clears any ghosting
}

// Key grid look: outlined white keys with black text; pressed and "checked"
// keys inverted (black key, white text). Used by the PIN pad and keyboard.
void ui_style_keys(lv_obj_t *keys, const lv_font_t *font, lv_coord_t pad, lv_coord_t radius)
{
    lv_obj_set_style_bg_opa(keys, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(keys, 0, 0);
    lv_obj_set_style_pad_all(keys, pad, 0);
    lv_obj_set_style_pad_gap(keys, pad, 0);
    lv_obj_set_style_text_font(keys, font, LV_PART_ITEMS);
    lv_obj_set_style_text_color(keys, ui_grey(UI_BLACK), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(keys, ui_grey(UI_WHITE), LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(keys, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_border_width(keys, 3, LV_PART_ITEMS);
    lv_obj_set_style_border_color(keys, ui_grey(UI_BLACK), LV_PART_ITEMS);
    lv_obj_set_style_radius(keys, radius, LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(keys, 0, LV_PART_ITEMS);
    // Pressed and the OK key: inverted (black key, white symbol).
    lv_obj_set_style_bg_color(keys, ui_grey(UI_BLACK), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(keys, ui_grey(UI_WHITE), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(keys, ui_grey(UI_BLACK), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(keys, ui_grey(UI_WHITE), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_outline_width(keys, 0, LV_PART_ITEMS | LV_STATE_FOCUS_KEY);
}

// A tiny click per tap (called by the touch task for every tap, and by
// ui_page_step for the Up / Down buttons): the e-paper takes a moment, the
// ear doesn't.
void ui_key_click(void)
{
    bsp_buzzer_tone(KEY_CLICK_HZ, KEY_CLICK_MS);
}

// -------------------------------------------- padlock and owner details -----

static char s_owner_name[64];
static char s_owner_contact[64];

// A padlock: shackle (thick black arc) over a black body with a white keyhole.
// cx = its middle, body_y = the top of the body; at 100 % the body is 200 x 160.
static void draw_padlock(lv_obj_t *scr, lv_coord_t cx, lv_coord_t body_y, int percent)
{
#define PART(n) ((lv_coord_t)((n) * percent / 100))
    lv_obj_t *shackle = lv_arc_create(scr);
    lv_obj_remove_style(shackle, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(shackle, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(shackle, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(shackle, 0, 0);
    lv_obj_set_style_outline_width(shackle, 0, 0);
    lv_obj_set_style_pad_all(shackle, 0, 0);
    lv_obj_set_size(shackle, PART(150), PART(150));
    lv_obj_set_pos(shackle, cx - PART(75), body_y - PART(90));
    lv_arc_set_bg_angles(shackle, 180, 360);
    lv_arc_set_value(shackle, 0);
    lv_obj_set_style_arc_width(shackle, PART(26), LV_PART_MAIN);
    lv_obj_set_style_arc_color(shackle, ui_grey(UI_BLACK), LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(shackle, false, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(shackle, LV_OPA_TRANSP, LV_PART_INDICATOR);
    ui_box(scr, cx - PART(75), body_y - PART(15), PART(26), PART(30), UI_BLACK, 0);  // shackle legs
    ui_box(scr, cx - PART(75) + PART(150) - PART(26), body_y - PART(15), PART(26), PART(30), UI_BLACK, 0);
    ui_box(scr, cx - PART(100), body_y, PART(200), PART(160), UI_BLACK, PART(18));
    ui_box(scr, cx - PART(18), body_y + PART(44), PART(36), PART(36), UI_WHITE, LV_RADIUS_CIRCLE);
    ui_box(scr, cx - PART(8), body_y + PART(70), PART(16), PART(44), UI_WHITE, PART(4));
#undef PART
}

// Whose it is, under the PIN boxes: small, as the keypad takes the rest.
static void draw_owner_small(lv_obj_t *scr, lv_coord_t x, lv_coord_t w, lv_coord_t bottom)
{
    if (!s_owner_name[0] && !s_owner_contact[0]) return;
    char text[200];
    snprintf(text, sizeof text, "%s%s%s%s%s", s_owner_name[0] ? "Property of " : "", s_owner_name,
             s_owner_name[0] ? (s_owner_contact[0] ? ".\n" : ".") : "",
             s_owner_contact[0] ? "Please contact if found:\n" : "", s_owner_contact);
    lv_obj_t *t = ui_text(scr, text, &lv_font_montserrat_20);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(t, w);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_update_layout(t);
    const lv_coord_t y = bottom - lv_obj_get_height(t);
    lv_obj_set_pos(t, x, y);
    ui_box(scr, x, y - 12, w, 4, UI_BLACK, 0);
}

// ------------------------------------------------------------- PIN pad -----

static void update_dots(void)
{
    for (size_t i = 0; i < PIN_MAX; i++) {
        lv_obj_set_style_bg_opa(s_dots[i], i < s_pin_len ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    }
}

void ui_pin_screen_set_note(const char *note)
{
    if (s_note != NULL) {
        lv_label_set_text(s_note, note != NULL ? note : "");
    }
}

static void keypad_event(lv_event_t *e)
{
    lv_obj_t *pad = lv_event_get_target_obj(e);
    const uint32_t id = lv_buttonmatrix_get_selected_button(pad);
    if (id == LV_BUTTONMATRIX_BUTTON_NONE) {
        return;
    }
    const char *key = lv_buttonmatrix_get_button_text(pad, id);
    ui_pin_screen_set_note("");
    if (strcmp(key, LV_SYMBOL_BACKSPACE) == 0) {
        if (s_pin_len > 0) {
            s_pin[--s_pin_len] = 0;
        }
    } else if (strcmp(key, LV_SYMBOL_OK) == 0) {
        if (s_pin_len < PIN_MIN) {
            ui_pin_screen_set_note("Use at least 4 digits");
        } else if (s_on_submit != NULL) {
            s_on_submit(s_pin, s_pin_len);  // may change screens
            ui_pin_wipe();
            // Still the same page. The unlock page leaves its dots: redrawing them would
            // hold up the page that comes next.
            if (s_pad == pad && s_on_first_digit == NULL) {
                update_dots();
            }
            return;
        }
    } else if (key[0] >= '0' && key[0] <= '9' && s_pin_len < PIN_MAX) {
        s_pin[s_pin_len++] = key[0];
        if (s_pin_len == 1 && s_on_first_digit != NULL) s_on_first_digit();
    }
    update_dots();
}

static const char *const k_keypad_map[] = {
    "1", "2", "3", "\n",
    "4", "5", "6", "\n",
    "7", "8", "9", "\n",
    LV_SYMBOL_BACKSPACE, "0", LV_SYMBOL_OK, "",
};

lv_obj_t *ui_keypad(lv_obj_t *scr, lv_event_cb_t cb)
{
    lv_obj_t *keys = lv_buttonmatrix_create(scr);
    lv_buttonmatrix_set_map(keys, k_keypad_map);
    lv_buttonmatrix_set_button_ctrl(keys, 11, LV_BUTTONMATRIX_CTRL_CHECKED);  // OK key: black
    ui_style_keys(keys, &lv_font_montserrat_48, ui_landscape() ? 12 : 16, 14);
    lv_obj_add_event_cb(keys, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return keys;
}

// locked = the lock screen of a Sticky that is on: padlock and owner beside the
// keypad (Tom, 2027-01-01), ready for the PIN without waking it first.
static void show_pin_page(const char *prompt, ui_pin_submit_cb_t on_submit, bool locked)
{
    ui_pin_wipe();
    s_on_submit = on_submit;
    s_on_first_digit = NULL;
    lv_coord_t top;
    lv_obj_t *scr = ui_new_screen("Sticky Vault", &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t h = lv_display_get_vertical_resolution(NULL);
    const lv_coord_t pad = 16;

    // Landscape (Tom, 2026-12-16): the PIN on the left, the keypad on the
    // right. Portrait: the PIN on top, the keypad below.
    const bool wide = ui_landscape();
    const lv_coord_t keys_w = wide ? 430 : w;
    const lv_coord_t left_w = wide ? w - keys_w - 12 : w;  // 12 = the grey band

    lv_obj_t *label = ui_text(scr, prompt, &lv_font_montserrat_28);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(label, left_w - 2 * pad);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    locked = locked && wide;  // portrait has no room for it
    lv_obj_set_pos(label, pad, top + (locked ? 142 : wide ? 70 : 24));
    if (locked) {
        lv_obj_t *word = ui_text(scr, "Locked", &lv_font_montserrat_48);
        lv_obj_update_layout(word);
        const lv_coord_t lock_w = 90, all = lock_w + 20 + lv_obj_get_width(word), x = (left_w - all) / 2;
        draw_padlock(scr, x + lock_w / 2, top + 54, 45);
        lv_obj_set_pos(word, x + lock_w + 20, top + 46);
    }

    // PIN boxes: one outlined circle per digit slot, filled black when typed.
    const lv_coord_t box = wide ? 32 : 40, gap = wide ? 10 : 12;
    const lv_coord_t row_w = PIN_MAX * box + (PIN_MAX - 1) * gap;
    const lv_coord_t row_y = top + (locked ? 192 : wide ? 160 : 80);
    for (size_t i = 0; i < PIN_MAX; i++) {
        lv_obj_t *d = lv_obj_create(scr);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, box, box);
        lv_obj_set_pos(d, (left_w - row_w) / 2 + (lv_coord_t)i * (box + gap), row_y);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(d, 3, 0);
        lv_obj_set_style_border_color(d, ui_grey(UI_BLACK), 0);
        lv_obj_set_style_bg_color(d, ui_grey(UI_BLACK), 0);
        s_dots[i] = d;
    }

    s_note = ui_text(scr, "", &lv_font_montserrat_20);
    lv_label_set_long_mode(s_note, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_note, left_w - 2 * pad);
    lv_obj_set_style_text_align(s_note, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_note, pad, row_y + box + (locked ? 12 : 20));
    ui_ref(&s_note);
    if (locked) draw_owner_small(scr, pad, left_w - 2 * pad, h - 14);

    // Dark grey band: separates the entry area from the keypad (accent only).
    const lv_coord_t band_y = row_y + box + 56;
    if (wide) {
        ui_box(scr, left_w, top, 12, h - top, UI_DARK_GREY, 0);
    } else {
        ui_box(scr, 0, band_y, w, 12, UI_DARK_GREY, 0);
    }
    lv_obj_t *keys = ui_keypad(scr, keypad_event);  // last child (the preview finds it there)
    s_pad = keys;
    ui_ref(&s_pad);
    if (wide) {
        lv_obj_set_pos(keys, w - keys_w, top);
        lv_obj_set_size(keys, keys_w, h - top);
    } else {
        lv_obj_set_pos(keys, 0, band_y + 12);
        lv_obj_set_size(keys, w, h - band_y - 12);
    }

    update_dots();
    ui_show(scr);
}

void ui_pin_screen_show(const char *prompt, ui_pin_submit_cb_t on_submit) { show_pin_page(prompt, on_submit, false); }

void ui_unlock_screen_show(ui_pin_submit_cb_t on_submit, ui_button_cb_t on_start)
{
    show_pin_page("Enter your PIN", on_submit, true);
    s_on_first_digit = on_start;
}

// -------------------------------------------------------- message page -----

static void message_button_event(lv_event_t *e)
{
    (void)e;
    if (s_on_button != NULL) {
        s_on_button();
    }
}

void ui_message_screen_show(const char *title, const char *body, const char *button,
                            ui_button_cb_t on_button)
{
    s_on_button = on_button;
    s_note = NULL;
    lv_coord_t top;
    lv_obj_t *scr = ui_new_screen(title, &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);

    lv_obj_t *label = ui_text(scr, body, &lv_font_montserrat_28);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(label, w - 48);
    lv_obj_align(label, LV_ALIGN_TOP_LEFT, 24, top + 32);

    lv_obj_t *btn = lv_button_create(scr);
    lv_obj_set_size(btn, ui_landscape() ? 400 : w - 48, ui_landscape() ? 80 : 96);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -24);
    lv_obj_set_style_bg_color(btn, ui_grey(UI_BLACK), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(btn, 14, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_t *btn_label = lv_label_create(btn);
    lv_label_set_text(btn_label, button);
    lv_obj_set_style_text_font(btn_label, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(btn_label, ui_grey(UI_WHITE), 0);
    if (strcmp(button, "Home") == 0) {  // the house, as everywhere
        lv_label_set_text(btn_label, LV_SYMBOL_HOME);
        lv_obj_set_style_text_color(btn_label, ui_grey(UI_BLACK), 0);
        lv_obj_set_style_bg_color(btn, ui_grey(UI_WHITE), 0);
        lv_obj_set_style_border_width(btn, 3, 0);
        lv_obj_set_style_border_color(btn, ui_grey(UI_BLACK), 0);
        lv_obj_set_size(btn, UI_HOUSE_W, 72);
        lv_obj_align(btn, LV_ALIGN_BOTTOM_LEFT, 16, -16);
    }
    lv_obj_center(btn_label);
    lv_obj_add_event_cb(btn, message_button_event, LV_EVENT_CLICKED, NULL);

    ui_show(scr);
}

void ui_message_screen_show2(const char *title, const char *body, const char *button, ui_button_cb_t on_button,
                             const char *other, ui_button_cb_t on_other)
{
    ui_message_screen_show(title, body, button, on_button);
    lv_obj_t *scr = lv_screen_active();
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const bool wide = ui_landscape();
    lv_obj_t *btn = lv_obj_get_child(scr, (int32_t)lv_obj_get_child_count(scr) - 1);
    lv_obj_t *second = ui_tile(scr, other, &lv_font_montserrat_28, false, ui_call_user_cb, (void *)on_other);
    if (strcmp(button, "Home") == 0) {
        lv_obj_set_size(second, w - 32 - UI_HOUSE_W - 14, 72);
        lv_obj_align(second, LV_ALIGN_BOTTOM_RIGHT, -16, -16);
    } else if (wide) {
        // Side by side: [other] [button].
        const lv_coord_t bw = (w - 48 - 24) / 2;
        lv_obj_set_size(btn, bw, 80);
        lv_obj_align(btn, LV_ALIGN_BOTTOM_RIGHT, -24, -24);
        lv_obj_set_size(second, bw, 80);
        lv_obj_align(second, LV_ALIGN_BOTTOM_LEFT, 24, -24);
    } else {
        lv_obj_set_size(second, w - 48, 96);
        lv_obj_align(second, LV_ALIGN_BOTTOM_MID, 0, -24 - 96 - 16);
    }
}

// ------------------------------------------------------------ helpers -----

bool ui_page_step(int step)
{
    const char *want = step < 0 ? LV_SYMBOL_LEFT : LV_SYMBOL_RIGHT;
    lv_obj_t *scr = lv_screen_active();
    if (scr == NULL) return false;
    for (uint32_t i = 0; i < lv_obj_get_child_count(scr); i++) {
        lv_obj_t *c = lv_obj_get_child(scr, (int32_t)i);
        if (!lv_obj_check_type(c, &lv_button_class) || lv_obj_get_child_count(c) == 0) continue;
        lv_obj_t *label = lv_obj_get_child(c, 0);
        if (lv_obj_check_type(label, &lv_label_class) && strcmp(lv_label_get_text(label), want) == 0) {
            ui_key_click();
            lv_obj_send_event(c, LV_EVENT_CLICKED, NULL);
            return true;
        }
    }
    return false;
}

// A big outlined tile button with a label; `filled` = black with white text.
lv_obj_t *ui_tile(lv_obj_t *parent, const char *label, const lv_font_t *font, bool filled,
                      lv_event_cb_t cb, void *user)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_style_bg_color(btn, ui_grey(filled ? UI_BLACK : UI_WHITE), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(btn, 3, 0);
    lv_obj_set_style_border_color(btn, ui_grey(UI_BLACK), 0);
    lv_obj_set_style_radius(btn, 16, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_t *text_label = lv_label_create(btn);
    lv_label_set_text(text_label, label);
    lv_obj_set_style_text_font(text_label, font, 0);
    lv_obj_set_style_text_color(text_label, ui_grey(filled ? UI_WHITE : UI_BLACK), 0);
    lv_obj_set_style_text_align(text_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(text_label);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user);
    return btn;
}

void ui_call_user_cb(lv_event_t *e)
{
    ui_button_cb_t cb = (ui_button_cb_t)lv_event_get_user_data(e);
    if (cb != NULL) {
        cb();
    }
}

// ----------------------------------------------------------- home page -----

void ui_home_screen_show(const char *status, bool dev_mode, const ui_home_actions_t *actions)
{
    s_note = NULL;
    lv_coord_t top;
    lv_obj_t *scr = ui_new_screen("Sticky Vault", &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t h = lv_display_get_vertical_resolution(NULL);
    const lv_coord_t pad = 20;

    lv_obj_t *line = ui_text(scr, status != NULL ? status : "", &lv_font_montserrat_20);
    lv_obj_set_style_text_align(line, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(line, LV_ALIGN_TOP_MID, 0, top + 10);

    // The parts as tiles (a row of 5 in landscape, 2 x 3 in portrait), a
    // Dev Mode key, a Lock Settings key and a Lock key at the bottom.
    const int cols = ui_landscape() ? 5 : 2, rows = (5 + cols - 1) / cols;
    const lv_coord_t lock_h = ui_landscape() ? 76 : 96;
    const lv_coord_t grid_top = top + 66;  // Room for two status lines.
    const lv_coord_t grid_h = h - grid_top - lock_h - 2 * pad;
    const lv_coord_t tw = (w - (cols + 1) * pad) / cols;
    const lv_coord_t th = (grid_h - (rows - 1) * pad) / rows;
    const struct {
        const char *label;
        ui_button_cb_t cb;
    } tiles[5] = {
        {LV_SYMBOL_REFRESH "\n2FA\nCodes", actions->codes},
        {LV_SYMBOL_EYE_CLOSE "\nPass-\nwords", actions->passwords},
        {LV_SYMBOL_KEYBOARD "\nMacro\nPad", actions->macros},
        {LV_SYMBOL_SHUFFLE "\nNew\nPass-\nword", actions->generator},
        {LV_SYMBOL_BLUETOOTH "\nConnec-\ntions", actions->bluetooth},
    };
    for (int i = 0; i < 5; i++) {
        lv_obj_t *t = ui_tile(scr, tiles[i].label, &lv_font_montserrat_28, false, ui_call_user_cb,
                           (void *)tiles[i].cb);
        lv_obj_set_size(t, tw, th);
        lv_obj_set_pos(t, pad + (i % cols) * (tw + pad), grid_top + (i / cols) * (th + pad));
    }

    lv_obj_t *lock = ui_tile(scr, "Lock", &lv_font_montserrat_28, true, ui_call_user_cb,
                          (void *)actions->lock);
    const lv_coord_t dev_w = (w - 4 * pad) / 3;
    lv_obj_set_size(lock, w - 4 * pad - 2 * dev_w, lock_h);
    lv_obj_align(lock, LV_ALIGN_BOTTOM_RIGHT, -pad, -pad);
    lv_obj_t *dev = ui_tile(scr, dev_mode ? "Dev Mode: On" : "Dev Mode: Off", &lv_font_montserrat_20, dev_mode,
                            ui_call_user_cb, (void *)actions->dev_mode);
    lv_obj_set_size(dev, dev_w, lock_h);
    lv_obj_align(dev, LV_ALIGN_BOTTOM_LEFT, pad, -pad);
    lv_obj_t *idle = ui_tile(scr, "Lock Settings", &lv_font_montserrat_20, false, ui_call_user_cb, (void *)actions->auto_lock);
    lv_obj_set_size(idle, dev_w, lock_h);
    lv_obj_align(idle, LV_ALIGN_BOTTOM_LEFT, 2 * pad + dev_w, -pad);

    ui_show(scr);
}

lv_obj_t *ui_house_key(lv_obj_t *scr, ui_button_cb_t on_home, lv_coord_t x, lv_coord_t h, lv_coord_t pad)
{
    lv_obj_t *key = ui_tile(scr, LV_SYMBOL_HOME, &lv_font_montserrat_28, false, ui_call_user_cb, (void *)on_home);
    lv_obj_set_size(key, UI_HOUSE_W, h);
    lv_obj_align(key, LV_ALIGN_BOTTOM_LEFT, x, -pad);
    return key;
}

static ui_button_cb_t s_home;
void ui_set_home(ui_button_cb_t home) { s_home = home; }
bool ui_is_home(ui_button_cb_t cb) { return cb == s_home && cb != NULL; }

void ui_bottom_row(lv_obj_t *scr, ui_button_cb_t on_home, lv_event_cb_t page_cb, bool paged)
{
    const lv_coord_t pad = ui_landscape() ? 16 : 24, key_h = ui_landscape() ? 72 : 96;
    ui_house_key(scr, on_home, paged ? pad + UI_HOUSE_W + 14 : pad, key_h, pad);
    if (!paged) return;
    for (int k = 0; k < 2; k++) {
        lv_obj_t *key = ui_tile(scr, k == 0 ? LV_SYMBOL_LEFT : LV_SYMBOL_RIGHT, &lv_font_montserrat_28, false, page_cb,
                                (void *)(intptr_t)(k == 0 ? -1 : 1));
        lv_obj_set_size(key, UI_HOUSE_W, key_h);
        lv_obj_align(key, k == 0 ? LV_ALIGN_BOTTOM_LEFT : LV_ALIGN_BOTTOM_RIGHT, k == 0 ? pad : -pad, -pad);
    }
}

// ------------------------------------------------------------ 2FA page -----

#define TOTP_MAX_PAGE 11  // and the device's key

static struct {
    const ui_totp_entry_t *entries;
    size_t count, page;
    ui_totp_actions_t on;
    bool picking;  // Options was tapped: the next code tapped is changed, not typed
    lv_obj_t *bar_note;
    lv_obj_t *code[TOTP_MAX_PAGE], *side[TOTP_MAX_PAGE];
    lv_obj_t *bar, *hint;
    lv_timer_t *timer;
} s_totp;

static size_t totp_pages(void)
{
    return s_totp.count == 0 ? 1 : (s_totp.count + TOTP_MAX_PAGE - 1) / TOTP_MAX_PAGE;
}

static void set_text(lv_obj_t *label, const char *text)
{
    if (label != NULL && strcmp(lv_label_get_text(label), text) != 0) lv_label_set_text(label, text);
}

static void totp_update(lv_timer_t *timer)
{
    (void)timer;
    int64_t now = 0;
    const bool clock_ok = s_totp.on.clock != NULL && s_totp.on.clock(&now);
    for (size_t k = 0; k < TOTP_MAX_PAGE; k++) {
        const size_t i = s_totp.page * TOTP_MAX_PAGE + k;
        if (i >= s_totp.count) break;
        uint32_t code = 0;
        uint16_t left = 0;
        char digits[12] = "--------", shown[16];
        const totp_params_t *p = &s_totp.entries[i].params;
        if (clock_ok && totp_generate(p, now, &code, &left) == ESP_OK) totp_format(code, p->digits, digits, sizeof digits);
        digits[p->digits] = 0;
        // "123 456" / "1234 5678": easier to read and type.
        const int half = p->digits / 2;
        snprintf(shown, sizeof shown, "%.*s %s", half, digits, digits + half);
        set_text(s_totp.code[k], shown);
        if (p->period_s != 30 && clock_ok) {  // not what the bar shows
            snprintf(shown, sizeof shown, "%u s", (unsigned)(left + 4) / 5 * 5);
            set_text(s_totp.side[k], shown);
        }
    }
    if (s_totp.bar != NULL) {
        // In 5-second steps: the screen changes only every 5 s.
        const int32_t steps = clock_ok ? (int32_t)((30 - now % 30 + 4) / 5) : 0;
        if (lv_bar_get_value(s_totp.bar) != steps) lv_bar_set_value(s_totp.bar, steps, LV_ANIM_OFF);
    }
    if (!clock_ok && !s_totp.picking) set_text(s_totp.hint, "The clock is not set, so there are no codes. Set it on the web page.");
}

static void totp_deleted(lv_event_t *e)
{
    // Only the screen that owns the running timer stops it: paging builds the
    // new page (and its timer) before the old page is deleted.
    if (s_totp.timer != NULL && lv_event_get_user_data(e) == s_totp.timer) {
        lv_timer_delete(s_totp.timer);
        s_totp.timer = NULL;
    }
}

static void totp_build(void);

static void totp_code_event(lv_event_t *e)
{
    const size_t i = (size_t)(intptr_t)lv_event_get_user_data(e);
    if (s_totp.picking || ui_display_held()) s_totp.on.on_options(i);
    else s_totp.on.on_type(i);
}

void ui_totp_screen_set_note(const char *note)
{
    if (s_totp.bar_note != NULL) lv_label_set_text(s_totp.bar_note, note != NULL ? note : "");
}

static void totp_page_event(lv_event_t *e)
{
    const int step = (int)(intptr_t)lv_event_get_user_data(e);
    const size_t pages = totp_pages();
    if (pages == 1) return;
    s_totp.page = (s_totp.page + pages + (size_t)(step + (int)pages)) % pages;
    totp_build();
    ui_display_quick_page();
}

static void totp_pick_event(lv_event_t *e)
{
    (void)e;
    s_totp.picking = !s_totp.picking && s_totp.count > 0;
    totp_build();
    ui_display_quick_page();
}

// A name as big as it fits on one line, else cut off.
lv_obj_t *ui_fit_line(lv_obj_t *scr, const char *text, lv_coord_t w, const lv_font_t *const *fonts, size_t n)
{
    size_t i = 0;
    for (; i + 1 < n; i++) {
        lv_point_t size;
        lv_text_get_size(&size, text, fonts[i], 0, 0, LV_COORD_MAX, 0);
        if (size.x <= w) break;
    }
    lv_obj_t *label = ui_text(scr, text, fonts[i]);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(label, w, lv_font_get_line_height(fonts[i]));
    return label;
}

// The fonts have no star. Centred on x, y.
void ui_star(lv_obj_t *scr, lv_coord_t x, lv_coord_t y)
{
    enum { N = 24 };
    static uint8_t px[N * N];
    static bool made;
    if (!made) {
        static const int8_t at[10][2] = {{0, -11}, {3, -4}, {10, -3}, {4, 2}, {6, 9}, {0, 5}, {-6, 9}, {-4, 2}, {-10, -3}, {-3, -4}};
        for (int j = 0; j < N; j++) {
            for (int i = 0; i < N; i++) {
                const int u = i - N / 2, v = j - N / 2;
                bool in = false;
                for (int a = 0, b = 9; a < 10; b = a++) {
                    if ((at[a][1] > v) == (at[b][1] > v)) continue;
                    const float edge = (float)(at[b][0] - at[a][0]) * (v - at[a][1]) / (at[b][1] - at[a][1]) + at[a][0];
                    if ((float)u < edge) in = !in;
                }
                px[j * N + i] = in ? UI_BLACK : UI_WHITE;
            }
        }
        made = true;
    }
    lv_obj_t *star = lv_canvas_create(scr);
    lv_canvas_set_buffer(star, px, N, N, LV_COLOR_FORMAT_L8);
    lv_obj_set_pos(star, x - N / 2, y - N / 2);
}

#define GRID_X    UI_GRID_X
#define GRID_Y    UI_GRID_Y
#define GRID_GAP  8
#define GRID_ROWS 4
#define TILE_H    86

// The page without a title bar that the codes and their letters share.
lv_obj_t *ui_grid_screen(void)
{
    lv_coord_t top;
    lv_obj_t *scr = ui_new_screen("", &top);
    lv_obj_clean(scr);
    return scr;
}

static void grid_place(lv_obj_t *key, int i, int cols)
{
    const lv_coord_t w = (lv_display_get_horizontal_resolution(NULL) - 2 * GRID_X - (cols - 1) * GRID_GAP) / cols;
    lv_obj_set_size(key, w, TILE_H);
    lv_obj_set_pos(key, GRID_X + i % cols * (w + GRID_GAP), GRID_Y + i / cols * (TILE_H + GRID_GAP));
}

static void totp_letters_event(lv_event_t *e);

void ui_grid_keys(lv_obj_t *scr, const ui_grid_key_t *keys, size_t n)
{
    lv_coord_t x = GRID_X, space = lv_display_get_horizontal_resolution(NULL) - 2 * GRID_X;
    for (size_t i = 0; i < n; i++) space -= keys[i].w;
    for (size_t i = 0; i < n; i++) {
        lv_obj_t *key = ui_tile(scr, keys[i].text, &lv_font_montserrat_28, keys[i].filled, keys[i].cb, keys[i].user);
        lv_obj_set_size(key, keys[i].w, UI_GRID_KEY_H);
        lv_obj_align(key, LV_ALIGN_BOTTOM_LEFT, x, -10);
        x += keys[i].w + space / (lv_coord_t)(n - 1);
    }
}

static void totp_build(void)
{
    static const lv_font_t *const site[] = {&lv_font_montserrat_40, &lv_font_montserrat_34, &lv_font_montserrat_28};
    lv_obj_t *scr = ui_grid_screen();
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t tw = (w - 2 * GRID_X - 2 * GRID_GAP) / 3;

    // The device a tap types to: its name, and below it what became of the last tap.
    lv_obj_t *device = ui_tile(scr, "", &lv_font_montserrat_20, true, ui_call_user_cb, (void *)s_target_tap);
    grid_place(device, 0, 3);
    lv_obj_t *icon = ui_text(scr, LV_SYMBOL_KEYBOARD, &lv_font_montserrat_40);
    lv_obj_t *name = ui_fit_line(scr, s_target_name != NULL ? s_target_name() : "", tw - 84, site + 2, 1);
    lv_point_t size;
    lv_text_get_size(&size, lv_label_get_text(name), &lv_font_montserrat_28, 0, 0, LV_COORD_MAX, 0);
    if (size.x > tw - 84) lv_obj_set_style_text_font(name, &lv_font_montserrat_20, 0);
    s_totp.bar_note = ui_text(scr, "", &lv_font_montserrat_20);
    lv_label_set_long_mode(s_totp.bar_note, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(s_totp.bar_note, tw - 84, 46);
    lv_obj_set_style_text_line_space(s_totp.bar_note, -1, 0);
    lv_obj_t *const white[] = {icon, name, s_totp.bar_note};
    for (size_t i = 0; i < 3; i++) lv_obj_set_style_text_color(white[i], ui_grey(UI_WHITE), 0);
    lv_obj_set_pos(icon, GRID_X + 12, GRID_Y + 20);
    lv_obj_set_pos(name, GRID_X + 74, GRID_Y + 5);
    lv_obj_set_pos(s_totp.bar_note, GRID_X + 74, GRID_Y + 37);
    ui_ref(&s_totp.bar_note);

    for (size_t k = 0; k < TOTP_MAX_PAGE; k++) {
        const size_t i = s_totp.page * TOTP_MAX_PAGE + k;
        s_totp.code[k] = s_totp.side[k] = NULL;
        if (i >= s_totp.count) continue;
        const ui_totp_entry_t *e = &s_totp.entries[i];
        lv_obj_t *key = ui_tile(scr, "", &lv_font_montserrat_20, false, totp_code_event, (void *)(intptr_t)i);
        grid_place(key, (int)k + 1, 3);
        const lv_coord_t x = GRID_X + (lv_coord_t)(k + 1) % 3 * (tw + GRID_GAP);
        const lv_coord_t y = GRID_Y + (lv_coord_t)(k + 1) / 3 * (TILE_H + GRID_GAP), in = e->favorite ? 40 : 12;
        if (e->favorite) ui_star(scr, x + 23, y + 27);
        lv_obj_t *title = ui_fit_line(scr, e->name, tw - in - 8, site, 3);
        lv_obj_set_pos(title, x + in, y + 26 - lv_obj_get_style_height(title, 0) / 2);
        s_totp.code[k] = ui_text(scr, "", &lv_font_montserrat_28);
        lv_obj_set_pos(s_totp.code[k], x + 12, y + 49);
        s_totp.side[k] = ui_text(scr, e->who != NULL ? e->who : "", &lv_font_montserrat_20);
        lv_label_set_long_mode(s_totp.side[k], LV_LABEL_LONG_MODE_DOTS);
        const lv_coord_t side_w = e->params.digits > 6 ? 60 : 102;
        lv_obj_set_size(s_totp.side[k], side_w, 24);
        lv_obj_set_style_text_align(s_totp.side[k], LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_pos(s_totp.side[k], x + tw - 12 - side_w, y + 54);
    }
    if (s_totp.count == 0) {
        lv_obj_t *none = ui_text(scr, "No 2FA codes yet. Tap Add Code to scan one with your phone, or:\n\n"
                                      "KeePass: edit an entry, Tools, OTP Generator Settings.\n"
                                      "KeePassXC: right-click an entry, TOTP, Set up TOTP.\n"
                                      "Then send the file to the Sticky again.", &lv_font_montserrat_28);
        lv_obj_set_width(none, w - 2 * GRID_X);
        lv_label_set_long_mode(none, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_pos(none, GRID_X, GRID_Y + TILE_H + 20);
    }

    // One time bar for all: nearly every code changes at :00 and :30.
    const lv_coord_t bar_y = GRID_Y + GRID_ROWS * (TILE_H + GRID_GAP);
    int64_t now;
    s_totp.bar = NULL;
    if (!s_totp.picking && s_totp.count > 0 && s_totp.on.clock != NULL && s_totp.on.clock(&now)) {
        lv_obj_t *bar = lv_bar_create(scr);
        lv_obj_set_size(bar, w - 2 * GRID_X, 16);
        lv_obj_set_pos(bar, GRID_X, bar_y);
        lv_obj_set_style_bg_color(bar, ui_grey(UI_WHITE), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(bar, 2, LV_PART_MAIN);
        lv_obj_set_style_border_color(bar, ui_grey(UI_BLACK), LV_PART_MAIN);
        lv_obj_set_style_radius(bar, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(bar, 4, LV_PART_MAIN);
        lv_obj_set_style_bg_color(bar, ui_grey(UI_BLACK), LV_PART_INDICATOR);
        lv_obj_set_style_radius(bar, 0, LV_PART_INDICATOR);
        lv_obj_set_style_anim_duration(bar, 0, LV_PART_MAIN);
        lv_bar_set_range(bar, 0, 6);
        s_totp.bar = bar;
    }
    s_totp.hint = ui_text(scr, s_totp.picking ? "Tap the code you want to change" : "", &lv_font_montserrat_20);
    lv_obj_set_width(s_totp.hint, w - 2 * GRID_X);
    lv_obj_set_style_text_align(s_totp.hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_totp.hint, GRID_X, bar_y - 4);

    const ui_grid_key_t keys[] = {
        {LV_SYMBOL_LEFT, UI_HOUSE_W, totp_page_event, (void *)(intptr_t)-1, false},
        {LV_SYMBOL_HOME, UI_HOUSE_W, ui_call_user_cb, (void *)s_totp.on.on_back, false},
        {"Add Code", 176, ui_call_user_cb, (void *)s_totp.on.on_add, false},
        {"A-Z", 104, totp_letters_event, NULL, false},
        {"Options", 156, totp_pick_event, NULL, s_totp.picking},
        {LV_SYMBOL_RIGHT, UI_HOUSE_W, totp_page_event, (void *)(intptr_t)1, false},
    };
    ui_grid_keys(scr, keys, 6);

    // The new timer first: made after deleting the old one it could get the same address, and
    // the old page (totp_deleted) would then stop it.
    lv_timer_t *old = s_totp.timer;
    totp_update(NULL);
    s_totp.timer = lv_timer_create(totp_update, 1000, NULL);
    if (old != NULL) lv_timer_delete(old);
    lv_obj_add_event_cb(scr, totp_deleted, LV_EVENT_DELETE, s_totp.timer);
    ui_show(scr);
    ui_display_hold_above(s_totp.count > 0 ? bar_y : 0);
}

// ---- A-Z: only the letters there are, a tap goes to the first one with it ----

static void (*s_letter_pick)(int letter);

int ui_first_letter(const char *name)
{
    const char c = name[0];
    return c >= 'a' && c <= 'z' ? c - 32 : c >= 'A' && c <= 'Z' ? c : '#';
}

static void letter_event(lv_event_t *e)
{
    s_letter_pick((int)(intptr_t)lv_event_get_user_data(e));
}

void ui_letters_show(bool (*has)(int letter), void (*pick)(int letter), ui_button_cb_t on_back)
{
    s_letter_pick = pick;
    lv_obj_t *scr = ui_grid_screen();
    int n = 0;
    for (int l = '#'; l <= 'Z'; l = l == '#' ? 'A' : l + 1) {
        if (!has(l)) continue;
        const char text[2] = {(char)l, 0};
        grid_place(ui_tile(scr, text, &lv_font_montserrat_48, false, letter_event, (void *)(intptr_t)l), n++, 7);
    }
    lv_obj_t *back = ui_tile(scr, "Back", &lv_font_montserrat_28, true, ui_call_user_cb, (void *)on_back);
    lv_obj_set_size(back, lv_display_get_horizontal_resolution(NULL) - 2 * GRID_X, UI_GRID_KEY_H);
    lv_obj_align(back, LV_ALIGN_BOTTOM_MID, 0, -10);
    ui_show(scr);
    ui_display_quick_page();
}

static void totp_rebuild(void)
{
    totp_build();
    ui_display_quick_page();
}

static bool totp_has_letter(int letter)
{
    for (size_t i = 0; i < s_totp.count; i++) {
        if (ui_first_letter(s_totp.entries[i].name) == letter) return true;
    }
    return false;
}

static void totp_to_letter(int letter)
{
    size_t at = s_totp.count;
    // Among the others first; a favorite only if there is no other.
    for (size_t i = s_totp.count; i-- > 0;) {
        const ui_totp_entry_t *c = &s_totp.entries[i];
        if (ui_first_letter(c->name) == letter && (!c->favorite || at == s_totp.count)) at = i;
    }
    if (at < s_totp.count) s_totp.page = at / TOTP_MAX_PAGE;
    totp_rebuild();
}

static void totp_letters_event(lv_event_t *e)
{
    (void)e;
    if (s_totp.count > 0) ui_letters_show(totp_has_letter, totp_to_letter, totp_rebuild);
}

size_t ui_totp_screen_at(void)
{
    return s_totp.page * TOTP_MAX_PAGE;
}

void ui_totp_screen_show(const ui_totp_entry_t *entries, size_t count, size_t start, const ui_totp_actions_t *actions)
{
    s_note = NULL;
    s_totp.entries = entries;
    s_totp.count = count;
    s_totp.on = *actions;
    s_totp.picking = false;
    s_totp.page = start < count ? start / TOTP_MAX_PAGE : 0;
    totp_build();
}

// --------------------------------------------------------- lock screen -----
// Shown with a full refresh before sleep: nothing secret, just whose device
// this is and how to wake it.

lv_obj_t *ui_box(lv_obj_t *parent, lv_coord_t x, lv_coord_t y, lv_coord_t w, lv_coord_t h,
                     uint8_t grey, lv_coord_t radius)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, ui_grey(grey), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
    return o;
}

static bool s_dev_mode;

void ui_set_dev_mode(bool on)
{
    s_dev_mode = on;
}

void ui_set_owner(const char *name, const char *contact)
{
    snprintf(s_owner_name, sizeof s_owner_name, "%s", name != NULL ? name : "");
    snprintf(s_owner_contact, sizeof s_owner_contact, "%s", contact != NULL ? contact : "");
}

static void build_lock_screen(void)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_scrollbar_mode(scr, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_bg_color(scr, ui_grey(UI_WHITE), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t h = lv_display_get_vertical_resolution(NULL);

    // A padlock: shackle (thick black arc) over a black body with a white
    // keyhole. Landscape: the padlock on the left, the words on the right.
    const bool wide = w > h;
    const bool owner = s_owner_name[0] || s_owner_contact[0];
    const lv_coord_t lift = owner ? (wide ? 60 : 80) : 0;  // room for the owner lines
    const lv_coord_t body_h = 160;
    const lv_coord_t cx = wide ? w / 4 + 20 : w / 2;
    const lv_coord_t body_y = (wide ? (h - body_h) / 2 + 40 : h / 2 - 140) - lift;
    draw_padlock(scr, cx, body_y, 100);

    lv_obj_t *title = ui_text(scr, "Sticky Vault", &lv_font_montserrat_48);
    lv_obj_t *locked = ui_text(scr, s_dev_mode ? "Locked - Dev Mode is on" : "Locked", &lv_font_montserrat_28);
    lv_obj_t *hint = ui_text(scr, "Tap the AI button to wake", &lv_font_montserrat_20);
    if (wide) {
        const lv_coord_t tx = w / 2 + 10;
        lv_obj_set_pos(title, tx, h / 2 - 80 - lift);
        lv_obj_set_pos(locked, tx, h / 2 - 10 - lift);
        lv_obj_set_pos(hint, tx, h / 2 + 50 - lift);
    } else {
        lv_obj_align(title, LV_ALIGN_TOP_MID, 0, body_y + body_h + 40);
        lv_obj_align_to(locked, title, LV_ALIGN_OUT_BOTTOM_MID, 0, 16);
        lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -60 - 2 * lift);
    }

    // Whose it is, along the bottom: a black rule, then up to three lines
    // ("Property of <name>." / "Please contact if found:" / <contact>).
    if (owner) {
        char name_line[96];
        snprintf(name_line, sizeof name_line, "Property of %s.", s_owner_name);
        const char *lines[3];
        const lv_font_t *fonts[3];
        int n = 0;
        if (s_owner_name[0]) {
            lines[n] = name_line;
            fonts[n++] = &lv_font_montserrat_28;
        }
        if (s_owner_contact[0]) {
            lines[n] = "Please contact if found:";
            fonts[n++] = &lv_font_montserrat_20;
            lines[n] = s_owner_contact;
            fonts[n++] = &lv_font_montserrat_28;
        }
        const lv_coord_t pad = 24;
        lv_coord_t total = 0;
        for (int k = 0; k < n; k++) total += lv_font_get_line_height(fonts[k]) + 4;
        lv_coord_t y = h - 16 - total;
        ui_box(scr, pad, y - 16, w - 2 * pad, 4, UI_BLACK, 0);
        for (int k = 0; k < n; k++) {
            lv_obj_t *t = ui_text(scr, lines[k], fonts[k]);
            lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_DOTS);
            lv_obj_set_size(t, w - 2 * pad, lv_font_get_line_height(fonts[k]));
            lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_set_pos(t, pad, y);
            y += lv_font_get_line_height(fonts[k]) + 4;
        }
    }

    lv_obj_t *old = lv_screen_active();
    lv_screen_load(scr);
    if (old != NULL && old != scr) {
        lv_obj_delete(old);
    }
}

static esp_err_t show_lock_screen(void)
{
    return ui_display_show_final(build_lock_screen);
}

void ui_after_sleep(void)
{
    ui_display_after_sleep(build_lock_screen);
}

static void build_restart_screen(void)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_scrollbar_mode(scr, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_bg_color(scr, ui_grey(UI_WHITE), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_t *title = ui_text(scr, "Restarting...", &lv_font_montserrat_48);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -20);
    lv_obj_t *name = ui_text(scr, "Sticky Vault", &lv_font_montserrat_28);
    lv_obj_align_to(name, title, LV_ALIGN_OUT_BOTTOM_MID, 0, 16);
    lv_obj_t *old = lv_screen_active();
    lv_screen_load(scr);
    if (old != NULL && old != scr) {
        lv_obj_delete(old);
    }
}

esp_err_t ui_restart_screen_show(void)
{
    return ui_display_show_final(build_restart_screen);
}

// Preview hook: build the restart screen without the panel.
void ui_restart_screen_preview(void)
{
    build_restart_screen();
}

// Preview hook: build the lock screen without the panel.
void ui_lock_screen_preview(void)
{
    build_lock_screen();
}

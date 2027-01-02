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
    if (wide) {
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

// ------------------------------------------------------------ 2FA page -----
// Three accounts a page; < and > keys page through more (no scrolling on
// e-paper).

#define TOTP_PER_PAGE 3

static struct {
    const ui_totp_entry_t *entries;
    size_t count;
    size_t page;
    ui_clock_cb_t clock;
    ui_index_cb_t on_type, on_options;
    ui_button_cb_t on_add, on_back;
    lv_obj_t *bar_note;
    lv_obj_t *code[TOTP_PER_PAGE];
    lv_obj_t *bar[TOTP_PER_PAGE];
    lv_obj_t *note;
    lv_timer_t *timer;
} s_totp;

static size_t totp_pages(void)
{
    return s_totp.count == 0 ? 1 : (s_totp.count + TOTP_PER_PAGE - 1) / TOTP_PER_PAGE;
}

static void totp_update(lv_timer_t *timer)
{
    (void)timer;
    int64_t now = 0;
    const bool clock_ok = s_totp.clock != NULL && s_totp.clock(&now);
    if (!clock_ok) {
        lv_label_set_text(s_totp.note, "The clock is not set, so these codes are wrong. "
                                       "Set it from the web flasher page.");
    }
    for (size_t k = 0; k < TOTP_PER_PAGE; k++) {
        const size_t i = s_totp.page * TOTP_PER_PAGE + k;
        if (i >= s_totp.count) {
            break;
        }
        uint32_t code = 0;
        uint16_t left = 0;
        char digits[12] = "--------";
        char shown[16];
        const totp_params_t *p = &s_totp.entries[i].params;
        if (clock_ok && totp_generate(p, now, &code, &left) == ESP_OK) {
            totp_format(code, p->digits, digits, sizeof(digits));
        }
        digits[p->digits] = 0;
        // "123 456" / "1234 5678": easier to read and type.
        const int half = p->digits / 2;
        snprintf(shown, sizeof(shown), "%.*s %s", half, digits, digits + half);
        if (strcmp(lv_label_get_text(s_totp.code[k]), shown) != 0) {
            lv_label_set_text(s_totp.code[k], shown);
        }
        // Time left in 5-second steps: the screen changes only every 5 s.
        const int32_t steps = (left + 4) / 5;
        if (lv_bar_get_value(s_totp.bar[k]) != steps) {
            lv_bar_set_range(s_totp.bar[k], 0, (p->period_s + 4) / 5);
            lv_bar_set_value(s_totp.bar[k], steps, LV_ANIM_OFF);
        }
    }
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

static void totp_row_event(lv_event_t *e)
{
    if (s_totp.on_type != NULL) {
        s_totp.on_type((size_t)(intptr_t)lv_event_get_user_data(e));
    }
}

void ui_totp_screen_set_note(const char *note)
{
    if (s_totp.bar_note != NULL) {
        lv_label_set_text(s_totp.bar_note, note != NULL ? note : "");
    }
}

static void totp_options_event(lv_event_t *e)
{
    s_totp.on_options((size_t)(intptr_t)lv_event_get_user_data(e));
}

static void totp_page_event(lv_event_t *e)
{
    const int step = (int)(intptr_t)lv_event_get_user_data(e);
    const size_t pages = totp_pages();
    s_totp.page = (s_totp.page + pages + (size_t)(step + (int)pages)) % pages;
    totp_build();
}

// The bottom row: [<] [Home] [>] when there are pages, else just [Home].
void ui_bottom_row(lv_obj_t *scr, const char *label, ui_button_cb_t on_button, lv_event_cb_t page_cb,
                   bool paged)
{
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const bool wide = ui_landscape();
    const lv_coord_t pad = wide ? 16 : 24, key_h = wide ? 72 : 96, arrow_w = wide ? 150 : 110;
    lv_obj_t *mid = ui_tile(scr, label, &lv_font_montserrat_28, true, ui_call_user_cb, (void *)on_button);
    if (!paged) {
        lv_obj_set_size(mid, w - 2 * pad, key_h);
        lv_obj_align(mid, LV_ALIGN_BOTTOM_MID, 0, -pad);
        return;
    }
    lv_obj_set_size(mid, w - 4 * pad - 2 * arrow_w, key_h);
    lv_obj_align(mid, LV_ALIGN_BOTTOM_MID, 0, -pad);
    lv_obj_t *prev = ui_tile(scr, LV_SYMBOL_LEFT, &lv_font_montserrat_28, false, page_cb, (void *)(intptr_t)-1);
    lv_obj_set_size(prev, arrow_w, key_h);
    lv_obj_align(prev, LV_ALIGN_BOTTOM_LEFT, pad, -pad);
    lv_obj_t *next = ui_tile(scr, LV_SYMBOL_RIGHT, &lv_font_montserrat_28, false, page_cb, (void *)(intptr_t)1);
    lv_obj_set_size(next, arrow_w, key_h);
    lv_obj_align(next, LV_ALIGN_BOTTOM_RIGHT, -pad, -pad);
}

static void totp_build(void)
{
    char title[32];
    const size_t pages = totp_pages();
    if (pages > 1) {
        snprintf(title, sizeof(title), "2FA Codes  %u/%u", (unsigned)(s_totp.page + 1), (unsigned)pages);
    } else {
        snprintf(title, sizeof(title), "2FA Codes");
    }
    lv_coord_t top;
    lv_obj_t *scr = ui_new_screen(title, &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t pad = 24;

    // A row per account: the name, the code (big), a bar for the time left.
    // Landscape: name on the left, code on the right of one line.
    const bool wide = ui_landscape();
    const lv_coord_t step = wide ? 96 : 150, code_w = 260;
    lv_coord_t y = top + (wide ? 12 : 20);
    for (size_t k = 0; k < TOTP_PER_PAGE; k++) {
        const size_t i = s_totp.page * TOTP_PER_PAGE + k;
        if (i >= s_totp.count) {
            break;
        }
        lv_obj_t *name = ui_text(scr, s_totp.entries[i].name, &lv_font_montserrat_28);
        lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
        s_totp.code[k] = ui_text(scr, "", &lv_font_montserrat_48);
        if (wide) {
            lv_obj_set_size(name, w - 3 * pad - code_w, 34);
            lv_obj_set_pos(name, pad, y + 14);
            lv_obj_set_width(s_totp.code[k], code_w);
            lv_obj_set_style_text_align(s_totp.code[k], LV_TEXT_ALIGN_RIGHT, 0);
            lv_obj_set_pos(s_totp.code[k], w - pad - code_w, y);
        } else {
            lv_obj_set_size(name, w - 2 * pad, 34);
            lv_obj_set_pos(name, pad, y);
            lv_obj_set_pos(s_totp.code[k], pad, y + 38);
        }

        // Time left: an outlined bar filled black (no text on it).
        lv_obj_t *bar = lv_bar_create(scr);
        lv_obj_set_size(bar, w - 2 * pad, wide ? 16 : 18);
        lv_obj_set_pos(bar, pad, y + (wide ? 60 : 104));
        lv_obj_set_style_bg_color(bar, ui_grey(UI_WHITE), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(bar, 2, LV_PART_MAIN);
        lv_obj_set_style_border_color(bar, ui_grey(UI_BLACK), LV_PART_MAIN);
        lv_obj_set_style_radius(bar, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(bar, 4, LV_PART_MAIN);
        lv_obj_set_style_bg_color(bar, ui_grey(UI_BLACK), LV_PART_INDICATOR);
        lv_obj_set_style_radius(bar, 0, LV_PART_INDICATOR);
        lv_obj_set_style_anim_duration(bar, 0, LV_PART_MAIN);
        lv_bar_set_value(bar, -1, LV_ANIM_OFF);
        s_totp.bar[k] = bar;

        if (s_totp.on_type != NULL) {
            // The whole row is a key: a tap types its code.
            lv_obj_t *hit = lv_obj_create(scr);
            lv_obj_remove_style_all(hit);
            lv_obj_set_pos(hit, 0, y - (wide ? 8 : 12));
            lv_obj_set_size(hit, w, step - (wide ? 8 : 12));
            lv_obj_set_clickable(hit, true);
            lv_obj_add_event_cb(hit, totp_row_event, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        }
        if (s_totp.entries[i].waiting && s_totp.on_options != NULL) {
            lv_obj_t *more = ui_tile(scr, "Options", &lv_font_montserrat_28, false, totp_options_event, (void *)(intptr_t)i);
            lv_obj_set_size(more, 150, 50);
            lv_obj_set_pos(more, w - pad - (wide ? code_w + 20 : 0) - 150, y + (wide ? 2 : 40));
            if (wide) lv_obj_set_width(name, w - 4 * pad - code_w - 170);
        }

        y += step;
        if (k + 1 < TOTP_PER_PAGE && i + 1 < s_totp.count) {
            // Light grey band between entries (separation only).
            ui_box(scr, 0, y - (wide ? 14 : 18), w, 8, UI_LIGHT_GREY, 0);
        }
    }

    s_totp.note = ui_text(scr, "", &lv_font_montserrat_20);
    lv_obj_set_width(s_totp.note, w - 2 * pad);
    lv_label_set_long_mode(s_totp.note, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_pos(s_totp.note, pad, y);
    if (s_totp.count == 0) {
        lv_label_set_text(s_totp.note, "No 2FA codes yet. Tap Add Code to scan one with your phone, or:\n\n"
                                       "KeePass: edit an entry, Tools, OTP Generator Settings.\n"
                                       "KeePassXC: right-click an entry, TOTP, Set up TOTP.\n\n"
                                       "Then send the file to the Sticky again.");
        lv_obj_set_style_text_font(s_totp.note, &lv_font_montserrat_28, 0);
    }

    if (s_totp.count > 0 && s_totp.on_type != NULL) {
        bool star = false;  // a scanned code (main/app.c)
        for (size_t i = s_totp.page * TOTP_PER_PAGE; i < s_totp.count && i < (s_totp.page + 1) * TOTP_PER_PAGE; i++) {
            star = star || s_totp.entries[i].waiting;
        }
        lv_label_set_text(s_totp.note, star ? "Tap a code to type it. A code with Options is not in KeePass yet."
                                            : "Tap a code to type it.");
    }
    s_totp.bar_note = ui_bar_note(scr);
    ui_ref(&s_totp.bar_note);

    ui_bottom_row(scr, "Home", s_totp.on_back, totp_page_event, pages > 1);
    if (s_totp.on_add != NULL) {
        // The middle of the row is shared: [<] [Add Code] [Home] [>].
        lv_obj_t *home = lv_obj_get_child(scr, (int32_t)lv_obj_get_child_count(scr) - (pages > 1 ? 3 : 1));
        const lv_coord_t edge = wide ? 16 : 24, arrow = pages > 1 ? (wide ? 150 : 110) + edge : 0;
        const lv_coord_t kw = (w - 2 * edge - 2 * arrow - edge) / 2, kh = wide ? 72 : 96;
        lv_obj_set_size(home, kw, kh);
        lv_obj_align(home, LV_ALIGN_BOTTOM_RIGHT, -edge - arrow, -edge);
        lv_obj_t *add = ui_tile(scr, "Add Code", &lv_font_montserrat_28, false, ui_call_user_cb, (void *)s_totp.on_add);
        lv_obj_set_size(add, kw, kh);
        lv_obj_align(add, LV_ALIGN_BOTTOM_LEFT, edge + arrow, -edge);
    }

    if (s_totp.timer != NULL) {
        lv_timer_delete(s_totp.timer);
        s_totp.timer = NULL;
    }
    totp_update(NULL);
    s_totp.timer = lv_timer_create(totp_update, 1000, NULL);
    lv_obj_add_event_cb(scr, totp_deleted, LV_EVENT_DELETE, s_totp.timer);
    ui_show(scr);
}

void ui_totp_screen_show(const ui_totp_entry_t *entries, size_t count, ui_clock_cb_t clock,
                         ui_index_cb_t on_type, ui_button_cb_t on_add, ui_index_cb_t on_options,
                         ui_button_cb_t on_back)
{
    s_totp.on_options = on_options;
    s_totp.on_type = on_type;
    s_totp.on_add = on_add;
    s_note = NULL;
    s_totp.entries = entries;
    s_totp.count = count;
    s_totp.clock = clock;
    s_totp.on_back = on_back;
    s_totp.page = 0;
    totp_build();
}

void ui_totp_screen_go(size_t index)
{
    if (index >= s_totp.count || index / TOTP_PER_PAGE == s_totp.page) return;
    s_totp.page = index / TOTP_PER_PAGE;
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

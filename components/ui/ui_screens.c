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
#include "ui_theme.h"

#define PIN_MIN 4
#define PIN_MAX 8

static char s_pin[PIN_MAX + 1];
static size_t s_pin_len;
static ui_pin_submit_cb_t s_on_submit;
static lv_obj_t *s_dots[PIN_MAX];
static lv_obj_t *s_note;
static ui_button_cb_t s_on_button;

#define KEY_CLICK_HZ 3000
#define KEY_CLICK_MS 6

static void secure_zero(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n--) {
        *v++ = 0;
    }
}

void ui_pin_wipe(void)
{
    secure_zero(s_pin, sizeof(s_pin));
    s_pin_len = 0;
}

static esp_err_t show_lock_screen(void);

void ui_screens_init(void)
{
    bsp_register_wipe_hook(ui_pin_wipe);
    // Not a secret, but it must stop before sleep cuts the touch power.
    bsp_register_wipe_hook(ui_display_suspend_touch);
    bsp_set_sleep_screen(show_lock_screen);
}

// A new screen: white, no scrolling, with a black title bar of white text.
static lv_obj_t *new_screen(const char *title, lv_coord_t *body_top)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_scrollbar_mode(scr, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_scroll_dir(scr, LV_DIR_NONE);
    lv_obj_set_style_bg_color(scr, ui_grey(UI_WHITE), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    const lv_coord_t bar_h = 72;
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

static lv_obj_t *text(lv_obj_t *parent, const char *s, const lv_font_t *font)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, s);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, ui_grey(UI_BLACK), 0);
    return label;
}

static void show(lv_obj_t *scr)
{
    lv_obj_t *old = lv_screen_active();
    lv_screen_load(scr);
    if (old != NULL && old != scr) {
        lv_obj_delete(old);
    }
    ui_display_request_full_refresh();  // a new page clears any ghosting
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
    // A tiny click per key: the e-paper takes a moment, the ear doesn't.
    bsp_buzzer_tone(KEY_CLICK_HZ, KEY_CLICK_MS);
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
            if (lv_obj_is_valid(pad)) {
                update_dots();
            }
            return;
        }
    } else if (key[0] >= '0' && key[0] <= '9' && s_pin_len < PIN_MAX) {
        s_pin[s_pin_len++] = key[0];
    }
    update_dots();
}

static const char *const k_keypad_map[] = {
    "1", "2", "3", "\n",
    "4", "5", "6", "\n",
    "7", "8", "9", "\n",
    LV_SYMBOL_BACKSPACE, "0", LV_SYMBOL_OK, "",
};

void ui_pin_screen_show(const char *prompt, ui_pin_submit_cb_t on_submit)
{
    ui_pin_wipe();
    s_on_submit = on_submit;
    lv_coord_t top;
    lv_obj_t *scr = new_screen("Sticky Vault", &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t h = lv_display_get_vertical_resolution(NULL);
    const lv_coord_t pad = 16;

    lv_obj_t *label = text(scr, prompt, &lv_font_montserrat_28);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, top + 24);

    // PIN boxes: one outlined square per digit slot, filled black when typed.
    const lv_coord_t box = 40, gap = 12;
    const lv_coord_t row_w = PIN_MAX * box + (PIN_MAX - 1) * gap;
    const lv_coord_t row_y = top + 80;
    for (size_t i = 0; i < PIN_MAX; i++) {
        lv_obj_t *d = lv_obj_create(scr);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, box, box);
        lv_obj_set_pos(d, (w - row_w) / 2 + (lv_coord_t)i * (box + gap), row_y);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(d, 3, 0);
        lv_obj_set_style_border_color(d, ui_grey(UI_BLACK), 0);
        lv_obj_set_style_bg_color(d, ui_grey(UI_BLACK), 0);
        s_dots[i] = d;
    }

    s_note = text(scr, "", &lv_font_montserrat_20);
    lv_obj_align(s_note, LV_ALIGN_TOP_MID, 0, row_y + box + 14);

    // Dark grey band: separates the entry area from the keypad (accent only).
    const lv_coord_t band_y = row_y + box + 56;
    lv_obj_t *band = lv_obj_create(scr);
    lv_obj_remove_style_all(band);
    lv_obj_set_size(band, w, 12);
    lv_obj_set_pos(band, 0, band_y);
    lv_obj_set_style_bg_color(band, ui_grey(UI_DARK_GREY), 0);
    lv_obj_set_style_bg_opa(band, LV_OPA_COVER, 0);

    lv_obj_t *keys = lv_buttonmatrix_create(scr);
    lv_buttonmatrix_set_map(keys, k_keypad_map);
    lv_buttonmatrix_set_button_ctrl(keys, 11, LV_BUTTONMATRIX_CTRL_CHECKED);  // OK key: black
    lv_obj_set_pos(keys, 0, band_y + 12);
    lv_obj_set_size(keys, w, h - band_y - 12);
    lv_obj_set_style_bg_opa(keys, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(keys, 0, 0);
    lv_obj_set_style_pad_all(keys, pad, 0);
    lv_obj_set_style_pad_gap(keys, pad, 0);
    lv_obj_set_style_text_font(keys, &lv_font_montserrat_48, LV_PART_ITEMS);
    lv_obj_set_style_text_color(keys, ui_grey(UI_BLACK), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(keys, ui_grey(UI_WHITE), LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(keys, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_border_width(keys, 3, LV_PART_ITEMS);
    lv_obj_set_style_border_color(keys, ui_grey(UI_BLACK), LV_PART_ITEMS);
    lv_obj_set_style_radius(keys, 14, LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(keys, 0, LV_PART_ITEMS);
    // Pressed and the OK key: inverted (black key, white symbol).
    lv_obj_set_style_bg_color(keys, ui_grey(UI_BLACK), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(keys, ui_grey(UI_WHITE), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(keys, ui_grey(UI_BLACK), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(keys, ui_grey(UI_WHITE), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_outline_width(keys, 0, LV_PART_ITEMS | LV_STATE_FOCUS_KEY);
    lv_obj_add_event_cb(keys, keypad_event, LV_EVENT_VALUE_CHANGED, NULL);

    update_dots();
    show(scr);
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
    lv_obj_t *scr = new_screen(title, &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);

    lv_obj_t *label = text(scr, body, &lv_font_montserrat_28);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(label, w - 48);
    lv_obj_align(label, LV_ALIGN_TOP_LEFT, 24, top + 32);

    lv_obj_t *btn = lv_button_create(scr);
    lv_obj_set_size(btn, w - 48, 96);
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

    show(scr);
}

// ------------------------------------------------------------ helpers -----

// A big outlined tile button with a label; `filled` = black with white text.
static lv_obj_t *tile(lv_obj_t *parent, const char *label, const lv_font_t *font, bool filled,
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

static void call_user_cb(lv_event_t *e)
{
    ui_button_cb_t cb = (ui_button_cb_t)lv_event_get_user_data(e);
    if (cb != NULL) {
        cb();
    }
}

// ----------------------------------------------------------- home page -----

void ui_home_screen_show(const char *status, const ui_home_actions_t *actions)
{
    s_note = NULL;
    lv_coord_t top;
    lv_obj_t *scr = new_screen("Sticky Vault", &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t h = lv_display_get_vertical_resolution(NULL);
    const lv_coord_t pad = 20;

    lv_obj_t *line = text(scr, status != NULL ? status : "", &lv_font_montserrat_20);
    lv_obj_align(line, LV_ALIGN_TOP_MID, 0, top + 14);

    // 2 x 2 tiles for the parts, a full-width Lock key at the bottom.
    const lv_coord_t lock_h = 96;
    const lv_coord_t grid_top = top + 60;
    const lv_coord_t grid_h = h - grid_top - lock_h - 2 * pad;
    const lv_coord_t tw = (w - 3 * pad) / 2;
    const lv_coord_t th = (grid_h - pad) / 2;
    const struct {
        const char *label;
        ui_button_cb_t cb;
    } tiles[4] = {
        {LV_SYMBOL_REFRESH "\n2FA\nCodes", actions->codes},
        {LV_SYMBOL_EYE_CLOSE "\nPass-\nwords", actions->passwords},
        {LV_SYMBOL_KEYBOARD "\nMacro\nPad", actions->macros},
        {LV_SYMBOL_BLUETOOTH "\nBlue-\ntooth", actions->bluetooth},
    };
    for (int i = 0; i < 4; i++) {
        lv_obj_t *t = tile(scr, tiles[i].label, &lv_font_montserrat_28, false, call_user_cb,
                           (void *)tiles[i].cb);
        lv_obj_set_size(t, tw, th);
        lv_obj_set_pos(t, pad + (i % 2) * (tw + pad), grid_top + (i / 2) * (th + pad));
    }

    lv_obj_t *lock = tile(scr, "Lock", &lv_font_montserrat_28, true, call_user_cb,
                          (void *)actions->lock);
    lv_obj_set_size(lock, w - 2 * pad, lock_h);
    lv_obj_align(lock, LV_ALIGN_BOTTOM_MID, 0, -pad);

    show(scr);
}

// ------------------------------------------------------------ 2FA page -----

#define TOTP_MAX 4

static struct {
    const ui_totp_entry_t *entries;
    size_t count;
    ui_clock_cb_t clock;
    lv_obj_t *code[TOTP_MAX];
    lv_obj_t *bar[TOTP_MAX];
    lv_obj_t *note;
    lv_timer_t *timer;
} s_totp;

static void totp_update(lv_timer_t *timer)
{
    (void)timer;
    int64_t now = 0;
    const bool clock_ok = s_totp.clock != NULL && s_totp.clock(&now);
    lv_label_set_text(s_totp.note, clock_ok ? ""
                                            : "The clock is not set, so these codes are wrong.\n"
                                              "Set it from the web flasher page.");
    for (size_t i = 0; i < s_totp.count; i++) {
        uint32_t code = 0;
        uint16_t left = 0;
        char digits[12] = "------";
        char shown[16];
        const totp_params_t *p = &s_totp.entries[i].params;
        if (clock_ok && totp_generate(p, now, &code, &left) == ESP_OK) {
            totp_format(code, p->digits, digits, sizeof(digits));
        }
        // "123 456" / "1234 5678": easier to read and type.
        const int half = p->digits / 2;
        snprintf(shown, sizeof(shown), "%.*s %s", half, digits, digits + half);
        if (strcmp(lv_label_get_text(s_totp.code[i]), shown) != 0) {
            lv_label_set_text(s_totp.code[i], shown);
        }
        // Time left in 5-second steps: the screen changes only every 5 s.
        const int32_t steps = (left + 4) / 5;
        if (lv_bar_get_value(s_totp.bar[i]) != steps) {
            lv_bar_set_range(s_totp.bar[i], 0, (p->period_s + 4) / 5);
            lv_bar_set_value(s_totp.bar[i], steps, LV_ANIM_OFF);
        }
    }
}

static void totp_deleted(lv_event_t *e)
{
    (void)e;
    if (s_totp.timer != NULL) {
        lv_timer_delete(s_totp.timer);
        s_totp.timer = NULL;
    }
}

void ui_totp_screen_show(const ui_totp_entry_t *entries, size_t count, ui_clock_cb_t clock,
                         ui_button_cb_t on_back)
{
    s_note = NULL;
    if (count > TOTP_MAX) {
        count = TOTP_MAX;
    }
    lv_coord_t top;
    lv_obj_t *scr = new_screen("2FA Codes", &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t pad = 24;
    s_totp.entries = entries;
    s_totp.count = count;
    s_totp.clock = clock;

    lv_coord_t y = top + 20;
    for (size_t i = 0; i < count; i++) {
        lv_obj_t *name = text(scr, entries[i].name, &lv_font_montserrat_28);
        lv_obj_set_pos(name, pad, y);
        s_totp.code[i] = text(scr, "", &lv_font_montserrat_48);
        lv_obj_set_pos(s_totp.code[i], pad, y + 38);

        // Time left: an outlined bar filled black (no text on it).
        lv_obj_t *bar = lv_bar_create(scr);
        lv_obj_set_size(bar, w - 2 * pad, 18);
        lv_obj_set_pos(bar, pad, y + 104);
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
        s_totp.bar[i] = bar;

        y += 150;
        if (i + 1 < count) {
            // Light grey band between entries (separation only).
            lv_obj_t *band = lv_obj_create(scr);
            lv_obj_remove_style_all(band);
            lv_obj_set_size(band, w, 8);
            lv_obj_set_pos(band, 0, y - 18);
            lv_obj_set_style_bg_color(band, ui_grey(UI_LIGHT_GREY), 0);
            lv_obj_set_style_bg_opa(band, LV_OPA_COVER, 0);
        }
    }

    s_totp.note = text(scr, "", &lv_font_montserrat_20);
    lv_obj_set_width(s_totp.note, w - 2 * pad);
    lv_label_set_long_mode(s_totp.note, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_pos(s_totp.note, pad, y);

    lv_obj_t *back = tile(scr, "Home", &lv_font_montserrat_28, true, call_user_cb, (void *)on_back);
    lv_obj_set_size(back, w - 2 * pad, 96);
    lv_obj_align(back, LV_ALIGN_BOTTOM_MID, 0, -pad);

    totp_update(NULL);
    s_totp.timer = lv_timer_create(totp_update, 1000, NULL);
    lv_obj_add_event_cb(scr, totp_deleted, LV_EVENT_DELETE, NULL);
    show(scr);
}

// --------------------------------------------------------- lock screen -----
// Shown with a full refresh before sleep: nothing secret, just whose device
// this is and how to wake it.

static lv_obj_t *box(lv_obj_t *parent, lv_coord_t x, lv_coord_t y, lv_coord_t w, lv_coord_t h,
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

static void build_lock_screen(void)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_scrollbar_mode(scr, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_bg_color(scr, ui_grey(UI_WHITE), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t h = lv_display_get_vertical_resolution(NULL);

    // Accent bands top and bottom (dark grey, no text on them).
    box(scr, 0, 0, w, 24, UI_DARK_GREY, 0);
    box(scr, 0, h - 24, w, 24, UI_DARK_GREY, 0);

    // A padlock: shackle (thick black arc) over a black body with a white keyhole.
    const lv_coord_t cx = w / 2, body_w = 200, body_h = 160, body_y = h / 2 - 140;
    lv_obj_t *shackle = lv_arc_create(scr);
    lv_obj_remove_style(shackle, NULL, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(shackle, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(shackle, 0, 0);
    lv_obj_set_style_outline_width(shackle, 0, 0);
    lv_obj_set_style_pad_all(shackle, 0, 0);
    lv_obj_set_size(shackle, 150, 150);
    lv_obj_set_pos(shackle, cx - 75, body_y - 90);
    lv_arc_set_bg_angles(shackle, 180, 360);
    lv_arc_set_value(shackle, 0);
    lv_obj_set_style_arc_width(shackle, 26, LV_PART_MAIN);
    lv_obj_set_style_arc_color(shackle, ui_grey(UI_BLACK), LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(shackle, false, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(shackle, LV_OPA_TRANSP, LV_PART_INDICATOR);
    box(scr, cx - 75, body_y - 15, 26, 30, UI_BLACK, 0);  // shackle legs
    box(scr, cx + 49, body_y - 15, 26, 30, UI_BLACK, 0);
    box(scr, cx - body_w / 2, body_y, body_w, body_h, UI_BLACK, 18);
    box(scr, cx - 18, body_y + 44, 36, 36, UI_WHITE, LV_RADIUS_CIRCLE);
    box(scr, cx - 8, body_y + 70, 16, 44, UI_WHITE, 4);

    lv_obj_t *title = text(scr, "Sticky Vault", &lv_font_montserrat_48);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, body_y + body_h + 40);
    lv_obj_t *locked = text(scr, "Locked", &lv_font_montserrat_28);
    lv_obj_align_to(locked, title, LV_ALIGN_OUT_BOTTOM_MID, 0, 16);
    lv_obj_t *hint = text(scr, "Press the AI button to wake", &lv_font_montserrat_20);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -60);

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

// Preview hook: build the lock screen without the panel.
void ui_lock_screen_preview(void)
{
    build_lock_screen();
}

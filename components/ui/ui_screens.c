// Sticky Vault - screens: title bar, PIN keypad, message page.
// Black and white; dark grey only as a divider band (Tom's rule: grey is an
// accent, never text or lines).
#include "ui_screens.h"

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

void ui_screens_init(void)
{
    bsp_register_wipe_hook(ui_pin_wipe);
    // Not a secret, but it must stop before sleep cuts the touch power.
    bsp_register_wipe_hook(ui_display_suspend_touch);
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

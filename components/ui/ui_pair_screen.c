// Sticky Vault - the pairing pages (v0.19.0): a heading, a paragraph and
// one or two fixed keys, used for each step of a pairing. Like the
// device pages they know nothing about Bluetooth: the app polls its state
// twice a second (`poll`) and switches pages. Keys never change their
// meaning: each step is its own page (Tom, 2026-12-17: "the buttons change
// function without drawing attention").
#include <stdio.h>
#include <string.h>

#include "ui_internal.h"
#include "ui_theme.h"

#define POLL_MS   500

static struct {
    lv_obj_t *scr;
    lv_obj_t *heading;
    lv_obj_t *body;
    ui_poll_cb_t poll;
    lv_timer_t *timer;
} s_pair;

static void set_text(lv_obj_t *label, const char *text)
{
    if (label != NULL && strcmp(lv_label_get_text(label), text) != 0) {
        lv_label_set_text(label, text);
    }
}

static void poll_tick(lv_timer_t *t)
{
    (void)t;
    if (s_pair.poll != NULL) s_pair.poll();  // may switch to another page
}

static void page_deleted(lv_event_t *e)
{
    // Only if it is the current pairing page (the next one is already up
    // when the old one is deleted).
    if (lv_event_get_target_obj(e) != s_pair.scr) return;
    if (s_pair.timer != NULL) lv_timer_delete(s_pair.timer);
    memset(&s_pair, 0, sizeof s_pair);
}

static void start_polling(lv_obj_t *scr, ui_poll_cb_t poll)
{
    if (s_pair.timer != NULL) lv_timer_delete(s_pair.timer);  // the page before (may be running now)
    s_pair.timer = NULL;
    s_pair.scr = scr;
    s_pair.poll = poll;
    lv_obj_add_event_cb(scr, page_deleted, LV_EVENT_DELETE, NULL);
    if (poll != NULL) s_pair.timer = lv_timer_create(poll_tick, POLL_MS, NULL);
}

// ------------------------------------------------------------ waiting ---

void ui_pair_wait_show(const char *title, const char *heading, const char *body, const char *key,
                       ui_button_cb_t on_key, const char *key2, ui_button_cb_t on_key2, ui_poll_cb_t poll)
{
    lv_coord_t top;
    lv_obj_t *scr = ui_new_screen(title, &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t h = lv_display_get_vertical_resolution(NULL);
    const lv_coord_t pad = 24, key_h = 80;

    s_pair.heading = ui_text(scr, heading, &lv_font_montserrat_48);
    ui_ref(&s_pair.heading);
    lv_label_set_long_mode(s_pair.heading, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_pair.heading, w - 2 * pad);
    lv_obj_set_pos(s_pair.heading, pad, top + 20);

    s_pair.body = ui_text(scr, body, &lv_font_montserrat_28);
    ui_ref(&s_pair.body);
    lv_label_set_long_mode(s_pair.body, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_pair.body, w - 2 * pad);
    lv_obj_align_to(s_pair.body, s_pair.heading, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 20);
    if (body[0] == 0) {
        // A heading alone ("Paired" - Tom, 2026-12-17: just that) sits in
        // the middle of the space above the keys.
        lv_obj_set_style_text_align(s_pair.heading, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(s_pair.heading, LV_ALIGN_CENTER, 0, (top - pad - key_h) / 2);
    }

    // One key (black, bottom right), or two side by side.
    const lv_coord_t key_w = key2 != NULL ? (w - 2 * pad - 24) / 2 : 300;
    lv_obj_t *k = ui_tile(scr, key, &lv_font_montserrat_28, true, ui_call_user_cb, (void *)on_key);
    lv_obj_set_size(k, key_w, key_h);
    lv_obj_align(k, LV_ALIGN_BOTTOM_RIGHT, -pad, -pad);
    if (key2 != NULL) {
        lv_obj_t *k2 = ui_tile(scr, key2, &lv_font_montserrat_28, false, ui_call_user_cb, (void *)on_key2);
        lv_obj_set_size(k2, key_w, key_h);
        lv_obj_align(k2, LV_ALIGN_BOTTOM_LEFT, pad, -pad);
    }
    (void)h;
    start_polling(scr, poll);
    ui_show(scr);
}

// --------------------------------------------------------------- code ---
// The code the computer shows, typed on the same keypad as the unlock PIN
// (Tom, 2026-12-31). Shown as typed: it is on the computer's screen anyway.

#define CODE_LEN 6

static struct {
    char digits[CODE_LEN + 1];
    size_t len;
    lv_obj_t *box[CODE_LEN];  // each box's label
    ui_code_submit_cb_t on_submit;
} s_code;

static void code_draw(void)
{
    for (size_t i = 0; i < CODE_LEN; i++) {
        const char one[2] = {i < s_code.len ? s_code.digits[i] : 0, 0};
        set_text(s_code.box[i], one);
    }
}

static void code_key(lv_event_t *e)
{
    lv_obj_t *pad = lv_event_get_target_obj(e);
    const uint32_t id = lv_buttonmatrix_get_selected_button(pad);
    if (id == LV_BUTTONMATRIX_BUTTON_NONE) return;
    const char *key = lv_buttonmatrix_get_button_text(pad, id);
    if (strcmp(key, LV_SYMBOL_BACKSPACE) == 0) {
        if (s_code.len > 0) s_code.digits[--s_code.len] = 0;
    } else if (strcmp(key, LV_SYMBOL_OK) == 0) {
        if (s_code.len < CODE_LEN) {
            set_text(s_pair.body, "The code has 6 digits");
            return;
        }
        uint32_t code = 0;
        for (size_t i = 0; i < CODE_LEN; i++) code = code * 10 + (uint32_t)(s_code.digits[i] - '0');
        ui_secure_zero(s_code.digits, sizeof s_code.digits);
        s_code.len = 0;
        if (s_code.on_submit != NULL) s_code.on_submit(code);  // switches pages
        return;
    } else if (key[0] >= '0' && key[0] <= '9' && s_code.len < CODE_LEN) {
        s_code.digits[s_code.len++] = key[0];
    }
    set_text(s_pair.body, s_code.len == CODE_LEN ? "Tap " LV_SYMBOL_OK " to connect" : "");
    code_draw();
}

void ui_pair_pin_show(const char *title, const char *prompt, ui_code_submit_cb_t on_submit,
                      ui_button_cb_t on_cancel, ui_poll_cb_t poll)
{
    memset(&s_code, 0, sizeof s_code);
    s_code.on_submit = on_submit;
    lv_coord_t top;
    lv_obj_t *scr = ui_new_screen(title, &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t h = lv_display_get_vertical_resolution(NULL);
    const bool wide = ui_landscape();
    const lv_coord_t pad = 16;
    const lv_coord_t keys_w = wide ? 430 : w;
    const lv_coord_t left_w = wide ? w - keys_w - 12 : w;  // 12 = the grey band, as on the PIN page

    s_pair.heading = ui_text(scr, prompt, &lv_font_montserrat_28);
    ui_ref(&s_pair.heading);
    lv_label_set_long_mode(s_pair.heading, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_pair.heading, left_w - 2 * pad);
    lv_obj_set_style_text_align(s_pair.heading, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_pair.heading, pad, top + (wide ? 40 : 16));

    const lv_coord_t box_w = 48, box_h = 64, gap = 8;
    const lv_coord_t row_w = CODE_LEN * box_w + (CODE_LEN - 1) * gap;
    const lv_coord_t row_y = top + (wide ? 130 : 60);
    for (size_t i = 0; i < CODE_LEN; i++) {
        lv_obj_t *b = ui_box(scr, (left_w - row_w) / 2 + (lv_coord_t)i * (box_w + gap), row_y, box_w, box_h,
                             UI_WHITE, 8);
        lv_obj_set_style_border_width(b, 3, 0);
        lv_obj_set_style_border_color(b, ui_grey(UI_BLACK), 0);
        s_code.box[i] = ui_text(b, "", &lv_font_montserrat_48);
        lv_obj_center(s_code.box[i]);
    }

    s_pair.body = ui_text(scr, "", &lv_font_montserrat_20);
    ui_ref(&s_pair.body);
    lv_obj_set_width(s_pair.body, left_w - 2 * pad);
    lv_obj_set_style_text_align(s_pair.body, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_pair.body, pad, row_y + box_h + 16);

    const lv_coord_t cancel_h = 72;
    const lv_coord_t cancel_y = wide ? h - 24 - cancel_h : row_y + box_h + 52;
    lv_obj_t *cancel = ui_tile(scr, "Cancel", &lv_font_montserrat_28, false, ui_call_user_cb, (void *)on_cancel);
    lv_obj_set_size(cancel, left_w - 2 * 24, cancel_h);
    lv_obj_set_pos(cancel, 24, cancel_y);

    const lv_coord_t band_y = cancel_y + cancel_h + 12;
    if (wide) {
        ui_box(scr, left_w, top, 12, h - top, UI_DARK_GREY, 0);
    } else {
        ui_box(scr, 0, band_y, w, 12, UI_DARK_GREY, 0);
    }
    lv_obj_t *keys = ui_keypad(scr, code_key);  // last child (the preview finds it there)
    lv_obj_set_pos(keys, wide ? w - keys_w : 0, wide ? top : band_y + 12);
    lv_obj_set_size(keys, keys_w, wide ? h - top : h - band_y - 12);

    start_polling(scr, poll);
    ui_show(scr);
}

void ui_pair_wait_set(const char *heading, const char *body)
{
    if (heading != NULL) set_text(s_pair.heading, heading);
    if (body != NULL) {
        set_text(s_pair.body, body);
        if (s_pair.heading != NULL && s_pair.body != NULL) {
            lv_obj_align_to(s_pair.body, s_pair.heading, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 20);
        }
    }
}

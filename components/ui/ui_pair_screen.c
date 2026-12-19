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

LV_FONT_DECLARE(ui_font_code_120);  // digits + space only (ui_font_code_120.c)

static struct {
    lv_obj_t *scr;
    lv_obj_t *heading;
    lv_obj_t *body;
    ui_poll_cb_t poll;
    lv_timer_t *timer;
} s_pair;

static void set_text(lv_obj_t *label, const char *text)
{
    if (label != NULL && lv_obj_is_valid(label) && strcmp(lv_label_get_text(label), text) != 0) {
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
    lv_label_set_long_mode(s_pair.heading, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_pair.heading, w - 2 * pad);
    lv_obj_set_pos(s_pair.heading, pad, top + 20);

    s_pair.body = ui_text(scr, body, &lv_font_montserrat_28);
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

void ui_pair_code_show(const char *title, const char *code, const char *question, const char *yes,
                       ui_button_cb_t on_yes, const char *no, ui_button_cb_t on_no, ui_poll_cb_t poll)
{
    lv_coord_t top;
    lv_obj_t *scr = ui_new_screen(title, &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t h = lv_display_get_vertical_resolution(NULL);
    const lv_coord_t pad = 24, key_h = 80;
    const lv_coord_t key_top = h - pad - key_h;

    // The code and the question, centred together in the space above the keys.
    lv_obj_t *box = lv_obj_create(scr);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, w - 2 * pad, key_top - top);
    lv_obj_set_pos(box, pad, top);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(box, 16, 0);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    s_pair.heading = ui_text(box, code, &ui_font_code_120);
    s_pair.body = ui_text(box, question, &lv_font_montserrat_28);
    lv_label_set_long_mode(s_pair.body, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_pair.body, w - 2 * pad);
    lv_obj_set_style_text_align(s_pair.body, LV_TEXT_ALIGN_CENTER, 0);

    // Two keys (No | Yes), or with yes == NULL only `no`, centred (Cancel
    // while the code is typed on the other device).
    const lv_coord_t key_w = (w - 2 * pad - 24) / 2;
    if (yes != NULL) {
        lv_obj_t *k = ui_tile(scr, yes, &lv_font_montserrat_28, true, ui_call_user_cb, (void *)on_yes);
        lv_obj_set_size(k, key_w, key_h);
        lv_obj_align(k, LV_ALIGN_BOTTOM_RIGHT, -pad, -pad);
    }
    lv_obj_t *k2 = ui_tile(scr, no, &lv_font_montserrat_28, false, ui_call_user_cb, (void *)on_no);
    lv_obj_set_size(k2, key_w, key_h);
    lv_obj_align(k2, yes != NULL ? LV_ALIGN_BOTTOM_LEFT : LV_ALIGN_BOTTOM_MID, yes != NULL ? pad : 0, -pad);
    start_polling(scr, poll);
    ui_show(scr);
}

void ui_pair_wait_set(const char *heading, const char *body)
{
    if (heading != NULL) set_text(s_pair.heading, heading);
    if (body != NULL) {
        set_text(s_pair.body, body);
        if (s_pair.heading != NULL && s_pair.body != NULL && lv_obj_is_valid(s_pair.body)) {
            lv_obj_align_to(s_pair.body, s_pair.heading, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 20);
        }
    }
}

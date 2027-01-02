// Sticky Vault - vault screens: text entry with an on-screen keyboard, a
// busy page, the password list and an entry's page.
// Black and white; grey only as separation (Tom's rule).
#include <stdio.h>
#include <string.h>

#include "lvgl.h"
#include "src/libs/qrcode/qrcodegen.h"
#include "ui_display.h"
#include "ui_internal.h"
#include "ui_screens.h"
#include "ui_theme.h"

// ------------------------------------------------------------ keyboard -----
// Our own key grid (not lv_keyboard) so every key does exactly what we want:
// a tap inserts at once, mode keys switch pages, nothing repeats.

#define KEY_SHIFT     LV_SYMBOL_UP  // Lower <-> upper case (black while upper).
#define KEY_LETTERS   "abc"         // From the symbol pages back to letters.
#define KEY_SYMBOLS   "123"
#define KEY_SYMBOLS2  "#+="
#define TEXT_MAX      128

typedef enum { KB_LOWER, KB_UPPER, KB_SYM1, KB_SYM2 } kb_page_t;

static const char *const k_lower[] = {
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "\n",
    KEY_SHIFT, "z", "x", "c", "v", "b", "n", "m", LV_SYMBOL_BACKSPACE, "\n",
    KEY_SYMBOLS, " ", ".", LV_SYMBOL_OK, "",
};
static const char *const k_upper[] = {
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "\n",
    KEY_SHIFT, "Z", "X", "C", "V", "B", "N", "M", LV_SYMBOL_BACKSPACE, "\n",
    KEY_SYMBOLS, " ", ".", LV_SYMBOL_OK, "",
};
static const char *const k_sym1[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "-", "/", ":", ";", "(", ")", "$", "&", "@", "\"", "\n",
    KEY_SYMBOLS2, ".", ",", "?", "!", "'", LV_SYMBOL_BACKSPACE, "\n",
    KEY_LETTERS, " ", ".", LV_SYMBOL_OK, "",
};
static const char *const k_sym2[] = {
    "[", "]", "{", "}", "#", "%", "^", "*", "+", "=", "\n",
    "_", "\\", "|", "~", "<", ">", "`", "\n",
    KEY_SYMBOLS, ".", ",", "?", "!", "'", LV_SYMBOL_BACKSPACE, "\n",
    KEY_LETTERS, " ", ".", LV_SYMBOL_OK, "",
};

// Widths: letters 2, shift / backspace 3, space 8, mode 3, OK 4.
#define W(n) ((lv_buttonmatrix_ctrl_t)(n))
#define DARK (LV_BUTTONMATRIX_CTRL_CHECKED)
static const lv_buttonmatrix_ctrl_t k_ctrl_letters[] = {
    W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2),
    W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2),
    W(3), W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(3),
    W(3), W(8), W(2), W(4) | DARK,
};
static const lv_buttonmatrix_ctrl_t k_ctrl_upper[] = {
    W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2),
    W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2),
    W(3) | DARK, W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(3),
    W(3), W(8), W(2), W(4) | DARK,
};
static const lv_buttonmatrix_ctrl_t k_ctrl_sym1[] = {
    W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2),
    W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2),
    W(3), W(2), W(2), W(2), W(2), W(2), W(3),
    W(3), W(8), W(2), W(4) | DARK,
};
static const lv_buttonmatrix_ctrl_t k_ctrl_sym2[] = {
    W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2),
    W(2), W(2), W(2), W(2), W(2), W(2), W(2),
    W(3), W(2), W(2), W(2), W(2), W(2), W(3),
    W(3), W(8), W(2), W(4) | DARK,
};

static struct {
    lv_obj_t *ta;
    lv_obj_t *keys;
    lv_obj_t *note;
    lv_obj_t *show_label;
    bool secret;
    bool shown;
    kb_page_t page;
    ui_text_submit_cb_t on_submit;
} s_entry;

static void set_page(kb_page_t page)
{
    static const char *const *const maps[] = {k_lower, k_upper, k_sym1, k_sym2};
    static const lv_buttonmatrix_ctrl_t *const ctrls[] = {k_ctrl_letters, k_ctrl_upper, k_ctrl_sym1,
                                                          k_ctrl_sym2};
    lv_buttonmatrix_set_map(s_entry.keys, (const char **)maps[page]);
    lv_buttonmatrix_set_ctrl_map(s_entry.keys, ctrls[page]);
    s_entry.page = page;
}

static void wipe_textarea(void)
{
    if (s_entry.ta == NULL) {
        return;
    }
    char *t = (char *)lv_textarea_get_text(s_entry.ta);
    if (t != NULL) {
        ui_secure_zero(t, strlen(t));
    }
    char *shown = lv_label_get_text(lv_textarea_get_label(s_entry.ta));
    if (shown != NULL) {
        ui_secure_zero(shown, strlen(shown));
    }
    lv_textarea_set_text(s_entry.ta, "");
}

void ui_text_entry_set_text(const char *text)
{
    if (s_entry.ta != NULL) lv_textarea_set_text(s_entry.ta, text);
}

void ui_text_entry_set_note(const char *note)
{
    if (s_entry.note != NULL) {
        lv_label_set_text(s_entry.note, note != NULL ? note : "");
    }
}

static void submit(void)
{
    const char *t = lv_textarea_get_text(s_entry.ta);
    if (t == NULL || t[0] == 0) {
        ui_text_entry_set_note("Type something first");
        return;
    }
    char copy[TEXT_MAX + 1];
    snprintf(copy, sizeof(copy), "%s", t);
    wipe_textarea();
    if (s_entry.on_submit != NULL) {
        s_entry.on_submit(copy);  // may change screens
    }
    ui_secure_zero(copy, sizeof(copy));
}

static void key_event(lv_event_t *e)
{
    lv_obj_t *keys = lv_event_get_target_obj(e);
    const uint32_t id = lv_buttonmatrix_get_selected_button(keys);
    if (id == LV_BUTTONMATRIX_BUTTON_NONE) {
        return;
    }
    const char *key = lv_buttonmatrix_get_button_text(keys, id);
    ui_text_entry_set_note("");
    if (strcmp(key, LV_SYMBOL_OK) == 0) {
        submit();
    } else if (strcmp(key, LV_SYMBOL_BACKSPACE) == 0) {
        lv_textarea_delete_char(s_entry.ta);
    } else if (strcmp(key, KEY_SHIFT) == 0) {
        set_page(s_entry.page == KB_LOWER ? KB_UPPER : KB_LOWER);
    } else if (strcmp(key, KEY_LETTERS) == 0) {
        set_page(KB_LOWER);
    } else if (strcmp(key, KEY_SYMBOLS) == 0) {
        set_page(KB_SYM1);
    } else if (strcmp(key, KEY_SYMBOLS2) == 0) {
        set_page(KB_SYM2);
    } else {
        lv_textarea_add_text(s_entry.ta, key);
    }
}

static void show_event(lv_event_t *e)
{
    (void)e;
    s_entry.shown = !s_entry.shown;
    lv_textarea_set_password_mode(s_entry.ta, !s_entry.shown);
    lv_label_set_text(s_entry.show_label, s_entry.shown ? "Hide" : "Show");
}

static void clear_event(lv_event_t *e)
{
    (void)e;
    if (s_entry.ta != NULL) lv_textarea_set_text(s_entry.ta, "");
    ui_text_entry_set_note("");
}

static void entry_deleted(lv_event_t *e)
{
    (void)e;
    wipe_textarea();
    s_entry.ta = NULL;
    s_entry.note = NULL;
    s_entry.keys = NULL;
}

void ui_text_entry_show(const char *title, const char *prompt, bool secret, ui_text_submit_cb_t on_submit,
                        ui_button_cb_t on_cancel)
{
    s_entry.on_submit = on_submit;
    s_entry.secret = secret;
    s_entry.shown = true;  // Shown until Hide (Tom, 2026-12-16).
    lv_coord_t top;
    lv_obj_t *scr = ui_new_screen(title, &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t h = lv_display_get_vertical_resolution(NULL);
    const lv_coord_t pad = 16;

    // Landscape (Tom, 2026-12-16): a two-line box with Hide on its right,
    // the keyboard on the lower half. Portrait: a four-line box, Hide under it.
    const bool wide = ui_landscape();
    lv_obj_t *label = ui_text(scr, prompt, &lv_font_montserrat_20);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(label, w - 2 * pad);
    lv_obj_set_pos(label, pad, top + (wide ? 6 : 14));

    // The text box: wraps, so a long password is seen whole (Tom,
    // 2026-12-16: shown by default, typing blind is easy to get wrong).
    // Outlined, no blinking cursor (each blink would be a refresh).
    const lv_coord_t side_w = (secret || on_cancel != NULL) ? 110 : 0;
    const lv_coord_t box_y = top + (wide ? 58 : 96), box_h = wide ? 92 : 156, row_h = 56;
    // X empties the box (Tom, 2027-01-01). Not for a password: a stray tap would cost all of it.
    const lv_coord_t clear_w = secret ? 0 : 84, gap = 10;
    const lv_coord_t box_w = w - 2 * pad - (wide && side_w ? side_w + pad : 0) - (clear_w ? clear_w + gap : 0);
    if (clear_w) {
        lv_obj_t *clear = ui_tile(scr, LV_SYMBOL_CLOSE, &lv_font_montserrat_28, false, clear_event, NULL);
        lv_obj_set_size(clear, clear_w, box_h);
        lv_obj_set_pos(clear, pad + box_w + gap, box_y);
    }
    lv_obj_t *ta = lv_textarea_create(scr);
    lv_textarea_set_one_line(ta, false);
    lv_textarea_set_max_length(ta, TEXT_MAX);
    lv_textarea_set_password_mode(ta, false);
    lv_textarea_set_password_show_time(ta, 0);
    lv_obj_set_size(ta, box_w, box_h);
    lv_obj_set_pos(ta, pad, box_y);
    lv_obj_set_style_pad_all(ta, 10, 0);
    lv_obj_set_scrollbar_mode(ta, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_text_font(ta, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(ta, ui_grey(UI_BLACK), 0);
    lv_obj_set_style_bg_color(ta, ui_grey(UI_WHITE), 0);
    lv_obj_set_style_border_width(ta, 3, 0);
    lv_obj_set_style_border_color(ta, ui_grey(UI_BLACK), 0);
    lv_obj_set_style_radius(ta, 10, 0);
    lv_obj_set_style_anim_duration(ta, 0, LV_PART_CURSOR);
    lv_obj_set_style_border_color(ta, ui_grey(UI_BLACK), LV_PART_CURSOR);
    lv_obj_set_style_outline_width(ta, 0, LV_STATE_FOCUSED);
    lv_obj_set_style_border_color(ta, ui_grey(UI_BLACK), LV_STATE_FOCUSED);
    lv_obj_add_state(ta, LV_STATE_FOCUSED);  // Shows the cursor.
    s_entry.ta = ta;
    ui_ref(&s_entry.ta);

    // Hide / Show and Back: right of the box (landscape, stacked when both),
    // or in the row under it (portrait: Back left, Hide right).
    const lv_coord_t row_y = box_y + box_h + (wide ? 6 : 10);
    const bool both = secret && on_cancel != NULL;
    const lv_coord_t side_h = wide ? (both ? (box_h - 8) / 2 : box_h) : row_h;
    if (secret) {
        lv_obj_t *show = ui_tile(scr, "Hide", &lv_font_montserrat_20, false, show_event, NULL);
        lv_obj_set_size(show, side_w, side_h);
        lv_obj_set_pos(show, w - pad - side_w, wide ? box_y : row_y);
        s_entry.show_label = lv_obj_get_child(show, 0);
    }
    const lv_coord_t back_w = !wide && on_cancel != NULL ? 120 : 0;
    if (on_cancel != NULL) {
        lv_obj_t *back = ui_tile(scr, "Back", &lv_font_montserrat_20, false, ui_call_user_cb, (void *)on_cancel);
        lv_obj_set_size(back, wide ? side_w : back_w, side_h);
        if (wide) {
            lv_obj_set_pos(back, w - pad - side_w, box_y + (both ? side_h + 8 : 0));
        } else {
            lv_obj_set_pos(back, pad, row_y);
        }
    }

    s_entry.note = ui_text(scr, "", &lv_font_montserrat_20);
    ui_ref(&s_entry.note);
    lv_label_set_long_mode(s_entry.note, LV_LABEL_LONG_MODE_WRAP);
    const lv_coord_t note_x = pad + (back_w ? back_w + pad : 0);
    lv_obj_set_width(s_entry.note, wide ? box_w : w - note_x - pad - (secret ? side_w + pad : 0));
    lv_obj_set_pos(s_entry.note, note_x, row_y + 2);

    // Keyboard: the lower part of the screen, under a dark grey band.
    const lv_coord_t kb_h = wide ? 220 : 400;
    const lv_coord_t kb_y = h - kb_h;
    ui_box(scr, 0, kb_y - 12, w, 12, UI_DARK_GREY, 0);
    lv_obj_t *keys = lv_buttonmatrix_create(scr);
    lv_obj_set_pos(keys, 0, kb_y);
    lv_obj_set_size(keys, w, kb_h);
    ui_style_keys(keys, &lv_font_montserrat_28, wide ? 5 : 6, 8);
    lv_obj_set_style_pad_all(keys, wide ? 6 : 8, 0);
    lv_obj_set_style_border_width(keys, 2, LV_PART_ITEMS);
    s_entry.keys = keys;
    set_page(KB_LOWER);
    lv_obj_add_event_cb(keys, key_event, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(scr, entry_deleted, LV_EVENT_DELETE, NULL);
    ui_show(scr);
}

// ----------------------------------------------------------- busy page -----

void ui_busy_screen_show(const char *title, const char *body)
{
    lv_coord_t top;
    lv_obj_t *scr = ui_new_screen(title, &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t h = lv_display_get_vertical_resolution(NULL);
    // An hourglass made of two black triangles would need canvas drawing;
    // three big dots say "working" just as well on e-paper.
    for (int i = 0; i < 3; i++) {
        ui_box(scr, w / 2 - 70 + i * 50, h / 2 - (ui_landscape() ? 70 : 100), 40, 40, UI_BLACK, LV_RADIUS_CIRCLE);
    }
    lv_obj_t *label = ui_text(scr, body, &lv_font_montserrat_28);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(label, w - 48);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, h / 2 - 20);
    ui_show(scr);
}

// ------------------------------------------------------ passwords page -----

#define PW_PER_PAGE 6
#define PW_COLS     2
#define PW_TILE_H   116
#define PW_GAP      10

static struct {
    ui_passwords_t list;
    size_t page;
    bool picking;  // Favorite was tapped: the next one tapped is changed, not opened
    lv_obj_t *note;
} s_pw;

static void pw_build(void);

static void pw_rebuild(void)
{
    pw_build();
    ui_display_quick_page();
}

static void pw_page_event(lv_event_t *e)
{
    const int step = (int)(intptr_t)lv_event_get_user_data(e);
    const size_t pages = (s_pw.list.count + PW_PER_PAGE - 1) / PW_PER_PAGE;
    if (pages < 2) return;
    s_pw.page = (s_pw.page + pages + (size_t)(step + (int)pages)) % pages;
    pw_rebuild();
}

static void pw_event(lv_event_t *e)
{
    const size_t at = (size_t)(uintptr_t)lv_event_get_user_data(e);
    if (s_pw.picking || ui_display_held()) s_pw.list.on_favorite(at);
    else s_pw.list.on_open(at);
}

static void pw_pick_event(lv_event_t *e)
{
    (void)e;
    s_pw.picking = !s_pw.picking && s_pw.list.count > 0;
    pw_rebuild();
}

static bool pw_has_letter(int letter)
{
    for (size_t i = 0; i < s_pw.list.count; i++) {
        const char *title, *user;
        bool favorite;
        s_pw.list.item(i, &title, &user, &favorite);
        if (ui_first_letter(title) == letter) return true;
    }
    return false;
}

static void pw_to_letter(int letter)
{
    size_t at = s_pw.list.count;
    // Among the others first; a favorite only if there is no other.
    for (size_t i = s_pw.list.count; i-- > 0;) {
        const char *title, *user;
        bool favorite;
        s_pw.list.item(i, &title, &user, &favorite);
        if (ui_first_letter(title) == letter && (!favorite || at == s_pw.list.count)) at = i;
    }
    if (at < s_pw.list.count) s_pw.page = at / PW_PER_PAGE;
    pw_rebuild();
}

static void pw_letters_event(lv_event_t *e)
{
    (void)e;
    if (s_pw.list.count > 0) ui_letters_show(pw_has_letter, pw_to_letter, pw_rebuild);
}

void ui_passwords_screen_set_note(const char *note)
{
    if (s_pw.note != NULL) lv_label_set_text(s_pw.note, note != NULL ? note : "");
}

static void pw_build(void)
{
    static const lv_font_t *const title_fonts[] = {&lv_font_montserrat_48, &lv_font_montserrat_40, &lv_font_montserrat_34};
    static const lv_font_t *const user_fonts[] = {&lv_font_montserrat_34, &lv_font_montserrat_28};
    lv_obj_t *scr = ui_grid_screen();
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t tw = (w - 2 * UI_GRID_X - (PW_COLS - 1) * PW_GAP) / PW_COLS;
    for (size_t k = 0; k < PW_PER_PAGE; k++) {
        const size_t i = s_pw.page * PW_PER_PAGE + k;
        if (i >= s_pw.list.count) break;
        const char *title = "", *user = "";
        bool favorite = false;
        s_pw.list.item(i, &title, &user, &favorite);
        const lv_coord_t x = UI_GRID_X + (lv_coord_t)k % PW_COLS * (tw + PW_GAP);
        const lv_coord_t y = UI_GRID_Y + (lv_coord_t)k / PW_COLS * (PW_TILE_H + PW_GAP), in = favorite ? 46 : 16;
        lv_obj_t *key = ui_tile(scr, "", &lv_font_montserrat_20, false, pw_event, (void *)(uintptr_t)i);
        lv_obj_set_size(key, tw, PW_TILE_H);
        lv_obj_set_pos(key, x, y);
        const lv_coord_t middle = y + (user[0] ? 38 : PW_TILE_H / 2);
        if (favorite) ui_star(scr, x + 28, middle + 1);
        lv_obj_t *line = ui_fit_line(scr, title[0] ? title : "(no title)", tw - in - 12, title_fonts, 3);
        lv_obj_set_pos(line, x + in, middle - lv_obj_get_style_height(line, 0) / 2);
        if (user[0]) {
            line = ui_fit_line(scr, user, tw - 28, user_fonts, 2);
            lv_obj_set_pos(line, x + 16, y + 86 - lv_obj_get_style_height(line, 0) / 2);
        }
    }
    if (s_pw.list.count == 0) {
        lv_obj_t *none = ui_text(scr, "The vault has no passwords yet.\n\nAdd some in KeePass, save the file and send it to the "
                                      "Sticky from the web page.", &lv_font_montserrat_28);
        lv_label_set_long_mode(none, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(none, w - 2 * UI_GRID_X);
        lv_obj_set_pos(none, UI_GRID_X, 40);
    }
    const lv_coord_t end = UI_GRID_Y + 3 * PW_TILE_H + 2 * PW_GAP;
    s_pw.note = ui_text(scr, s_pw.picking ? "Tap a password to make it a favorite, or a favorite to remove it" : "",
                        &lv_font_montserrat_20);
    lv_obj_set_width(s_pw.note, w - 2 * UI_GRID_X);
    lv_obj_set_style_text_align(s_pw.note, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_pw.note, UI_GRID_X, end + 4);
    ui_ref(&s_pw.note);
    const ui_grid_key_t keys[] = {
        {LV_SYMBOL_LEFT, UI_HOUSE_W, pw_page_event, (void *)(intptr_t)-1, false},
        {LV_SYMBOL_HOME, UI_HOUSE_W, ui_call_user_cb, (void *)s_pw.list.on_back, false},
        {"A-Z", 227, pw_letters_event, NULL, false},
        {"Favorite", 227, pw_pick_event, NULL, s_pw.picking},
        {LV_SYMBOL_RIGHT, UI_HOUSE_W, pw_page_event, (void *)(intptr_t)1, false},
    };
    ui_grid_keys(scr, keys, 5);
    ui_show(scr);
    ui_display_hold_above(s_pw.list.count > 0 ? end : 0);
}

void ui_passwords_screen_show(const ui_passwords_t *list, size_t start)
{
    s_pw.list = *list;
    s_pw.page = start < list->count ? start / PW_PER_PAGE : 0;
    s_pw.picking = false;
    pw_build();
}

// ---------------------------------------------------------- entry page -----

// The biggest of `fonts` (biggest first) in which `text` fits w x h.
static const lv_font_t *fit_font(const char *text, lv_coord_t w, lv_coord_t h, const lv_font_t *const *fonts,
                                 size_t count)
{
    for (size_t i = 0; i < count; i++) {
        lv_point_t size;
        lv_text_get_size(&size, text, fonts[i], 0, 0, w, LV_TEXT_FLAG_NONE);
        if (size.y <= h) return fonts[i];
    }
    return fonts[count - 1];
}

static struct {
    lv_coord_t password_y, body_y;  // the password's place; where a long one may start
    lv_obj_t *password;
    lv_obj_t *show_label;
    lv_obj_t *note;
    const char *secret;
    bool shown;
} s_view;

#define HIDDEN_DOTS "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2"

static void wipe_password_label(void)
{
    if (s_view.password != NULL) {
        char *t = lv_label_get_text(s_view.password);
        if (t != NULL) {
            ui_secure_zero(t, strlen(t));
        }
    }
}

static void view_show_event(lv_event_t *e)
{
    (void)e;
    s_view.shown = !s_view.shown;
    wipe_password_label();
    if (s_view.password == NULL) return;
    // One that needs more than its one line covers the other fields (white
    // behind it) for as long as it is shown.
    static const lv_font_t *const fonts[] = {&lv_font_montserrat_28, &lv_font_montserrat_20};
    lv_obj_t *label = s_view.password;
    const lv_coord_t w = lv_obj_get_width(label);
    const bool big = s_view.shown && fit_font(s_view.secret, w, lv_font_get_line_height(fonts[0]), fonts, 2) != fonts[0];
    const lv_coord_t room = ui_landscape() ? lv_display_get_vertical_resolution(NULL) - s_view.body_y - 16
                                           : lv_display_get_vertical_resolution(NULL) / 2 - s_view.body_y;
    lv_obj_set_style_text_font(label, big ? fit_font(s_view.secret, w, room, fonts, 2) : fonts[0], 0);
    lv_obj_set_style_bg_color(label, ui_grey(UI_WHITE), 0);
    lv_obj_set_style_bg_opa(label, big ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_y(label, big ? s_view.body_y : s_view.password_y);
    lv_obj_set_height(label, big ? room : LV_SIZE_CONTENT);
    if (big) lv_obj_move_foreground(label);
    lv_label_set_text(label, s_view.shown ? s_view.secret : HIDDEN_DOTS);
    lv_label_set_text(s_view.show_label, s_view.shown ? "Hide\nPassword" : "Show\nPassword");
}

void ui_entry_screen_set_note(const char *note)
{
    if (s_view.note != NULL) {
        lv_label_set_text(s_view.note, note != NULL ? note : "");
    }
}

static void view_deleted(lv_event_t *e)
{
    (void)e;
    wipe_password_label();
    s_view.note = NULL;
    s_view.password = NULL;
    s_view.secret = NULL;
}

typedef struct {
    const char *label;
    lv_event_cb_t cb;
    void *user;
    bool filled;
} entry_key_t;

// A labelled value at (x, y), `width` wide; returns the y under it.
static lv_coord_t field(lv_obj_t *scr, lv_coord_t x, lv_coord_t y, lv_coord_t width, const char *name,
                        const char *value, lv_obj_t **value_out)
{
    lv_obj_t *n = ui_text(scr, name, &lv_font_montserrat_20);
    lv_obj_set_pos(n, x, y);
    lv_obj_t *v = ui_text(scr, value, &lv_font_montserrat_28);
    lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(v, width);
    lv_obj_set_pos(v, x, y + 26);
    if (value_out != NULL) {
        *value_out = v;
    }
    lv_obj_update_layout(v);
    return y + 26 + lv_obj_get_height(v) + 22;
}

void ui_entry_screen_show(const ui_entry_view_t *entry, const ui_entry_actions_t *actions)
{
    s_view.secret = entry->password;
    s_view.shown = false;
    lv_coord_t top;
    lv_obj_t *scr = ui_new_screen("Password", &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const bool wide = ui_landscape();
    const lv_coord_t pad = wide ? 16 : 24;

    // Tom, 2026-12-16 (hardware test): the keys must be big for quick taps
    // - twice the height, bigger names, no "Type" in them. Landscape: the
    // entry on the left, a 2 x 3 grid of keys on the right. Portrait: the
    // entry on top, the grid along the bottom.
    const lv_coord_t h = lv_display_get_vertical_resolution(NULL);
    const lv_coord_t gap = 12;
    const lv_coord_t grid_w = wide ? (w - 2 * pad) / 2 : w - 2 * pad;
    const lv_coord_t grid_x = wide ? w - pad - grid_w : pad;
    const lv_coord_t key_h = wide ? (h - top - 2 * pad - 2 * gap) / 3 : 110;
    const lv_coord_t grid_y = wide ? top + pad : h - pad - 3 * key_h - 2 * gap;
    const lv_coord_t col_w = wide ? grid_x - 2 * pad : w - 2 * pad;

    lv_obj_t *title = ui_text(scr, entry->title[0] ? entry->title : "(no title)", &lv_font_montserrat_28);
    lv_label_set_long_mode(title, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(title, col_w);
    lv_obj_set_pos(title, pad, top + 12);
    lv_obj_update_layout(title);
    lv_coord_t y = top + 12 + lv_obj_get_height(title) + 10;
    ui_box(scr, pad, y, col_w, 8, UI_LIGHT_GREY, 0);
    y += 22;
    s_view.body_y = y;

    const char *password = entry->password[0] ? HIDDEN_DOTS : "(none)";
    s_view.password_y = y + 26;
    y = field(scr, pad, y, col_w, "Password", password, &s_view.password);
    if (entry->username[0]) y = field(scr, pad, y, col_w, "Username", entry->username, NULL);
    if (entry->url[0] && (wide || y < grid_y - 60)) y = field(scr, pad, y, col_w, "Website", entry->url, NULL);
    if (entry->group[0] && (wide || y < grid_y - 60)) y = field(scr, pad, y, col_w, "Group", entry->group, NULL);
    if (!entry->password[0]) s_view.password = NULL;
    ui_ref(&s_view.password);

    // [Login] [Username] / [Password] [Show Password] / [QR Code] [Back]
    entry_key_t keys[6];
    size_t n = 0;
    if (actions->type_login) keys[n++] = (entry_key_t){"Login", ui_call_user_cb, (void *)actions->type_login, false};
    if (actions->type_username && entry->username[0]) {
        keys[n++] = (entry_key_t){"Username", ui_call_user_cb, (void *)actions->type_username, false};
    }
    if (actions->type_password && entry->password[0]) {
        keys[n++] = (entry_key_t){"Password", ui_call_user_cb, (void *)actions->type_password, false};
    }
    if (entry->password[0]) keys[n++] = (entry_key_t){"Show\nPassword", view_show_event, NULL, false};
    if (actions->show_qr && entry->password[0]) {
        keys[n++] = (entry_key_t){"QR Code", ui_call_user_cb, (void *)actions->show_qr, false};
    }
    // Back always in the bottom right corner.
    const size_t back_slot = 5;
    const lv_coord_t key_w = (grid_w - gap) / 2;
    for (size_t k = 0; k <= n; k++) {
        const bool back = k == n;
        const size_t slot = back ? back_slot : k;
        const entry_key_t key_def = back ? (entry_key_t){"Back", ui_call_user_cb, (void *)actions->on_back, true}
                                         : keys[k];
        lv_obj_t *key = ui_tile(scr, key_def.label, &lv_font_montserrat_28, key_def.filled, key_def.cb, key_def.user);
        lv_obj_set_size(key, key_w, key_h);
        lv_obj_set_pos(key, grid_x + (lv_coord_t)(slot % 2) * (key_w + gap),
                       grid_y + (lv_coord_t)(slot / 2) * (key_h + gap));
        if (key_def.cb == view_show_event) s_view.show_label = lv_obj_get_child(key, 0);
    }
    s_view.note = ui_bar_note(scr);
    ui_ref(&s_view.note);

    lv_obj_add_event_cb(scr, view_deleted, LV_EVENT_DELETE, NULL);
    ui_show(scr);
}

// ------------------------------------------------------------- a menu -----

static ui_index_cb_t s_choice_pick;

static void choice_event(lv_event_t *e)
{
    if (s_choice_pick != NULL) s_choice_pick((size_t)(intptr_t)lv_event_get_user_data(e));
}

void ui_choice_screen_show(const char *title, const char *const *labels, size_t count, size_t selected,
                           ui_index_cb_t on_pick, ui_button_cb_t on_back)
{
    s_choice_pick = on_pick;
    lv_coord_t top;
    lv_obj_t *scr = ui_new_screen(title, &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t h = lv_display_get_vertical_resolution(NULL);
    const lv_coord_t pad = 16, gap = 12, back_h = ui_landscape() ? 72 : 88;
    // Up to four: full-width keys, room for a few words.
    const bool few = count <= 4;
    const lv_coord_t cols = few ? 1 : ui_landscape() ? 4 : 3, rows = count == 4 || !(few || ui_landscape()) ? 4 : 3;
    const lv_coord_t key_w = (w - 2 * pad - (cols - 1) * gap) / cols;
    const lv_coord_t key_h = (h - top - 2 * pad - back_h - rows * gap) / rows;
    for (size_t i = 0; i < count && i < (size_t)(cols * rows); i++) {
        lv_obj_t *key = ui_tile(scr, labels[i], &lv_font_montserrat_28, i == selected, choice_event,
                                (void *)(intptr_t)i);
        lv_obj_set_size(key, key_w, key_h);
        lv_obj_set_pos(key, pad + (lv_coord_t)i % cols * (key_w + gap),
                       top + pad + (lv_coord_t)i / cols * (key_h + gap));
    }
    if (ui_is_home(on_back)) {
        ui_house_key(scr, on_back, pad, back_h, pad);
    } else {
        lv_obj_t *back = ui_tile(scr, "Back", &lv_font_montserrat_28, true, ui_call_user_cb, (void *)on_back);
        lv_obj_set_size(back, w - 2 * pad, back_h);
        lv_obj_align(back, LV_ALIGN_BOTTOM_MID, 0, -pad);
    }
    ui_show(scr);
}

// ------------------------------------------------------ generator page -----
// A new random password in big type (made by the app), with keys:
// [New One] [Length N] [Type It] [Home]. The label holding it is wiped when
// it changes and when the page goes.

static struct {
    lv_obj_t *text;
    lv_obj_t *length;
    lv_obj_t *note;
    lv_coord_t text_w, text_h;  // room for the password
} s_gen;

// Long ones in smaller type, so the whole password is always seen.
static const lv_font_t *gen_font(const char *password)
{
    static const lv_font_t *const fonts[] = {&lv_font_montserrat_48, &lv_font_montserrat_28, &lv_font_montserrat_20};
    return fit_font(password, s_gen.text_w, s_gen.text_h, fonts, 3);
}

static void gen_wipe_label(void)
{
    if (s_gen.text != NULL) {
        char *t = lv_label_get_text(s_gen.text);
        if (t != NULL) ui_secure_zero(t, strlen(t));
    }
}

static void gen_deleted(lv_event_t *e)
{
    (void)e;
    gen_wipe_label();
    s_gen.text = NULL;
    s_gen.note = NULL;
}

void ui_generator_screen_update(const char *password, const char *length_label)
{
    if (s_gen.text == NULL) return;
    gen_wipe_label();
    lv_obj_set_style_text_font(s_gen.text, gen_font(password), 0);
    lv_label_set_text(s_gen.text, password);
    lv_label_set_text(s_gen.length, length_label);
    lv_label_set_text(s_gen.note, "");
}

void ui_generator_screen_set_note(const char *note)
{
    if (s_gen.note != NULL) lv_label_set_text(s_gen.note, note ? note : "");
}

void ui_generator_screen_show(const char *password, const char *length_label, const ui_generator_actions_t *actions)
{
    lv_coord_t top;
    lv_obj_t *scr = ui_new_screen("New Password", &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t h = lv_display_get_vertical_resolution(NULL);
    const bool wide = ui_landscape();
    const lv_coord_t pad = 16, gap = 12, key_h = wide ? 72 : 88;

    lv_obj_t *hint = ui_text(scr, "Made with the Sticky's hardware random generator. Type it into the "
                                  "website's form, and save it in KeePass too.",
                             &lv_font_montserrat_20);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(hint, w - 2 * pad);
    lv_obj_set_pos(hint, pad, top + 12);

    // The password in a black frame, big and wrapping.
    const lv_coord_t box_y = top + (wide ? 80 : 110);
    const lv_coord_t keys_top = h - pad - (wide ? key_h : 2 * key_h + gap);
    const lv_coord_t box_h = keys_top - gap - box_y;
    lv_obj_t *frame = ui_box(scr, pad, box_y, w - 2 * pad, box_h, UI_BLACK, 16);
    lv_obj_t *inner = ui_box(frame, 4, 4, w - 2 * pad - 8, box_h - 8, UI_WHITE, 12);
    lv_obj_set_clickable(frame, false);
    lv_obj_set_clickable(inner, false);
    s_gen.text_w = w - 2 * pad - 40;
    s_gen.text_h = box_h - 8 - 12;
    s_gen.text = ui_text(inner, password, gen_font(password));
    ui_ref(&s_gen.text);
    lv_label_set_long_mode(s_gen.text, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_gen.text, s_gen.text_w);
    lv_obj_set_style_text_align(s_gen.text, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(s_gen.text);

    const struct {
        const char *label;
        ui_button_cb_t cb;
    } keys[3] = {{"New One", actions->regenerate}, {length_label, actions->choose_length}, {"Type It", actions->type}};
    ui_house_key(scr, actions->on_back, pad, key_h, pad);
    // Landscape: beside the house. Portrait: Type It beside it, the others above.
    const lv_coord_t right = pad + UI_HOUSE_W + gap;
    const lv_coord_t key_w = wide ? (w - right - pad - 2 * gap) / 3 : (w - 2 * pad - gap) / 2;
    for (lv_coord_t k = 0; k < 3; k++) {
        lv_obj_t *key = ui_tile(scr, keys[k].label, &lv_font_montserrat_28, false, ui_call_user_cb, (void *)keys[k].cb);
        const bool low = !wide && k == 2;
        lv_obj_set_size(key, low ? w - right - pad : key_w, key_h);
        lv_obj_set_pos(key, wide ? right + k * (key_w + gap) : low ? right : pad + k * (key_w + gap),
                       low ? keys_top + key_h + gap : keys_top);
        if (k == 1) s_gen.length = lv_obj_get_child(key, 0);
    }
    s_gen.note = ui_bar_note(scr);
    ui_ref(&s_gen.note);
    lv_obj_add_event_cb(scr, gen_deleted, LV_EVENT_DELETE, NULL);
    ui_show(scr);
}

// ------------------------------------------------------ emergency QR -------
// The QR code is drawn into our own L8 canvas buffer (never LVGL's
// lv_qrcode, which keeps a plain copy of the data and frees it unzeroed);
// the encoder's buffers are on the stack and zeroed. The page closes itself
// after UI_QR_SECONDS so the code doesn't stay on the e-paper.

#define QR_MAX_VERSION 10  // 57 modules: up to ~210 characters at ECC M.

static struct {
    lv_obj_t *screen;
    lv_obj_t *canvas;
    uint8_t *pixels;
    size_t pixels_len;
    lv_timer_t *timer;
    ui_button_cb_t on_close;
} s_qr;

static void qr_deleted(lv_event_t *e)
{
    if (lv_event_get_current_target(e) != s_qr.screen) return;
    s_qr.screen = NULL;
    if (s_qr.timer != NULL) {
        lv_timer_delete(s_qr.timer);
        s_qr.timer = NULL;
    }
    if (s_qr.pixels != NULL) {
        ui_secure_zero(s_qr.pixels, s_qr.pixels_len);
        lv_free(s_qr.pixels);
        s_qr.pixels = NULL;
    }
    s_qr.canvas = NULL;
}

static void qr_timeout(lv_timer_t *t)
{
    // Delete the one-shot timer first: on_close replaces this page, whose
    // delete handler would otherwise delete it again.
    lv_timer_delete(t);
    s_qr.timer = NULL;
    if (s_qr.on_close) s_qr.on_close();
}

bool ui_qr_screen_show(const char *title, const char *caption, const char *payload, ui_button_cb_t on_close)
{
    uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_MAX_VERSION)];
    uint8_t temp[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_MAX_VERSION)];
    const bool ok = qrcodegen_encodeText(payload, temp, qr, qrcodegen_Ecc_MEDIUM, 1, QR_MAX_VERSION,
                                         qrcodegen_Mask_AUTO, true);
    ui_secure_zero(temp, sizeof(temp));
    if (!ok) {
        ui_secure_zero(qr, sizeof(qr));
        return false;
    }

    lv_coord_t top;
    lv_obj_t *scr = ui_new_screen("QR Code", &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t h = lv_display_get_vertical_resolution(NULL);
    const bool wide = ui_landscape();
    const lv_coord_t pad = 16, key_h = wide ? 72 : 88;

    // Landscape: the code as big as fits on the left, text and Close on
    // the right. Portrait: the code on top, text and Close below.
    const lv_coord_t room = wide ? h - top - 2 * pad : w - 2 * pad;
    const int modules = qrcodegen_getSize(qr) + 8;  // 4-module quiet zone each side
    const int scale = room / modules;
    const lv_coord_t side = (lv_coord_t)(scale * modules);
    s_qr.pixels_len = (size_t)side * (size_t)side;
    s_qr.pixels = lv_malloc(s_qr.pixels_len);
    if (s_qr.pixels == NULL || scale < 2) {
        if (s_qr.pixels != NULL) lv_free(s_qr.pixels);
        s_qr.pixels = NULL;
        ui_secure_zero(qr, sizeof(qr));
        lv_obj_delete(scr);
        return false;
    }
    for (lv_coord_t y = 0; y < side; y++) {
        const int my = y / scale - 4;
        for (lv_coord_t x = 0; x < side; x++) {
            const int mx = x / scale - 4;
            s_qr.pixels[(size_t)y * (size_t)side + (size_t)x] = qrcodegen_getModule(qr, mx, my) ? 0x00 : 0xFF;
        }
    }
    ui_secure_zero(qr, sizeof(qr));

    s_qr.canvas = lv_canvas_create(scr);
    lv_canvas_set_buffer(s_qr.canvas, s_qr.pixels, side, side, LV_COLOR_FORMAT_L8);
    const lv_coord_t qr_x = wide ? pad : (w - side) / 2, qr_y = top + pad;
    lv_obj_set_pos(s_qr.canvas, qr_x, qr_y);

    const lv_coord_t text_x = wide ? qr_x + side + 2 * pad : pad;
    const lv_coord_t text_w = w - text_x - pad;
    lv_coord_t y = wide ? top + pad + 8 : qr_y + side + pad;
    lv_obj_t *heading = ui_text(scr, title, &lv_font_montserrat_28);
    lv_label_set_long_mode(heading, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(heading, text_w);
    lv_obj_set_pos(heading, text_x, y);
    lv_obj_update_layout(heading);
    y += lv_obj_get_height(heading) + 12;
    char closes[224];
    snprintf(closes, sizeof(closes), "%s\n\nCloses by itself in %d seconds.", caption, UI_QR_SECONDS);
    lv_obj_t *body = ui_text(scr, closes, &lv_font_montserrat_20);
    lv_label_set_long_mode(body, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(body, text_w);
    lv_obj_set_pos(body, text_x, y);

    lv_obj_t *key = ui_tile(scr, "Close", &lv_font_montserrat_28, true, ui_call_user_cb, (void *)on_close);
    lv_obj_set_size(key, wide ? text_w : w - 2 * pad, key_h);
    lv_obj_set_pos(key, text_x, h - pad - key_h);

    s_qr.on_close = on_close;
    s_qr.screen = scr;
    s_qr.timer = lv_timer_create(qr_timeout, UI_QR_SECONDS * 1000, NULL);
    lv_obj_add_event_cb(scr, qr_deleted, LV_EVENT_DELETE, NULL);
    ui_show(scr);
    return true;
}

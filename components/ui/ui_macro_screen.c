// Sticky Vault - the Macro Pad: a grid of big keys (4 x 3 in landscape,
// 3 x 4 in portrait), < > pages for more. A tap sends that key's macro
// (the app does the typing); the result shows in the title bar.
#include <stdio.h>

#include "ui_internal.h"
#include "ui_theme.h"

static struct {
    const char *const *labels;
    size_t count;
    size_t page;
    ui_index_cb_t on_press;
    ui_button_cb_t on_back;
    lv_obj_t *note;
    char first_note[64];
} s_mp;

static size_t per_page(void) { return 12; }

static size_t pages(void)
{
    return s_mp.count == 0 ? 1 : (s_mp.count + per_page() - 1) / per_page();
}

static void build(void);

static void page_event(lv_event_t *e)
{
    const int step = (int)(intptr_t)lv_event_get_user_data(e);
    const size_t n = pages();
    s_mp.page = (s_mp.page + n + (size_t)(step + (int)n)) % n;
    s_mp.first_note[0] = 0;
    build();
}

static void key_event(lv_event_t *e)
{
    ui_key_click();
    if (s_mp.on_press != NULL) s_mp.on_press((size_t)(intptr_t)lv_event_get_user_data(e));
}

void ui_macro_screen_set_note(const char *note)
{
    if (s_mp.note != NULL && lv_obj_is_valid(s_mp.note)) lv_label_set_text(s_mp.note, note != NULL ? note : "");
}

static void build(void)
{
    char title[32];
    const size_t n_pages = pages();
    if (n_pages > 1) {
        snprintf(title, sizeof title, "Macro Pad  %u/%u", (unsigned)(s_mp.page + 1), (unsigned)n_pages);
    } else {
        snprintf(title, sizeof title, "Macro Pad");
    }
    lv_coord_t top;
    lv_obj_t *scr = ui_new_screen(title, &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t h = lv_display_get_vertical_resolution(NULL);
    const bool wide = ui_landscape();
    const lv_coord_t pad = 16, gap = 12, bottom_h = (wide ? 72 : 96) + pad;
    const lv_coord_t cols = wide ? 4 : 3, rows = wide ? 3 : 4;
    const lv_coord_t key_w = (w - 2 * pad - (cols - 1) * gap) / cols;
    const lv_coord_t key_h = (h - top - pad - bottom_h - gap - (rows - 1) * gap) / rows;

    if (s_mp.count == 0) {
        lv_obj_t *t = ui_text(scr, "No macros: the macros file has none that work.", &lv_font_montserrat_28);
        lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(t, w - 2 * pad);
        lv_obj_set_pos(t, pad, top + 24);
    }
    for (size_t k = 0; k < per_page(); k++) {
        const size_t i = s_mp.page * per_page() + k;
        if (i >= s_mp.count) break;
        lv_obj_t *key = ui_tile(scr, s_mp.labels[i], &lv_font_montserrat_28, false, key_event, (void *)(intptr_t)i);
        lv_obj_set_size(key, key_w, key_h);
        lv_obj_set_pos(key, pad + (lv_coord_t)(k % (size_t)cols) * (key_w + gap),
                       top + pad + (lv_coord_t)(k / (size_t)cols) * (key_h + gap));
        lv_obj_t *label = lv_obj_get_child(key, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(label, key_w - 16);
        lv_obj_center(label);
    }
    s_mp.note = ui_bar_note(scr);
    if (s_mp.first_note[0]) lv_label_set_text(s_mp.note, s_mp.first_note);
    ui_bottom_row(scr, "Home", s_mp.on_back, page_event, n_pages > 1);
    ui_show(scr);
}

void ui_macro_screen_show(const char *const *labels, size_t count, ui_index_cb_t on_press, ui_button_cb_t on_back,
                          const char *note)
{
    s_mp.labels = labels;
    s_mp.count = count;
    s_mp.page = 0;
    s_mp.on_press = on_press;
    s_mp.on_back = on_back;
    snprintf(s_mp.first_note, sizeof s_mp.first_note, "%s", note != NULL ? note : "");
    build();
}

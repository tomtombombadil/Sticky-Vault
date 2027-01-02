// Sticky Vault - the Connections page: the saved devices, which one is typed
// to, three keys. It knows nothing about Bluetooth itself: the app fills a view
// twice a second and the page changes only what differs, so a still page is
// never refreshed.
#include <stdio.h>
#include <string.h>

#include "ui_internal.h"
#include "ui_theme.h"

#define POLL_MS 500

static struct {
    ui_bluetooth_actions_t actions;
    lv_obj_t *status;
    lv_obj_t *host_row[UI_BT_MAX_HOSTS];
    lv_obj_t *host_key[UI_BT_MAX_HOSTS];
    lv_obj_t *host_text[UI_BT_MAX_HOSTS];
    int drawn_chosen;
    lv_obj_t *key_label[UI_BT_KEYS];
    lv_obj_t *key_tile[UI_BT_KEYS];
    lv_timer_t *timer;
} s_bt;

static void set_text(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text) != 0) lv_label_set_text(label, text);
}

static void set_hidden(lv_obj_t *o, bool hidden)
{
    if (lv_obj_is_hidden(o) != hidden) lv_obj_set_hidden(o, hidden);
}

static void bt_update(lv_timer_t *timer)
{
    (void)timer;
    ui_bluetooth_view_t v = {.chosen = -1};
    if (s_bt.actions.view != NULL) s_bt.actions.view(&v);
    if (v.host_count > UI_BT_MAX_HOSTS) v.host_count = UI_BT_MAX_HOSTS;

    set_text(s_bt.status, v.status != NULL ? v.status : "");
    for (size_t i = 0; i < UI_BT_MAX_HOSTS; i++) {
        const bool shown = i < v.host_count;
        set_hidden(s_bt.host_row[i], !shown);
        if (!shown) continue;
        char text[96];
        const bool chosen = (int)i == v.chosen;
        // The second line only in landscape: portrait rows are one line high.
        snprintf(text, sizeof text, "%s%s%s", v.host[i] != NULL ? v.host[i] : "",
                 chosen ? (ui_landscape() ? "\n" : " - ") : "",
                 chosen && v.chosen_state != NULL ? v.chosen_state : "");
        set_text(s_bt.host_text[i], text);
        if (v.chosen != s_bt.drawn_chosen) {
            lv_obj_set_style_bg_color(s_bt.host_key[i], ui_grey(chosen ? UI_BLACK : UI_WHITE), 0);
            lv_obj_set_style_text_color(s_bt.host_text[i], ui_grey(chosen ? UI_WHITE : UI_BLACK), 0);
        }
    }
    s_bt.drawn_chosen = v.chosen;
    for (size_t k = 0; k < UI_BT_KEYS; k++) {
        set_hidden(s_bt.key_tile[k], v.key[k] == NULL);  // a NULL label = no key there
        set_text(s_bt.key_label[k], v.key[k] != NULL ? v.key[k] : "");
    }
}

static void bt_deleted(lv_event_t *e)
{
    if (s_bt.timer != NULL && lv_event_get_user_data(e) == s_bt.timer) {
        lv_timer_delete(s_bt.timer);
        s_bt.timer = NULL;
    }
}

static void choose_event(lv_event_t *e)
{
    if (s_bt.actions.choose != NULL) s_bt.actions.choose((size_t)(intptr_t)lv_event_get_user_data(e));
    bt_update(NULL);
}

static void edit_event(lv_event_t *e)
{
    if (s_bt.actions.edit != NULL) s_bt.actions.edit((size_t)(intptr_t)lv_event_get_user_data(e));
}

void ui_bluetooth_screen_show(const ui_bluetooth_actions_t *actions)
{
    s_bt.actions = *actions;
    s_bt.drawn_chosen = -1;
    lv_coord_t top;
    lv_obj_t *scr = ui_new_screen(actions->title, &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t h = lv_display_get_vertical_resolution(NULL);
    const bool wide = ui_landscape();
    const lv_coord_t pad = 16, gap = 12, key_h = wide ? 72 : 88;

    // The keys and Home along the bottom; portrait in two rows.
    const lv_coord_t rows = wide ? 1 : 2, per_row = wide ? UI_BT_KEYS + 1 : 2;
    const bool house = ui_is_home(actions->on_back);
    const lv_coord_t back_w = house ? UI_HOUSE_W : 130;  // at the left end; landscape only, else all alike
    const lv_coord_t key_w = wide ? (w - 2 * pad - back_w - UI_BT_KEYS * gap) / UI_BT_KEYS : (w - 2 * pad - gap) / 2;
    const lv_coord_t keys_top = h - pad - rows * key_h - (rows - 1) * gap;
    for (lv_coord_t k = 0; k <= UI_BT_KEYS; k++) {
        const bool back = k == UI_BT_KEYS;
        lv_obj_t *key = ui_tile(scr, back ? (house ? LV_SYMBOL_HOME : "Back") : "",
                                back ? &lv_font_montserrat_28 : &lv_font_montserrat_20, back && !house, ui_call_user_cb,
                                (void *)(back ? actions->on_back : actions->key[k]));
        lv_obj_set_size(key, wide && back ? back_w : key_w, key_h);
        if (wide) lv_obj_set_pos(key, back ? pad : pad + back_w + gap + k * (key_w + gap), keys_top);
        else lv_obj_set_pos(key, pad + (k % per_row) * (key_w + gap), keys_top + (k / per_row) * (key_h + gap));
        if (!back) {
            s_bt.key_tile[k] = key;
            s_bt.key_label[k] = lv_obj_get_child(key, 0);
        }
    }

    // What is going on, over the whole width: two lines (portrait four).
    const lv_coord_t status_h = wide ? 50 : 100;
    s_bt.status = ui_text(scr, "", &lv_font_montserrat_20);
    lv_label_set_long_mode(s_bt.status, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_bt.status, w - 2 * pad);
    lv_obj_set_pos(s_bt.status, pad, top + 10);

    // The saved devices: two columns of four (portrait one of eight).
    const lv_coord_t cols = wide ? 2 : 1, lines = UI_BT_MAX_HOSTS / cols, line_gap = wide ? 8 : 6;
    const lv_coord_t list_y = top + 10 + status_h + 4;
    const lv_coord_t row_w = (w - 2 * pad - (cols - 1) * 2 * gap) / cols;
    const lv_coord_t row_h = (keys_top - gap - list_y - (lines - 1) * line_gap) / lines;
    const lv_coord_t edit_w = 84, name_w = row_w - edit_w - 8;
    for (lv_coord_t i = 0; i < UI_BT_MAX_HOSTS; i++) {
        lv_obj_t *row = lv_obj_create(scr);
        lv_obj_remove_style_all(row);
        lv_obj_set_scrollable(row, false);
        lv_obj_set_pos(row, pad + (i / lines) * (row_w + 2 * gap), list_y + (i % lines) * (row_h + line_gap));
        lv_obj_set_size(row, row_w, row_h);
        s_bt.host_row[i] = row;
        lv_obj_t *name = ui_tile(row, "", &lv_font_montserrat_20, false, choose_event, (void *)(intptr_t)i);
        lv_obj_set_size(name, name_w, row_h);
        lv_obj_set_pos(name, 0, 0);
        lv_obj_set_style_pad_all(name, 0, 0);
        s_bt.host_key[i] = name;
        s_bt.host_text[i] = lv_obj_get_child(name, 0);
        lv_label_set_long_mode(s_bt.host_text[i], LV_LABEL_LONG_MODE_CLIP);
        lv_obj_set_width(s_bt.host_text[i], name_w - 24);
        lv_obj_t *edit = ui_tile(row, "Edit", &lv_font_montserrat_20, false, edit_event, (void *)(intptr_t)i);
        lv_obj_set_size(edit, edit_w, row_h);
        lv_obj_set_pos(edit, name_w + 8, 0);
        lv_obj_set_style_pad_all(edit, 0, 0);
    }

    if (s_bt.timer != NULL) {
        lv_timer_delete(s_bt.timer);
        s_bt.timer = NULL;
    }
    bt_update(NULL);
    s_bt.timer = lv_timer_create(bt_update, POLL_MS, NULL);
    lv_obj_add_event_cb(scr, bt_deleted, LV_EVENT_DELETE, s_bt.timer);
    ui_show(scr);
}

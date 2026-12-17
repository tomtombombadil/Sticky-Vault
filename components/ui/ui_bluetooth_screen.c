// Sticky Vault - the Bluetooth page: pairing (with the passkey in big
// digits), the saved computers, the keyboard layout and typing speed.
// It knows nothing about Bluetooth itself: the app fills a view twice a
// second and the page changes only the labels that differ, so a still page
// is never refreshed.
#include <stdio.h>
#include <string.h>

#include "ui_internal.h"
#include "ui_theme.h"

#define POLL_MS 500

static struct {
    ui_bluetooth_actions_t actions;
    lv_obj_t *status;
    lv_obj_t *passkey_box;
    lv_obj_t *passkey;
    lv_obj_t *hosts_heading;
    lv_obj_t *host_row[UI_BT_MAX_HOSTS];
    lv_obj_t *host_text[UI_BT_MAX_HOSTS];
    lv_obj_t *host_dot[UI_BT_MAX_HOSTS];
    lv_obj_t *pair_label;
    lv_obj_t *layout_label;
    lv_obj_t *speed_label;
    lv_obj_t *presence_label;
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
    ui_bluetooth_view_t v = {0};
    if (s_bt.actions.view != NULL) s_bt.actions.view(&v);
    if (v.host_count > UI_BT_MAX_HOSTS) v.host_count = UI_BT_MAX_HOSTS;

    set_text(s_bt.status, v.status != NULL ? v.status : "");
    set_hidden(s_bt.passkey_box, v.passkey == NULL);
    if (v.passkey != NULL) set_text(s_bt.passkey, v.passkey);

    set_text(s_bt.hosts_heading, v.host_count == 0 ? "No saved devices" : "Saved devices: tap one to name it");
    for (size_t i = 0; i < UI_BT_MAX_HOSTS; i++) {
        const bool shown = i < v.host_count;
        set_hidden(s_bt.host_row[i], !shown);
        if (!shown) continue;
        set_text(s_bt.host_text[i], v.host[i] != NULL ? v.host[i] : "");
        set_hidden(s_bt.host_dot[i], !v.host_connected[i]);
    }
    set_text(s_bt.pair_label, v.pairing ? "Stop\nPairing" : "Pair a\nComputer");
    char line[48];
    snprintf(line, sizeof line, "Keyboard\n%s", v.layout != NULL ? v.layout : "");
    set_text(s_bt.layout_label, line);
    set_text(s_bt.speed_label, v.slow ? "Typing\nSlow" : "Typing\nNormal");
    static const char *const presence[] = {"PIN Unlock\nAnywhere", "PIN Unlock\nNear Device",
                                           "Near Device\n+ Auto Lock"};
    set_text(s_bt.presence_label, presence[v.presence <= 2 ? v.presence : 0]);
}

static void bt_deleted(lv_event_t *e)
{
    if (s_bt.timer != NULL && lv_event_get_user_data(e) == s_bt.timer) {
        lv_timer_delete(s_bt.timer);
        s_bt.timer = NULL;
    }
}

static void rename_event(lv_event_t *e)
{
    if (s_bt.actions.rename != NULL) s_bt.actions.rename((size_t)(intptr_t)lv_event_get_user_data(e));
}

static void forget_event(lv_event_t *e)
{
    ui_key_click();
    if (s_bt.actions.forget != NULL) s_bt.actions.forget((size_t)(intptr_t)lv_event_get_user_data(e));
    bt_update(NULL);
}

static void action_event(lv_event_t *e)
{
    ui_button_cb_t cb = (ui_button_cb_t)lv_event_get_user_data(e);
    ui_key_click();
    if (cb != NULL) cb();
    // Back leaves the page (and deletes the labels): only update otherwise.
    if (cb != s_bt.actions.on_back && s_bt.status != NULL && lv_obj_is_valid(s_bt.status)) bt_update(NULL);
}

void ui_bluetooth_screen_show(const ui_bluetooth_actions_t *actions)
{
    s_bt.actions = *actions;
    lv_coord_t top;
    lv_obj_t *scr = ui_new_screen("Bluetooth", &top);
    const lv_coord_t w = lv_display_get_horizontal_resolution(NULL);
    const lv_coord_t h = lv_display_get_vertical_resolution(NULL);
    const bool wide = ui_landscape();
    const lv_coord_t pad = 16, gap = 12, key_h = wide ? 72 : 88;

    // Keys along the bottom: [Pair] [Keyboard] [Typing] [PIN Unlock] [Home];
    // portrait in two rows.
    const lv_coord_t rows = wide ? 1 : 2, per_row = wide ? 5 : 3;
    const lv_coord_t key_w = (w - 2 * pad - (per_row - 1) * gap) / per_row;
    const lv_coord_t keys_top = h - pad - rows * key_h - (rows - 1) * gap;
    struct {
        ui_button_cb_t cb;
        lv_obj_t **label;
        bool filled;
    } keys[5] = {
        {actions->pair, &s_bt.pair_label, false},
        {actions->next_layout, &s_bt.layout_label, false},
        {actions->toggle_speed, &s_bt.speed_label, false},
        {actions->toggle_presence, &s_bt.presence_label, false},
        {actions->on_back, NULL, true},
    };
    for (lv_coord_t k = 0; k < 5; k++) {
        lv_obj_t *key = ui_tile(scr, keys[k].filled ? "Home" : "", keys[k].filled ? &lv_font_montserrat_28
                                                                                  : &lv_font_montserrat_20,
                                keys[k].filled, action_event, (void *)keys[k].cb);
        lv_obj_set_size(key, key_w, key_h);
        lv_obj_set_pos(key, pad + (k % per_row) * (key_w + gap), keys_top + (k / per_row) * (key_h + gap));
        if (keys[k].label != NULL) *keys[k].label = lv_obj_get_child(key, 0);
    }

    // Left (portrait: top): what is going on, and the passkey while pairing.
    const lv_coord_t left_w = wide ? w / 2 - pad - 12 : w - 2 * pad;
    s_bt.status = ui_text(scr, "", &lv_font_montserrat_28);
    lv_label_set_long_mode(s_bt.status, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_bt.status, left_w);
    lv_obj_set_pos(s_bt.status, pad, top + 16);

    // The passkey: big black digits in a black frame, under the status.
    const lv_coord_t box_h = 96, box_y = wide ? keys_top - gap - 16 - box_h : top + 200;
    s_bt.passkey_box = ui_box(scr, pad, box_y, left_w, box_h, UI_BLACK, 16);
    lv_obj_t *inner = ui_box(s_bt.passkey_box, 4, 4, left_w - 8, box_h - 8, UI_WHITE, 12);
    lv_obj_set_clickable(inner, false);
    s_bt.passkey = ui_text(inner, "", &lv_font_montserrat_48);
    lv_obj_center(s_bt.passkey);

    // A light grey band between the two halves (separation only).
    if (wide) ui_box(scr, w / 2 - 4, top, 8, keys_top - gap - top, UI_LIGHT_GREY, 0);

    // Right (portrait: below): the saved computers, each with Forget.
    const lv_coord_t list_x = wide ? w / 2 + 16 : pad, list_w = wide ? w / 2 - 16 - pad : w - 2 * pad;
    const lv_coord_t list_y = wide ? top + 16 : box_y + box_h + 24;
    s_bt.hosts_heading = ui_text(scr, "", &lv_font_montserrat_20);
    lv_obj_set_pos(s_bt.hosts_heading, list_x, list_y);
    const lv_coord_t row_h = 84, forget_w = 120;
    for (size_t i = 0; i < UI_BT_MAX_HOSTS; i++) {
        lv_obj_t *row = lv_obj_create(scr);
        lv_obj_remove_style_all(row);
        lv_obj_set_scrollable(row, false);
        lv_obj_set_pos(row, list_x, list_y + 34 + (lv_coord_t)i * (row_h + 8));
        lv_obj_set_size(row, list_w, row_h);
        s_bt.host_row[i] = row;
        // A black dot = the computer connected now.
        s_bt.host_dot[i] = ui_box(row, 0, row_h / 2 - 9, 18, 18, UI_BLACK, LV_RADIUS_CIRCLE);
        // The name is an outlined key: a tap names the device.
        const lv_coord_t name_w = list_w - 30 - forget_w - gap;
        lv_obj_t *name = ui_tile(row, "", &lv_font_montserrat_20, false, rename_event, (void *)(intptr_t)i);
        lv_obj_set_size(name, name_w, row_h - 12);
        lv_obj_align(name, LV_ALIGN_LEFT_MID, 30, 0);
        s_bt.host_text[i] = lv_obj_get_child(name, 0);
        lv_label_set_long_mode(s_bt.host_text[i], LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_width(s_bt.host_text[i], name_w - 24);
        lv_obj_set_style_text_align(s_bt.host_text[i], LV_TEXT_ALIGN_LEFT, 0);
        lv_obj_align(s_bt.host_text[i], LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_t *forget = ui_tile(row, "Forget", &lv_font_montserrat_20, false, forget_event, (void *)(intptr_t)i);
        lv_obj_set_size(forget, forget_w, row_h - 12);
        lv_obj_align(forget, LV_ALIGN_RIGHT_MID, 0, 0);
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

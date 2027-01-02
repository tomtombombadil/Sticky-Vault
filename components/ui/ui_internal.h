// Sticky Vault - helpers shared by the screen files (not a public API).
#pragma once

#include <stdbool.h>

#include "lvgl.h"
#include "ui_screens.h"

#ifdef __cplusplus
extern "C" {
#endif

// A new white screen with a black title bar; *body_top = the bar's height.
// True when the screen is wider than tall (the Sticky is used in landscape).
bool ui_landscape(void);
lv_obj_t *ui_new_screen(const char *title, lv_coord_t *body_top);
// A black label.
lv_obj_t *ui_text(lv_obj_t *parent, const char *s, const lv_font_t *font);
// Loads `scr`, deletes the old screen, asks for a full refresh.
void ui_show(lv_obj_t *scr);
// Keeps *ref true: it turns NULL when the object it points to is deleted (and stays when
// a new page has put its own there). Never ask lv_obj_is_valid() about an object that may
// be gone: LVGL 9.6 follows its freed memory (a crash on the keypad page, 2027-01-01).
void ui_ref(lv_obj_t **ref);
// A big outlined button (`filled` = black with white text).
lv_obj_t *ui_tile(lv_obj_t *parent, const char *label, const lv_font_t *font, bool filled, lv_event_cb_t cb,
                  void *user);
// Event callback that calls the ui_button_cb_t in its user data.
void ui_call_user_cb(lv_event_t *e);
// A plain filled rectangle.
lv_obj_t *ui_box(lv_obj_t *parent, lv_coord_t x, lv_coord_t y, lv_coord_t w, lv_coord_t h, uint8_t grey,
                 lv_coord_t radius);
void ui_style_keys(lv_obj_t *keys, const lv_font_t *font, lv_coord_t pad, lv_coord_t radius);
// The number keypad (1-9, backspace, 0, OK) of the PIN and pairing pages;
// cb gets LV_EVENT_VALUE_CHANGED. Place and size it afterwards.
lv_obj_t *ui_keypad(lv_obj_t *scr, lv_event_cb_t cb);
void ui_key_click(void);
void ui_secure_zero(void *p, size_t n);
// The house key: home, on every page the same, at the left end of the bottom row (Tom, 2027-01-01).
#define UI_HOUSE_W 86
lv_obj_t *ui_house_key(lv_obj_t *scr, ui_button_cb_t on_home, lv_coord_t x, lv_coord_t h, lv_coord_t pad);
// The bottom row: the house, between < and > when `paged` (page_cb gets -1 / +1 as user data).
// A label at the right end of the title bar (white text), initially empty.
lv_obj_t *ui_bar_note(lv_obj_t *scr);
void ui_bottom_row(lv_obj_t *scr, ui_button_cb_t on_home, lv_event_cb_t page_cb, bool paged);

// ---- Pages without a title bar: 2FA codes, passwords ----
#define UI_GRID_X 16
#define UI_GRID_Y 10
#define UI_GRID_KEY_H 58  // the keys at the bottom
lv_obj_t *ui_grid_screen(void);
typedef struct { const char *text; lv_coord_t w; lv_event_cb_t cb; void *user; bool filled; } ui_grid_key_t;
void ui_grid_keys(lv_obj_t *scr, const ui_grid_key_t *keys, size_t n);  // spread over the width
// One line, in the first of the fonts it fits in, else cut off.
lv_obj_t *ui_fit_line(lv_obj_t *scr, const char *text, lv_coord_t w, const lv_font_t *const *fonts, size_t n);
void ui_star(lv_obj_t *scr, lv_coord_t x, lv_coord_t y);  // centred there
// A-Z: the letters `has` says yes to ('#' = anything else).
int ui_first_letter(const char *name);
void ui_letters_show(bool (*has)(int letter), void (*pick)(int letter), ui_button_cb_t on_back);

#ifdef __cplusplus
}
#endif

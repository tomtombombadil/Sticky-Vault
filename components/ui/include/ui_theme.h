// Sticky Vault - e-paper look.
//
// Tom's design rule: screens are mostly black and white. Light grey and dark
// grey are ONLY accents, highlights and visual separation (a selected row, a
// divider band, a progress fill). Text and lines are always pure black or
// pure white, never grey.
//
// Panel facts behind the rules:
// - Fast partial refresh is black and white only; real greys need a slow full
//   (Gray4) refresh. So greys are drawn as fixed dot patterns on partial
//   refreshes, and text never sits on a dot pattern.
// - One refresh per tap, and a full refresh every so often to clear ghosting.
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

// The only four levels the screen shows.
#define UI_BLACK      0x00
#define UI_DARK_GREY  0x55  // accent / separation only
#define UI_LIGHT_GREY 0xAA  // accent / separation only
#define UI_WHITE      0xFF

lv_color_t ui_grey(uint8_t level);

#ifdef __cplusplus
}
#endif

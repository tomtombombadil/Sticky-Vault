// Sticky Vault - the Macro Pad page: keys from vault/macros.txt on the SD
// card (or built-in defaults), typed on the paired computer. See macro.h
// for the file format. Macros aren't secret.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_bluetooth.h"
#include "ble_keyboard.h"
#include "esp_log.h"
#include "macro.h"
#include "ui_display.h"
#include "vault.h"

static const char *TAG = "macros";

#define MACRO_FILE     "macros.txt"
#define MACRO_FILE_MAX (64 * 1024)

static char *s_text;  // the file (or defaults), cut up by macro_parse_file
static macro_t s_macros[MACRO_MAX];
static const char *s_labels[MACRO_MAX];
static size_t s_count;
static ui_button_cb_t s_back;
static char s_note[64];

static void release(void)
{
    free(s_text);
    s_text = NULL;
    s_count = 0;
}

static void press(size_t index)
{
    if (index >= s_count) return;
    static keystroke_t keys[MACRO_STEPS_MAX];
    const char *error = NULL;
    const int n = macro_compile(s_macros[index].source, ble_keyboard_layout(), keys, MACRO_STEPS_MAX, &error);
    if (n < 0) {
        snprintf(s_note, sizeof s_note, "Line %d: %s", s_macros[index].line, error ? error : "can't type it");
        ui_macro_screen_set_note(s_note);
        return;
    }
    // Media keys (Volume Up...) are meant to be tapped quickly; anything else not.
    bool types = false;
    for (int i = 0; i < n; i++) types = types || keys[i].mod != KEY_MEDIA_MOD;
    if (types && ui_display_double_tap()) {
        memset(keys, 0, sizeof keys);
        ui_macro_screen_set_note(APP_DOUBLE_TAP);
        return;
    }
    const esp_err_t err = ble_keyboard_send(keys, (size_t)n);
    memset(keys, 0, sizeof keys);
    ui_macro_screen_set_note(err == ESP_OK                  ? "Sending..."
                             : err == ESP_ERR_NOT_FINISHED  ? "Sends when the computer connects"
                             : err == ESP_ERR_INVALID_STATE ? "No computer connected"
                             : err == ESP_ERR_INVALID_SIZE  ? "Still typing..."
                                                            : "Couldn't send it");
}

static void back(void)
{
    release();
    if (s_back) s_back();
}

void app_macros_show(ui_button_cb_t on_back)
{
    s_back = on_back;
    release();
    const char *note = "Default macros";
    s_text = vault_read_text(MACRO_FILE, MACRO_FILE_MAX);
    if (s_text != NULL) {
        note = "From macros.txt";
    } else {
        s_text = strdup(macro_defaults);
    }
    int bad = 0;
    s_count = s_text ? macro_parse_file(s_text, s_macros, MACRO_MAX, &bad) : 0;
    for (size_t i = 0; i < s_count; i++) s_labels[i] = s_macros[i].label;
    if (bad) {
        snprintf(s_note, sizeof s_note, "Line %d skipped (no =)", bad);
        note = s_note;
    }
    ESP_LOGI(TAG, "%u macros (%s)", (unsigned)s_count, note);
    ui_macro_screen_show(s_labels, s_count, press, back, note);
}

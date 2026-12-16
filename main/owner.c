// Sticky Vault - owner details for the lock screen. See owner.h.
#include "owner.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "ui_display.h"
#include "ui_screens.h"

static const char *TAG = "owner";
#define NVS_NS "owner"

static char s_name[OWNER_MAX + 1];
static char s_contact[OWNER_MAX + 1];

// Copies up to OWNER_MAX printable ASCII characters (the screen font has no
// others), trims spaces at both ends.
static void clean(char *out, const char *in, size_t len)
{
    size_t n = 0;
    for (size_t i = 0; i < len && n < OWNER_MAX; i++) {
        const char c = in[i];
        if (c >= 0x20 && c <= 0x7E && !(n == 0 && c == ' ')) out[n++] = c;
    }
    while (n > 0 && out[n - 1] == ' ') n--;
    out[n] = 0;
}

static bool s_ready;  // the screen is up (LVGL can be locked)

static void apply(void)
{
    if (!s_ready) return;
    ui_lock();
    ui_set_owner(s_name, s_contact);
    ui_unlock();
}

void owner_init(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READONLY, &nvs) == ESP_OK) {
        size_t len = sizeof s_name;
        if (nvs_get_str(nvs, "name", s_name, &len) != ESP_OK) s_name[0] = 0;
        len = sizeof s_contact;
        if (nvs_get_str(nvs, "contact", s_contact, &len) != ESP_OK) s_contact[0] = 0;
        nvs_close(nvs);
    }
    s_ready = true;
    apply();
}

static void reply(void)
{
    printf("owner ok %s\t%s\n", s_name, s_contact);
    fflush(stdout);
}

bool owner_handle(const char *line)
{
    if (strcmp(line, "owner?") == 0) {
        reply();
        return true;
    }
    if (strncmp(line, "owner ", 6) != 0) return false;
    const char *text = line + 6;
    const char *tab = strchr(text, '\t');
    const size_t name_len = tab ? (size_t)(tab - text) : strlen(text);
    clean(s_name, text, name_len);
    if (tab != NULL) {
        clean(s_contact, tab + 1, strlen(tab + 1));
    } else {
        s_contact[0] = 0;
    }
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_str(nvs, "name", s_name);
        if (err == ESP_OK) err = nvs_set_str(nvs, "contact", s_contact);
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    if (err != ESP_OK) {
        printf("owner failed\n");
        fflush(stdout);
        return true;
    }
    apply();
    ESP_LOGI(TAG, "owner details changed over USB");
    reply();
    return true;
}

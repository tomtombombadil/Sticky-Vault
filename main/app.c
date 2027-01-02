// Sticky Vault - the app's pages and how they connect:
//
//   no card / no file  -> a message with Try Again
//   first time         -> master password -> choose a PIN -> enter it again -> home
//   PIN set up         -> PIN -> home   (too many wrong PINs -> master password)
//   home               -> 2FA Codes, Passwords, Macro Pad, Bluetooth, Lock
//
// Opening the vault is slow (the file's key derivation), so it runs on its
// own task while a busy page shows. Nothing secret is ever logged.
#include "app.h"
#include "app_bluetooth.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "ble_keyboard.h"
#include "bsp_sticky.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "kdbx.h"
#include "phone_away.h"
#include "nvs.h"
#include "totp.h"
#include "ui_display.h"
#include "ui_screens.h"
#include "usb_lock.h"
#include "vault.h"
#include "kp_totp.h"
#include "mbedtls/md.h"

static const char *TAG = "app";

static void show_home(void);
static void show_pin_entry(const char *note);
static void show_password_entry(const char *note);

static void show_keep_phone(void);

static void wipe(void *p, size_t n)
{
    kdbx_wipe(p, n);
}

// ------------------------------------------------------------ the clock ---

bool app_clock_now(int64_t *now)
{
    bool valid = false;
    if (bsp_rtc_get_utc(now, &valid) != ESP_OK) {
        return false;
    }
    return valid;
}

// --------------------------------------------------------- start / probe ---

// The phones' apps show whether they are a key.
static void tell_keys(void)
{
    uint8_t id[VAULT_PHONES_MAX][7] = {{0}};
    const int n = vault_phones(id);
    ble_keyboard_tell_keys(id, n);
}

void app_start(void)
{
    tell_keys();
    switch (vault_probe()) {
    case VAULT_NO_CARD:
        ui_message_screen_show("Sticky Vault",
                               "Put in the microSD card that holds your KeePass file.", "Try Again", app_start);
        break;
    case VAULT_NO_FILE:
        ui_message_screen_show("Sticky Vault",
                               "No KeePass file in the vault folder.\n\n"
                               "Send your KeePassXC database from the web page (Files on the Sticky), "
                               "or copy it into the card's \"" VAULT_DIR "\" folder.",
                               "Try Again", app_start);
        break;
    case VAULT_NEEDS_PASSWORD:
        show_password_entry(NULL);
        break;
    case VAULT_HAS_PIN:
        show_pin_entry(NULL);
        break;
    }
}

// ------------------------------------------------------- unlocking task ---

typedef enum { JOB_PASSWORD, JOB_PIN, JOB_PHONE_ADD, JOB_KEY_ADD, JOB_PHONE_OFF } job_kind_t;

static struct {
    job_kind_t kind;
    char secret[132];
    kdbx_status_t status;
    vault_pin_result_t pin_result;
    int tries_left;
    uint8_t phone[7];  // JOB_PHONE_ADD: which one
} s_job;

static bool s_job_running;
static volatile bool s_key_stop;  // don't wait for a security key any longer
static bool s_key_asked;           // the app waits to hear how it ended
static bool s_lock_after;  // lock as soon as the running unlock ends

static void job_done(void);
static void kdf_time_text(char *out, size_t size);

static void unlock_task(void *arg)
{
    (void)arg;
    if (s_job.kind == JOB_PASSWORD) {
        s_job.status = vault_unlock_password(s_job.secret);
    } else if (s_job.kind == JOB_PIN) {
        s_job.pin_result = vault_unlock_pin(s_job.secret, &s_job.tries_left, &s_job.status);
    } else if (s_job.kind == JOB_PHONE_ADD) {
        s_job.pin_result = vault_phone_add(s_job.secret, s_job.phone, &s_job.tries_left);
    } else if (s_job.kind == JOB_KEY_ADD) {
        s_job.pin_result = vault_key_add(s_job.secret, &s_job.tries_left);
    } else {
        s_job.pin_result = vault_phone_off(s_job.secret, &s_job.tries_left);
    }
    if (s_job.kind == JOB_PASSWORD) {
        wipe(s_job.secret, sizeof(s_job.secret));
    }
    if (s_key_asked) ble_keyboard_relay_over(s_job.pin_result == VAULT_PIN_OK ? 1 : 2);
    s_key_asked = false;
    ui_lock();
    s_job_running = false;
    job_done();
    ui_unlock();
    vTaskDelete(NULL);
}

// A normal unlock is over before a page that says "wait" could be drawn, and drawing one
// keeps the card waiting: the screen has the same bus (Tom, 2027-01-01: "a normal unlock
// needs to be very fast"). So only when it takes longer.
#define BUSY_AFTER_MS 1500
static lv_timer_t *s_busy_timer;

static void show_busy(lv_timer_t *t)
{
    (void)t;
    s_busy_timer = NULL;  // it ran once: LVGL deletes it
    if (!s_job_running) return;
    ui_busy_screen_show("Sticky Vault", s_job.kind != JOB_PASSWORD && vault_phones(NULL) > 0 && !vault_is_unlocked()
                                            ? "Asking your phone and opening the vault..."
                                            : "Opening the vault...");
}

static void run_job(job_kind_t kind, const char *secret)
{
    if (s_job_running) return;  // the keypad is still up
    s_job.kind = kind;
    snprintf(s_job.secret, sizeof(s_job.secret), "%s", secret);
    if (kind == JOB_PIN) {
        s_busy_timer = lv_timer_create(show_busy, BUSY_AFTER_MS, NULL);
        if (s_busy_timer != NULL) lv_timer_set_repeat_count(s_busy_timer, 1);
    } else {
        ui_busy_screen_show("Sticky Vault", kind == JOB_PASSWORD ? "Opening the vault..." : "One moment...");
    }
    s_job_running = true;
    s_key_stop = false;
    if (xTaskCreate(unlock_task, "unlock", 16384, NULL, 2, NULL) != pdPASS) {
        s_job_running = false;
        wipe(s_job.secret, sizeof(s_job.secret));
        ui_message_screen_show("Sticky Vault", "Not enough memory to open the vault.", "Try Again", app_start);
    }
}

// ------------------------------------------------------ master password ---

static void on_password(const char *text)
{
    run_job(JOB_PASSWORD, text);
}

static void show_password_entry(const char *note)
{
    ui_text_entry_show("Unlock Vault",
                       "Type your KeePass master password. You only need it once: then a PIN opens the vault.",
                       true, on_password, NULL);
    if (note != NULL) {
        ui_text_entry_set_note(note);
    }
}

// --------------------------------------------------------- choose a PIN ---

static char s_new_pin[12];

static void on_new_pin(const char *pin, size_t length);

static void on_confirm_pin(const char *pin, size_t length)
{
    (void)length;
    const bool same = strcmp(pin, s_new_pin) == 0;
    wipe(s_new_pin, sizeof(s_new_pin));
    if (!same) {
        ui_pin_screen_show("Choose a PIN", on_new_pin);
        ui_pin_screen_set_note("The PINs didn't match. Try again.");
        return;
    }
    if (vault_set_pin(pin) != ESP_OK) {
        ESP_LOGE(TAG, "PIN not stored");
        ui_message_screen_show("Sticky Vault", "The PIN could not be saved. The vault is open for now.", "Home",
                               show_home);
        return;
    }
    tell_keys();  // a new PIN starts without phones
    if (vault_phone_went_off()) {
        ui_message_screen_show("Unlock With", "The new PIN opens the Sticky alone: no phone or security key is half of the key any more.\n\n"
                               "Add yours again under Lock Settings.", "Home", show_home);
        return;
    }
    show_home();
}

static void on_new_pin(const char *pin, size_t length)
{
    (void)length;
    snprintf(s_new_pin, sizeof(s_new_pin), "%s", pin);
    ui_pin_screen_show("Enter the PIN again", on_confirm_pin);
}

// "Opened in 12 s": so the KeePass settings can be tuned (Tom wants strong
// settings; the Sticky's speed decides how strong is still practical).
static void kdf_time_text(char *out, size_t size)
{
    const uint32_t ms = vault_last_kdf_ms();
    if (ms >= 1000) {
        snprintf(out, size, "Opened in %u s.", (unsigned)((ms + 500) / 1000));
    } else if (ms > 0) {
        snprintf(out, size, "Opened in under 1 s.");
    } else {
        out[0] = 0;
    }
}

static void show_choose_pin(void)
{
    char note[48];
    kdf_time_text(note, sizeof(note));
    ui_pin_screen_show("Choose a PIN", on_new_pin);
    ui_pin_screen_set_note(note);
}

// ------------------------------------------------------------ PIN entry ---

static void on_pin(const char *pin, size_t length)
{
    (void)length;
    run_job(JOB_PIN, pin);
}

static void show_pin_entry(const char *note)
{
    ui_unlock_screen_show(on_pin, vault_prepare);
    if (note == NULL && dev_mode_on()) note = "Dev Mode is on: USB is open.";
    if (note != NULL) {
        ui_pin_screen_set_note(note);
    }
}

// ----------------------------------------------------- unlocking result ---

static atomic_bool s_restart;
bool app_restart_wanted(void) { return atomic_load(&s_restart); }

// The start wipes deleted records for good (nvs_scrub.h). The main loop does it.
static void restart_soon(const char *why)
{
    ui_busy_screen_show("Sticky Vault", why);
    atomic_store(&s_restart, true);
}

static void pin_again(void) { show_pin_entry(NULL); }
static void use_password(void) { show_password_entry(NULL); }

static const char *phone_trouble(vault_pin_result_t r)
{
    switch (r) {
    case VAULT_PIN_NO_PHONE:
        return "Your phone isn't answering. Is it here, with Bluetooth on and the Sticky Vault app running?";
    case VAULT_PIN_PHONE_NEW:
        return "The app on your phone doesn't have its key. That happens when it was installed again.";
    case VAULT_PIN_PHONE_APP:
        return "The app on your phone is too old for the Phone Key. Install the newest one.";
    case VAULT_PIN_NO_KEY:
        return "No security key answered. Your phone passes it on: it needs Bluetooth and the newest Sticky Vault app, turned on.";
    case VAULT_PIN_KEY_WRONG:
        return "That security key doesn't open this Sticky.";
    default:
        return NULL;
    }
}

static void phone_job_done(void);

static void job_done(void)
{
    if (s_busy_timer != NULL) lv_timer_delete(s_busy_timer);
    s_busy_timer = NULL;
    // A phone or key was just added (or all removed): the restart locks it too, and wipes the old record.
    const bool restarts = s_job.kind != JOB_PASSWORD && s_job.kind != JOB_PIN && s_job.pin_result == VAULT_PIN_OK;
    if (s_lock_after && !restarts) {
        wipe(s_job.secret, sizeof(s_job.secret));
        app_lock();
        return;
    }
    if (s_job.kind == JOB_PASSWORD) {
        if (s_job.status == KDBX_OK && vault_phones(NULL) + vault_keys() > 0) {
            show_keep_phone();
        } else if (s_job.status == KDBX_OK) {
            show_choose_pin();
        } else if (s_job.status == KDBX_ERR_KEY) {
            show_password_entry("Wrong master password. Try again.");
        } else {
            ui_message_screen_show("Sticky Vault", kdbx_status_text(s_job.status), "Try Again", app_start);
        }
        return;
    }
    wipe(s_job.secret, sizeof(s_job.secret));
    if (s_job.kind != JOB_PIN) {
        phone_job_done();
        return;
    }
    char note[48];
    switch (s_job.pin_result) {
    case VAULT_PIN_OK:
        show_home();
        ui_display_quick_page();
        break;
    case VAULT_PIN_WRONG:
        snprintf(note, sizeof(note), "Wrong PIN. %d %s left.", s_job.tries_left,
                 s_job.tries_left == 1 ? "try" : "tries");
        show_pin_entry(note);
        break;
    case VAULT_PIN_ERASED:
        restart_soon("Too many wrong PINs: the master password is needed.\n\nWiping the PIN and restarting...");
        break;
    case VAULT_PIN_NO_PHONE:
    case VAULT_PIN_PHONE_NEW:
    case VAULT_PIN_PHONE_APP:
    case VAULT_PIN_NO_KEY:
    case VAULT_PIN_KEY_WRONG:
        ui_message_screen_show2("Not Unlocked", phone_trouble(s_job.pin_result), "Try Again", pin_again,
                                "Master Password", use_password);
        break;
    case VAULT_PIN_FAILED:  // not from unlocking
        show_pin_entry(NULL);
        break;
    case VAULT_PIN_FILE_ERROR:
        if (s_job.status == KDBX_ERR_KEY) {
            show_password_entry("The master password has changed. Type the new one.");
        } else {
            ui_message_screen_show("Sticky Vault", kdbx_status_text(s_job.status), "Try Again", app_start);
        }
        break;
    }
}

// ------------------------------------------------------------ Phone Key ---
// The phone is half of the key (Tom, 2027-01-01; components/vault/pin_record.h).

static void show_phone_key(void);

// For the vault.
vault_phone_result_t app_phone_ask(const vault_phone_question_t *q, size_t n, bool make, uint32_t ms, size_t *which,
                                   uint8_t answer[16])
{
    ble_phone_question_t to[BLE_PHONES_MAX];
    if (n > BLE_PHONES_MAX) return VAULT_PHONE_ABSENT;
    for (size_t i = 0; i < n; i++) {
        memcpy(to[i].id, q[i].id, sizeof to[i].id);
        memcpy(to[i].question, q[i].question, sizeof to[i].question);
    }
    switch (ble_keyboard_phone_ask(to, n, make, ms, which, answer)) {
    case BLE_PHONE_OK: return VAULT_PHONE_OK;
    case BLE_PHONE_NO_KEY: return VAULT_PHONE_NO_KEY;
    case BLE_PHONE_OLD_APP: return VAULT_PHONE_OLD_APP;
    default: return VAULT_PHONE_ABSENT;
    }
}

static void stop_key(void) { s_key_stop = true; }

// For the vault, from its own task: the PIN is typed (and, to add a key, right).
size_t app_key_ask(const uint8_t *msg, size_t len, bool add, uint8_t *answer, size_t max)
{
    ui_lock();
    if (s_busy_timer != NULL) lv_timer_delete(s_busy_timer);
    s_busy_timer = NULL;
    ui_message_screen_show(add ? "Add Security Key" : "Security Key",
                           add ? "Look at your phone: the Sticky Vault app shows what to do.\n\n"
                                 "It asks for the security key's own PIN, this one time."
                               : "Hold your security key to your phone.\n\nThe Sticky Vault app shows where.",
                           "Cancel", stop_key);
    ui_unlock();
    s_key_asked = true;
    const size_t n = ble_keyboard_relay(msg, len, add ? 180000 : 60000, &s_key_stop, answer, max);
    if (n == 0) s_key_asked = false;  // the app knows
    return n;
}

static void keep_phone(void)
{
    vault_keep_pin();
    show_home();
}

// The vault was opened with the master password while a Phone Key is on.
static void show_keep_phone(void)
{
    ui_message_screen_show2("Unlock With",
                            "The vault is open. Keep your PIN and your phone or security key as they are?\n\n"
                            "If one is lost, or the phone's app was installed again, tap New PIN. Then you can "
                            "add them again.",
                            "Keep", keep_phone, "New PIN", show_choose_pin);
}

static void on_phone_pin(const char *pin, size_t length)
{
    (void)length;
    run_job(s_job.kind, pin);
}

static void ask_phone_pin(job_kind_t kind, const char *note)
{
    s_job.kind = kind;
    ui_pin_screen_show("Enter your PIN", on_phone_pin);
    ui_pin_screen_set_note(note != NULL ? note : kind == JOB_PHONE_ADD ? "To add the phone" : kind == JOB_KEY_ADD ? "To add a security key" : "To use the PIN alone");
}

static void phone_job_done(void)
{
    char note[48];
    switch (s_job.pin_result) {
    case VAULT_PIN_OK:
        restart_soon(s_job.kind == JOB_PHONE_ADD
                         ? "Done: the Sticky now opens with your PIN and your phone.\n\nWiping the old key and restarting..."
                     : s_job.kind == JOB_KEY_ADD
                         ? "Done: your PIN and this security key open the Sticky.\n\nWiping the old key and restarting..."
                         : "Your PIN opens the Sticky alone now.\n\nRestarting...");
        break;
    case VAULT_PIN_WRONG:
        snprintf(note, sizeof note, "Wrong PIN. %d %s left.", s_job.tries_left, s_job.tries_left == 1 ? "try" : "tries");
        ask_phone_pin(s_job.kind, note);
        break;
    case VAULT_PIN_ERASED:
        restart_soon("Too many wrong PINs: the master password is needed.\n\nWiping the PIN and restarting...");
        break;
    default: {
        const char *why = phone_trouble(s_job.pin_result);
        char text[240];
        snprintf(text, sizeof text, "%s\n\nNothing was changed.", why != NULL ? why : "That didn't work.");
        ui_message_screen_show("Unlock With", text, "Back", show_phone_key);
        break;
    }
    }
}

static uint8_t s_new_phone[BLE_PHONES_MAX][7];

static void pick_phone(size_t index)
{
    memcpy(s_job.phone, s_new_phone[index], sizeof s_job.phone);
    ask_phone_pin(JOB_PHONE_ADD, NULL);
}

static void add_phone(void)
{
    uint8_t app[BLE_PHONES_MAX][7], key[VAULT_PHONES_MAX][7];
    const int apps = ble_keyboard_apps(app), keys = vault_phones(key);
    char name[BLE_PHONES_MAX][32];
    const char *names[BLE_PHONES_MAX];
    size_t n = 0;
    for (int i = 0; i < apps; i++) {
        bool is_key = false;
        for (int k = 0; k < keys; k++) is_key = is_key || memcmp(app[i], key[k], 7) == 0;
        if (is_key) continue;
        memcpy(s_new_phone[n], app[i], 7);
        app_device_name(app[i] + 1, name[n], sizeof name[n]);
        names[n] = name[n];
        n++;
    }
    if (vault_probe() != VAULT_HAS_PIN) {
        ui_message_screen_show("Phone Key", "Choose a PIN first: lock the Sticky and unlock it again.", "Back", show_phone_key);
    } else if (keys >= VAULT_PHONES_MAX) {
        ui_message_screen_show("Phone Key", "4 devices are the most.", "Back", show_phone_key);
    } else if (n == 0) {
        ui_message_screen_show("Phone Key",
                               keys > 0 ? "No other phone or tablet with the Sticky Vault app is connected."
                                        : "No phone with the Sticky Vault app is connected.\n\nOpen the app on your phone, tap "
                                          "Start and wait until it says Connected.",
                               "Back", show_phone_key);
    } else if (n == 1) {
        pick_phone(0);
    } else {
        ui_choice_screen_show("Which One?", names, n, SIZE_MAX, pick_phone, show_phone_key);
    }
}

static void key_pin(void) { ask_phone_pin(JOB_KEY_ADD, NULL); }

static void add_key(void)
{
    uint8_t app[BLE_PHONES_MAX][7];
    if (vault_probe() != VAULT_HAS_PIN) {
        ui_message_screen_show("Add Security Key", "Choose a PIN first: lock the Sticky and unlock it again.", "Back", show_phone_key);
    } else if (vault_keys() >= VAULT_KEYS_MAX) {
        ui_message_screen_show("Add Security Key", "4 security keys are the most.", "Back", show_phone_key);
    } else if (ble_keyboard_apps(app) == 0) {
        ui_message_screen_show("Add Security Key",
                               "A phone with the Sticky Vault app passes the security key on, and none is connected.\n\n"
                               "Open the app on your phone and wait until it says Connected.", "Back", show_phone_key);
    } else {
        key_pin();
    }
}

static void first_phone(void);
static void first_key(void);
static void show_auto_lock(void);

static void pick_first(size_t index)
{
    if (index == 0) first_phone();
    else first_key();
}

static void first_phone(void)
{
    ui_message_screen_show2("Phone Key",
                            "The Sticky then opens only with your PIN and your phone nearby. Someone who steals "
                            "the Sticky can't open it, even if they find out the PIN.\n\nWithout the phone, your "
                            "master password opens it. Do you still know it?",
                            "Add Phone", add_phone, "Back", show_phone_key);
}

static void first_key(void)
{
    ui_message_screen_show2("Security Key",
                            "The Sticky then opens only with your PIN and a security key (YubiKey, Feitian...) held to "
                            "your phone.\n\nWithout the key, your master password opens it. Do you still know it?",
                            "Add Key", add_key, "Back", show_phone_key);
}

static void pick_phone_key(size_t index)
{
    if (index == 0) add_phone();
    else if (index == 1) add_key();
    else ask_phone_pin(JOB_PHONE_OFF, NULL);
}

static void show_phone_key(void)
{
    const int phones = vault_phones(NULL), keys = vault_keys();
    static const char *const labels[] = {"Add a Phone or Tablet", "Add a Security Key", "PIN Only: Remove Them All"};
    if (phones + keys == 0) {
        ui_choice_screen_show("Unlock With: PIN Only", labels, 2, SIZE_MAX, pick_first, show_auto_lock);
        return;
    }
    char title[64];
    if (keys == 0) snprintf(title, sizeof title, "Unlock With: PIN + %d %s", phones, phones == 1 ? "phone" : "phones");
    else if (phones == 0) snprintf(title, sizeof title, "Unlock With: PIN + %d %s", keys, keys == 1 ? "key" : "keys");
    else snprintf(title, sizeof title, "PIN + any of %d %s, %d %s", phones, phones == 1 ? "phone" : "phones", keys, keys == 1 ? "key" : "keys");
    ui_choice_screen_show(title, labels, 3, SIZE_MAX, pick_phone_key, show_auto_lock);
}

// ------------------------------------------------------------ 2FA codes ---

#define SECRET_MAX 64

static ui_totp_entry_t *s_codes;
static uint8_t *s_code_secrets;
static size_t s_code_count;
#define NAME_MAX_2FA 80
#define VAULT_NAME_MAX 40  // a name of the owner's own
static char *s_code_names;     // of the scanned ones
static size_t s_code_open;     // the scanned one a page is about (vault_code)
static size_t s_code_last;     // where the list was left
static void code_options(size_t index);
static void add_code(void);

static void free_codes(void)
{
    if (s_code_secrets != NULL) {
        wipe(s_code_secrets, s_code_count * SECRET_MAX);
        free(s_code_secrets);
    }
    if (s_codes != NULL) {
        wipe(s_codes, s_code_count * sizeof(*s_codes));
        free(s_codes);
    }
    s_codes = NULL;
    if (s_code_names != NULL) free(s_code_names);
    s_code_names = NULL;
    s_code_secrets = NULL;
    s_code_count = 0;
}

// A tap on a 2FA row types its current code, a scanned one too (Tom, 2027-01-01: no screen between).
static void type_code(size_t index)
{
    s_code_last = index;
    int64_t now;
    uint32_t code;
    uint16_t left;
    char digits[12];
    if (index >= s_code_count || !app_clock_now(&now) ||
        totp_generate(&s_codes[index].params, now, &code, &left) != ESP_OK) {
        ui_totp_screen_set_note("Clock not set");
        return;
    }
    totp_format(code, s_codes[index].params.digits, digits, sizeof digits);
    ui_totp_screen_set_note(app_type_code(digits));
    wipe(digits, sizeof digits);
    wipe(&code, sizeof code);
}

static void codes_back(void)
{
    show_home();  // Builds a new screen first; the codes page's timer is gone with it.
    free_codes();
}

// Favorites: the owner's own, kept on the Sticky. Each by 8 bytes of a hash of the code's
// secret: it says nothing about the site, and stays the same when the code moves to KeePass.
// A password's (`FAV_PASSWORDS`): of the random ID KeePass gave the entry.
#define FAVORITES_MAX 64
#define FAVORITE_NS "codes"
#define FAV_CODES "fav"
#define FAV_PASSWORDS "pwfav"
typedef struct { uint8_t id[FAVORITES_MAX][8]; size_t n; } favorites_t;

static void favorite_hash(const void *key, size_t len, uint8_t id[8])
{
    static const char use[] = "Sticky Vault favorite 1";
    uint8_t h[32];
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, len, (const uint8_t *)use, sizeof use - 1, h);
    memcpy(id, h, 8);
}

static void favorite_id(const totp_params_t *p, uint8_t id[8])
{
    favorite_hash(p->secret, p->secret_len, id);
}

static void load_favorites(const char *which, favorites_t *f)
{
    nvs_handle_t nvs;
    size_t len = sizeof f->id;
    f->n = 0;
    if (nvs_open(FAVORITE_NS, NVS_READONLY, &nvs) != ESP_OK) return;
    if (nvs_get_blob(nvs, which, f->id, &len) == ESP_OK) f->n = len / 8;
    nvs_close(nvs);
}

static size_t find_favorite(const favorites_t *f, const uint8_t id[8])
{
    size_t i = 0;
    while (i < f->n && memcmp(f->id[i], id, 8) != 0) i++;
    return i;  // f->n: it isn't one
}

static bool save_favorites(const char *which, const favorites_t *f)
{
    nvs_handle_t nvs;
    if (nvs_open(FAVORITE_NS, NVS_READWRITE, &nvs) != ESP_OK) return false;
    esp_err_t err = f->n > 0 ? nvs_set_blob(nvs, which, f->id, f->n * 8) : nvs_erase_key(nvs, which);
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err == ESP_OK;
}

// Makes it a favorite, or not any more. Returns what to tell.
static const char *change_favorite(const char *which, const uint8_t id[8])
{
    favorites_t fav;
    load_favorites(which, &fav);
    const size_t at = find_favorite(&fav, id);
    const bool was = at < fav.n;
    if (was) {
        memmove(fav.id[at], fav.id[at + 1], (fav.n - at - 1) * 8);
        fav.n--;
    } else if (fav.n < FAVORITES_MAX) {
        memcpy(fav.id[fav.n++], id, 8);
    } else {
        return "There are 64 favorites already";
    }
    return !save_favorites(which, &fav) ? "Not saved" : was ? "Not a favorite now" : "Favorite added";
}

// Favorites first, each part by name.
static int by_name(const void *a, const void *b)
{
    const ui_totp_entry_t *x = a, *y = b;
    if (x->favorite != y->favorite) return x->favorite ? -1 : 1;
    const int c = strcasecmp(x->name, y->name);
    return c != 0 ? c : strcasecmp(x->who != NULL ? x->who : "", y->who != NULL ? y->who : "");
}

static void show_codes_at(size_t start);
static void show_codes(void) { show_codes_at(0); }
static void show_codes_again(void) { show_codes_at(s_code_last); }
static void show_codes_page(void) { show_codes_at(ui_totp_screen_at()); }  // back from Connections

static void show_codes_at(size_t start)
{
    free_codes();
    const size_t n = vault_entry_count(), scanned = vault_code_count();
    s_codes = calloc(n + scanned + 1, sizeof(*s_codes));
    s_code_secrets = calloc(n + scanned + 1, SECRET_MAX);
    s_code_names = calloc(scanned + 1, NAME_MAX_2FA);
    if (s_codes == NULL || s_code_secrets == NULL || s_code_names == NULL) {
        free_codes();
        ui_message_screen_show("2FA Codes", "Not enough memory.", "Home", show_home);
        return;
    }
    size_t count = 0, skipped = 0;
    for (size_t i = 0; i < n; i++) {
        const kp_entry_t *e = vault_entry(i);
        if (e == NULL || !kp_entry_has_totp(e)) {
            continue;
        }
        uint8_t *secret = s_code_secrets + count * SECRET_MAX;
        const esp_err_t err = kp_entry_totp(e, secret, SECRET_MAX, &s_codes[count].params);
        if (err != ESP_OK) {
            skipped++;
            continue;
        }
        s_codes[count].name = e->title[0] ? e->title : "(no title)";
        s_codes[count].who = e->username;
        count++;
    }
    for (size_t i = 0; i < scanned; i++) {
        char *name = s_code_names + i * NAME_MAX_2FA;
        const char *uri = vault_code(i);
        if (uri == NULL || totp_from_otp_field(uri, s_code_secrets + count * SECRET_MAX, SECRET_MAX,
                                               &s_codes[count].params) != ESP_OK) break;  // checked when it was added
        totp_label(uri, name, NAME_MAX_2FA);
        s_codes[count].waiting = i + 1;
        // "GitHub:tom": the site, and the account.
        char *who = strchr(name, ':');
        if (who != NULL && who != name) {
            *who++ = 0;
            while (*who == ' ') who++;
            s_codes[count].who = who;
        }
        s_codes[count++].name = name[0] ? name : "(no name)";
    }
    s_code_count = count;
    if (skipped) {
        ESP_LOGW(TAG, "%u 2FA entries not supported (Steam or HOTP)", (unsigned)skipped);
    }
    favorites_t fav;
    load_favorites(FAV_CODES, &fav);
    for (size_t i = 0; i < count; i++) {
        uint8_t id[8];
        favorite_id(&s_codes[i].params, id);
        const char *own = vault_own_name(id);
        if (own != NULL) s_codes[i].name = own;
        s_codes[i].favorite = find_favorite(&fav, id) < fav.n;
    }
    qsort(s_codes, count, sizeof *s_codes, by_name);
    // The account only where the name alone doesn't tell which one.
    bool *twice = calloc(count + 1, sizeof *twice);
    for (size_t i = 0; twice != NULL && i < count; i++) {
        for (size_t k = 0; k < count && !twice[i]; k++) twice[i] = k != i && strcasecmp(s_codes[i].name, s_codes[k].name) == 0;
    }
    for (size_t i = 0; twice != NULL && i < count; i++) {
        if (!twice[i]) s_codes[i].who = NULL;
    }
    free(twice);
    s_code_last = start;
    app_typing_page(show_codes_page);
    static const ui_totp_actions_t actions = {.clock = app_clock_now, .on_type = type_code, .on_options = code_options,
                                              .on_add = add_code, .on_back = codes_back};
    ui_totp_screen_show(s_codes, count, start, &actions);
}

// ---- Scanned codes that are not in the KeePass file yet (vault.h) ----

static void show_move(void);

static void type_secret(void)
{
    const char *uri = vault_code(s_code_open);
    uint8_t secret[SECRET_MAX];
    char text[SECRET_MAX * 8 / 5 + 2];
    totp_params_t p;
    const char *note = "Nothing to type";
    if (uri != NULL && totp_from_otp_field(uri, secret, sizeof secret, &p) == ESP_OK) {
        totp_base32_encode(secret, p.secret_len, text, sizeof text);
        note = app_type_only(text);
        wipe(text, sizeof text);
    }
    wipe(secret, sizeof secret);
    char body[360];
    snprintf(body, sizeof body, "%s\n\nClick OK in KeePass and save the file. Send it to the Sticky from the web page.\n\n"
             "The Sticky keeps this code until it finds it in the file you send.", note);
    app_typing_page(show_move);
    ui_message_screen_show2("Move to KeePass", body, "Done", show_codes, "Type It Again", show_move);
}

static void show_move(void)
{
    const char *uri = vault_code(s_code_open);
    uint8_t secret[SECRET_MAX];
    totp_params_t p = {0};
    if (uri == NULL || totp_from_otp_field(uri, secret, sizeof secret, &p) != ESP_OK) {
        show_codes();
        return;
    }
    wipe(secret, sizeof secret);
    char extra[120] = "";
    if (p.digits != 6 || p.period_s != 30 || p.algorithm != TOTP_SHA1) {
        snprintf(extra, sizeof extra, "\nAlso set there: %u digits, %u seconds, %s.", p.digits, p.period_s,
                 p.algorithm == TOTP_SHA512 ? "SHA-512" : p.algorithm == TOTP_SHA256 ? "SHA-256" : "SHA-1");
    }
    char body[420];
    snprintf(body, sizeof body, "1. In KeePass, open the entry. Click Tools, OTP Generator Settings.\n"
             "2. Under time-based (TOTP), click in the shared secret box.\n"
             "3. Tap Type It. It types wherever the cursor is.%s", extra);
    app_typing_page(show_move);
    ui_message_screen_show2("Move to KeePass", body, "Type It", type_secret, "Back", show_codes_again);
}

static void delete_waiting(void)
{
    if (vault_code_remove(s_code_open) == ESP_OK) show_codes();
    else ui_message_screen_show("2FA Codes", "The card could not be written. Nothing was deleted.", "Back", show_codes);
}

// The list again, on the page where the code with this id is now.
static void show_code_id(const uint8_t id[8], const char *note)
{
    show_codes();
    for (size_t i = 0; i < s_code_count; i++) {
        uint8_t other[8];
        favorite_id(&s_codes[i].params, other);
        if (memcmp(id, other, 8) != 0) continue;
        if (i != 0) show_codes_at(i);
        break;
    }
    ui_totp_screen_set_note(note);
}

static uint8_t s_code_id[8];  // the code the menu is about

static void rename_done(const char *text)
{
    // Printable ASCII, trimmed.
    char name[VAULT_NAME_MAX + 1];
    size_t n = 0;
    while (*text == ' ') text++;
    for (; *text && n < VAULT_NAME_MAX; text++) {
        if (*text >= 0x20 && *text <= 0x7E) name[n++] = *text;
    }
    while (n > 0 && name[n - 1] == ' ') n--;
    name[n] = 0;
    if (n == 0) {
        ui_text_entry_set_note("Type a name first");
        return;
    }
    const esp_err_t err = vault_own_name_set(s_code_id, name);
    wipe(name, sizeof name);
    if (err == ESP_OK) show_code_id(s_code_id, "Renamed");
    else ui_message_screen_show("Not Renamed", err == ESP_ERR_INVALID_STATE
                                ? "The card has scanned codes or names saved with another master password. Tap Add Code to "
                                  "delete them, then try again."
                                : "The name could not be saved on the memory card. Is the card in, and is there room on it?",
                                "Back", show_codes_again);
}

static void pick_option(size_t choice)
{
    if (choice == 0) {
        show_code_id(s_code_id, change_favorite(FAV_CODES, s_code_id));
    } else if (choice == 1) {
        if (s_code_last >= s_code_count) return;
        ui_text_entry_show("Rename", "The name the Sticky shows. It stays encrypted, and your KeePass file keeps its own name.",
                           false, rename_done, show_codes_again);
        ui_text_entry_set_text(s_codes[s_code_last].name);
    } else if (choice == 2) {
        show_move();
    } else {
        ui_message_screen_show2("Delete This Code?", "It is not in your KeePass file. Without it you may not be able to log in "
                                "to that website any more.", "Keep", show_codes_again, "Delete", delete_waiting);
    }
}

// A long press on a code, or Options and then a tap.
static void code_options(size_t index)
{
    if (index >= s_code_count) return;
    s_code_last = index;
    const ui_totp_entry_t *c = &s_codes[index];
    favorite_id(&c->params, s_code_id);
    const char *const labels[] = {c->favorite ? "Remove From Favorites" : "Make It a Favorite", "Rename", "Move to KeePass",
                                  "Delete"};
    s_code_open = c->waiting - 1;
    ui_choice_screen_show(c->name, labels, c->waiting > 0 ? 4 : 2, SIZE_MAX, pick_option, show_codes_again);
}

// Scanning: the app's camera sends the QR code's text. It arrives on the Bluetooth task, so
// a task of its own saves it and shows the result.
static bool s_scanning;  // under ui_lock()
static char s_scanned[BLE_SCAN_MAX];

static void on_scan(const char *text);
static void scan_cancel(void);

static void scan_stop(void)
{
    s_scanning = false;
    ble_keyboard_end_scan();  // the app takes its scan button away
}

static void scan_task(void *arg)
{
    (void)arg;
    ui_lock();
    if (s_scanning && vault_is_unlocked()) {
        const esp_err_t err = vault_code_add(s_scanned);
        wipe(s_scanned, sizeof s_scanned);  // before the next one may come
        if (err == ESP_OK) scan_stop();
        else ble_keyboard_want_scan(on_scan);  // refused: another one may follow at once
        ble_keyboard_scan_result(err == ESP_OK ? 0 : err == ESP_ERR_NOT_ALLOWED ? 1 : err == ESP_ERR_NOT_SUPPORTED ? 2 : 3);
        if (err == ESP_OK) {
            show_codes();  // straight to the list, where the new code is
            for (size_t i = 0; i < s_code_count; i++) {
                if (s_codes[i].waiting == vault_code_count() && i != 0) {
                    show_codes_at(i);
                    break;
                }
            }
            ui_totp_screen_set_note("Code added");
        } else {
            ui_message_screen_show("Code Not Added",
                                    err == ESP_ERR_NOT_ALLOWED     ? "The Sticky already has this code. Look for it under 2FA Codes.\n\n"
                                                                     "To add a different one, scan it with your phone now."
                                    : err == ESP_ERR_NOT_SUPPORTED ? "The Sticky can't use this kind of code. It takes the usual "
                                                                     "time-based ones with 6 to 8 digits.\n\nTo add a different one, scan it with "
                                                                     "your phone now."
                                                                   : "The code could not be saved on the memory card. Is the card in, "
                                                                     "and is there room on it?\n\nThen scan it with your phone again.",
                                    "2FA Codes", scan_cancel);
        }
    } else {
        wipe(s_scanned, sizeof s_scanned);
        scan_stop();
    }
    ui_unlock();
    vTaskDelete(NULL);
}

static void scan_left_task(void *arg)
{
    (void)arg;
    ui_lock();
    if (s_scanning && vault_is_unlocked()) scan_cancel();
    else scan_stop();
    ui_unlock();
    vTaskDelete(NULL);
}

static void on_scan(const char *text)
{
    if (text == NULL) {  // Done or Cancel in the app: back to the list here too
        if (xTaskCreate(scan_left_task, "scan", 8192, NULL, 4, NULL) != pdPASS) ble_keyboard_end_scan();
        return;
    }
    snprintf(s_scanned, sizeof s_scanned, "%s", text);
    if (xTaskCreate(scan_task, "scan", 8192, NULL, 4, NULL) != pdPASS) {
        wipe(s_scanned, sizeof s_scanned);
        ble_keyboard_end_scan();
        ble_keyboard_scan_result(3);
    }
}

static void scan_cancel(void)
{
    scan_stop();
    show_codes();
}

static void discard_codes(void)
{
    if (vault_codes_discard() == ESP_OK) add_code();
    else ui_message_screen_show("Add Code", "The card could not be written.", "Back", show_codes);
}

static void add_code(void)
{
    if (vault_codes_foreign()) {
        ui_message_screen_show2("Add Code", "The card has scanned codes or names saved with another master password. They can't be "
                                "opened with this one.\n\nDelete them for good, to make room for new ones?", "Back", show_codes,
                                "Delete Them", discard_codes);
        return;
    }
    s_scanning = true;
    const int apps = ble_keyboard_want_scan(on_scan);
    ui_message_screen_show("Add Code", apps > 0
                           ? "1. Open the Sticky Vault app on your phone.\n2. Tap Scan the 2FA QR code.\n"
                             "3. Point the camera at the QR code on the website."
                           : "Your phone isn't connected. Open the Sticky Vault app on it, with Bluetooth on.\n\n"
                             "Then tap Scan the 2FA QR code there.", "Cancel", scan_cancel);
}

// ------------------------------------------------------------ passwords ---

static size_t s_list_index;

// The order shown: favorites first, each part by name. Only places in the vault, no secrets.
typedef struct { uint16_t entry; bool favorite; } place_t;
static place_t *s_places;
static size_t s_place_count;

static void list_item(size_t at, const char **title, const char **user, bool *favorite)
{
    const kp_entry_t *e = at < s_place_count ? vault_entry(s_places[at].entry) : NULL;
    *title = e != NULL ? e->title : "";
    *user = e != NULL ? e->username : "";
    *favorite = e != NULL && s_places[at].favorite;
}

static int by_title(const void *a, const void *b)
{
    const place_t *x = a, *y = b;
    if (x->favorite != y->favorite) return x->favorite ? -1 : 1;
    const kp_entry_t *p = vault_entry(x->entry), *q = vault_entry(y->entry);
    if (p == NULL || q == NULL) return 0;
    const int c = strcasecmp(p->title, q->title);
    return c != 0 ? c : strcasecmp(p->username, q->username);
}

static void show_passwords(void);

static void type_login(void)
{
    const kp_entry_t *e = vault_entry(s_list_index);
    if (e == NULL) return;
    ui_entry_screen_set_note(app_type_login(e->username, e->password));
}

static void type_username(void)
{
    const kp_entry_t *e = vault_entry(s_list_index);
    if (e != NULL) ui_entry_screen_set_note(app_type_username(e->username));
}

static void type_password(void)
{
    const kp_entry_t *e = vault_entry(s_list_index);
    if (e != NULL) ui_entry_screen_set_note(app_type_password(e->password));
}

static void show_entry_again(void);

// Escapes \ ; , : " for a Wi-Fi QR field. False if it doesn't fit.
static bool wifi_escape(char *out, size_t out_len, size_t *pos, const char *in)
{
    for (; *in; in++) {
        const bool special = strchr("\\;,:\"", *in) != NULL;
        if (*pos + (special ? 2 : 1) >= out_len) return false;
        if (special) out[(*pos)++] = '\\';
        out[(*pos)++] = *in;
    }
    out[*pos] = '\0';
    return true;
}

// Emergency QR: the entry's password as a QR code for a phone's camera, or,
// when the entry's URL is "wifi:<network name>", a Wi-Fi code the phone
// joins with. The page closes itself after UI_QR_SECONDS.
static void show_qr(void)
{
    const kp_entry_t *e = vault_entry(s_list_index);
    if (e == NULL || !e->password[0]) return;
    char payload[256];
    char caption[96];
    bool fits = true;
    const bool wifi = strncasecmp(e->url, "wifi:", 5) == 0 && e->url[5] != '\0';
    if (wifi) {
        size_t pos = 0;
        strcpy(payload, "WIFI:T:WPA;S:");
        pos = strlen(payload);
        fits = wifi_escape(payload, sizeof(payload), &pos, e->url + 5);
        if (fits && pos + 3 < sizeof(payload)) {
            strcpy(payload + pos, ";P:");
            pos += 3;
            fits = wifi_escape(payload, sizeof(payload), &pos, e->password);
        } else {
            fits = false;
        }
        if (fits && pos + 2 < sizeof(payload)) {
            strcpy(payload + pos, ";;");
        } else {
            fits = false;
        }
        snprintf(caption, sizeof(caption), "Point a phone's camera at it to join the Wi-Fi \"%.40s\".", e->url + 5);
    } else {
        fits = strlen(e->password) < sizeof(payload);
        if (fits) strcpy(payload, e->password);
        snprintf(caption, sizeof(caption), "The password, for a phone's camera to read.");
    }
    const bool shown = fits && ui_qr_screen_show(e->title[0] ? e->title : "(no title)", caption, payload,
                                                 show_entry_again);
    kdbx_wipe(payload, sizeof(payload));
    if (!shown) ui_entry_screen_set_note("Too long for a QR code");
}

static void show_entry(size_t index)
{
    const kp_entry_t *e = vault_entry(index);
    if (e == NULL) {
        return;
    }
    s_list_index = index;
    const ui_entry_view_t view = {e->title, e->username, e->password, e->url, e->group};
    static const ui_entry_actions_t actions = {
        .type_login = type_login,
        .type_username = type_username,
        .type_password = type_password,
        .show_qr = show_qr,
        .on_back = show_passwords,
    };
    app_typing_page(show_entry_again);
    ui_entry_screen_show(&view, &actions);
}

static void show_entry_again(void)
{
    show_entry(s_list_index);
}

static void open_place(size_t at)
{
    if (at < s_place_count) show_entry(s_places[at].entry);
}

static void favorite_place(size_t at)
{
    const kp_entry_t *e = at < s_place_count ? vault_entry(s_places[at].entry) : NULL;
    if (e == NULL) return;
    s_list_index = s_places[at].entry;
    uint8_t id[8];
    favorite_hash(e->uuid, strlen(e->uuid), id);
    const char *note = e->uuid[0] ? change_favorite(FAV_PASSWORDS, id) : "Not saved";
    show_passwords();  // the page it is on now
    ui_passwords_screen_set_note(note);
}

static void show_passwords(void)
{
    const size_t n = vault_entry_count();
    free(s_places);
    s_places = calloc(n + 1, sizeof *s_places);
    s_place_count = s_places != NULL ? n : 0;
    favorites_t fav;
    load_favorites(FAV_PASSWORDS, &fav);
    for (size_t i = 0; i < s_place_count; i++) {
        const kp_entry_t *e = vault_entry(i);
        uint8_t id[8];
        s_places[i].entry = (uint16_t)i;
        if (e == NULL || fav.n == 0) continue;
        favorite_hash(e->uuid, strlen(e->uuid), id);
        s_places[i].favorite = find_favorite(&fav, id) < fav.n;
    }
    if (s_place_count > 1) qsort(s_places, s_place_count, sizeof *s_places, by_title);
    size_t start = 0;
    while (s_list_index != SIZE_MAX && start < s_place_count && s_places[start].entry != s_list_index) start++;
    const ui_passwords_t list = {.count = s_place_count, .item = list_item, .on_open = open_place,
                                 .on_favorite = favorite_place, .on_back = show_home};
    ui_passwords_screen_show(&list, s_list_index != SIZE_MAX ? start : 0);
}

static void show_passwords_first(void)
{
    s_list_index = SIZE_MAX;  // the first page
    show_passwords();
}

// ----------------------------------------------------------------- home ---

static void show_generator(void)
{
    app_generator_show(show_home);
}

static void show_macros(void)
{
    app_macros_show(show_home);
}

static void show_bluetooth(void)
{
    app_bluetooth_show(show_home);
}

static void dev_mode_turn_on(void)
{
    if (dev_mode_set(true) == ESP_OK) {
        show_home();
    } else {
        ui_message_screen_show("Dev Mode", "It couldn't be turned on. Is the Sticky's clock set?", "Home", show_home);
    }
}

static void dev_mode_turn_off(void)
{
    if (dev_mode_set(false) == ESP_OK) {
        show_home();
    } else {
        ui_message_screen_show("Dev Mode", "It's off for now, but that couldn't be saved. Please try again.",
                               "Home", show_home);
    }
}

static void show_dev_mode(void)
{
    if (dev_mode_on()) {
        ui_message_screen_show2("Dev Mode", "Dev Mode is on: USB works while the Sticky is locked.", "Turn Off",
                                dev_mode_turn_off, "Back", show_home);
    } else {
        ui_message_screen_show2("Dev Mode",
                                "Anyone with a USB cable can then read the log and copy, replace or delete the "
                                "files, even while the Sticky is locked. Your PIN is still needed to open the "
                                "vault.\n\nIt turns itself off after 24 hours.",
                                "Turn On", dev_mode_turn_on, "Back", show_home);
    }
}

void app_lock(void)
{
    s_lock_after = s_job_running;
    s_key_stop = true;
    if (s_job_running) return;
    bsp_run_wipe_hooks();  // the vault, codes, PIN, generated password, waiting typing jobs...
    ble_keyboard_status_t bt;
    ble_keyboard_status(&bt);
    if (bt.pairing) ble_keyboard_pair(false);
    app_start();
}

// Auto-Lock (Tom, 2027-01-01): on a desk the Sticky stays open while it is used, and
// this is the net for when its owner forgets to lock it.
static const struct {
    uint16_t minutes;
    const char *name;
} k_idle[] = {{5, "5 minutes"}, {30, "30 minutes"}, {60, "1 hour"}, {240, "4 hours"}, {0, "Never"}};
#define IDLE_CHOICES (sizeof k_idle / sizeof k_idle[0])
#define LOCK_NS "lock"
static size_t s_idle = 1;
// When the phone with the app leaves (Tom, 2027-01-01).
static const struct {
    int limit;
    const char *name;
} k_away[] = {{AWAY_ROOM_DBM, "Leaves the room"}, {AWAY_FLOOR_DBM, "Leaves the floor"}, {0, "Off"}};
#define AWAY_CHOICES (sizeof k_away / sizeof k_away[0])
static size_t s_away;

static void load_idle(void)
{
    static bool loaded;
    if (loaded) return;
    loaded = true;
    nvs_handle_t nvs;
    uint16_t minutes;
    uint8_t away;
    if (nvs_open(LOCK_NS, NVS_READONLY, &nvs) != ESP_OK) return;
    if (nvs_get_u16(nvs, "minutes", &minutes) == ESP_OK) {
        for (size_t i = 0; i < IDLE_CHOICES; i++) {
            if (k_idle[i].minutes == minutes) s_idle = i;
        }
    }
    if (nvs_get_u8(nvs, "phone", &away) == ESP_OK && away < AWAY_CHOICES) s_away = away;
    nvs_close(nvs);
}

int64_t app_auto_lock_us(void)
{
    load_idle();
    return k_idle[s_idle].minutes * 60 * 1000000LL;
}

static void pick_idle(size_t index)
{
    s_idle = index;
    nvs_handle_t nvs;
    if (nvs_open(LOCK_NS, NVS_READWRITE, &nvs) == ESP_OK) {
        if (nvs_set_u16(nvs, "minutes", k_idle[index].minutes) == ESP_OK) nvs_commit(nvs);
        nvs_close(nvs);
    }
    show_auto_lock();
}

static void pick_away(size_t index)
{
    s_away = index;
    nvs_handle_t nvs;
    if (nvs_open(LOCK_NS, NVS_READWRITE, &nvs) == ESP_OK) {
        if (nvs_set_u8(nvs, "phone", (uint8_t)index) == ESP_OK) nvs_commit(nvs);
        nvs_close(nvs);
    }
    show_auto_lock();
}

bool app_phone_left(void)
{
    static phone_away_t state;
    load_idle();
    return phone_away_step(&state, vault_is_unlocked(), ble_keyboard_phone_signal(), k_away[s_away].limit);
}

static void pick_auto_lock(size_t index)
{
    if (index == 0) {
        const char *names[IDLE_CHOICES];
        for (size_t i = 0; i < IDLE_CHOICES; i++) names[i] = k_idle[i].name;
        ui_choice_screen_show("Lock After No Taps For", names, IDLE_CHOICES, s_idle, pick_idle, show_auto_lock);
    } else if (index == 2) {
        show_phone_key();
    } else {
        const char *names[AWAY_CHOICES];
        for (size_t i = 0; i < AWAY_CHOICES; i++) names[i] = k_away[i].name;
        ui_choice_screen_show("Lock When My Phone", names, AWAY_CHOICES, s_away, pick_away, show_auto_lock);
    }
}

static void show_auto_lock(void)
{
    load_idle();
    char text[3][40];
    snprintf(text[0], sizeof text[0], "Lock after no taps: %s", k_idle[s_idle].name);
    snprintf(text[1], sizeof text[1], "Lock when phone: %s", k_away[s_away].name);
    const bool phone = vault_phones(NULL) > 0, key = vault_keys() > 0;
    snprintf(text[2], sizeof text[2], "Unlock with: %s", phone && key ? "PIN + phone or key" : phone ? "PIN + phone" : key ? "PIN + security key" : "PIN only");
    const char *const labels[3] = {text[0], text[1], text[2]};
    ui_choice_screen_show("Lock Settings", labels, 3, SIZE_MAX, pick_auto_lock, show_home);
}

bool app_busy(void)
{
    return s_job_running;
}

void app_vault_file_changed(void)
{
    ESP_LOGI(TAG, "vault file changed over USB: locking");
    scan_stop();
    free_codes();
    vault_lock();
    if (vault_probe() == VAULT_HAS_PIN) {
        // The new file has a new key derivation salt, so this unlock runs
        // the slow step once; a changed master password is asked for then.
        show_pin_entry("New vault file: this unlock takes longer.");
    } else {
        app_start();
    }
}

static void show_home(void)
{
    ui_set_home(show_home);
    static const ui_home_actions_t actions = {
        .codes = show_codes,
        .passwords = show_passwords_first,
        .macros = show_macros,
        .bluetooth = show_bluetooth,
        .generator = show_generator,
        .lock = app_lock,
        .auto_lock = show_auto_lock,
        .dev_mode = show_dev_mode,
    };
    char status[120];
    int len = snprintf(status, sizeof(status), "%u passwords", (unsigned)vault_entry_count());
    bsp_battery_t battery;
    if (bsp_battery_read(&battery) == ESP_OK) {
        len += snprintf(status + len, sizeof(status) - (size_t)len, "  -  Battery %u%%", battery.percent);
    }
    int64_t now;
    if (!app_clock_now(&now)) {
        len += snprintf(status + len, sizeof(status) - (size_t)len, "  -  Clock not set");
    }
    // Second line: how long the slow step of the unlock took last time it
    // ran (after a file change), so the KeePass rounds can be tuned.
    const uint32_t ms = vault_full_unlock_ms();
    if (ms > 0) {
        snprintf(status + len, sizeof(status) - (size_t)len, "\nFull unlock (after a file change): %u s",
                 (unsigned)((ms + 500) / 1000));
    }
    ui_home_screen_show(status, dev_mode_on(), &actions);
}

void app_wipe(void)
{
    ui_lock();  // The 2FA page's timer reads the codes.
    free_codes();
    ui_unlock();
    wipe(s_new_pin, sizeof(s_new_pin));
    wipe(s_job.secret, sizeof(s_job.secret));
}

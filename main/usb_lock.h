// Sticky Vault - when the USB commands that read or change something work
// (v0.24.0): while the vault is unlocked, or while Dev Mode is on.
//
// Dev Mode (Tom, 2026-12-31) leaves USB open while the Sticky is locked, for
// working on the firmware. It can only be turned on from the home page of an
// unlocked Sticky, is kept across restarts (opening the USB port can restart
// it), shows on the PIN page and the lock screen, and ends by itself after
// DEV_MODE_HOURS. It never opens the vault: the PIN is still needed for that.
#pragma once

#include <stdbool.h>

#include "esp_err.h"

#define DEV_MODE_HOURS 24
#define USB_LOCKED_TEXT "Unlock the Sticky first."  // the web page looks for this

// After NVS and the clock, before console_start().
void dev_mode_init(void);
bool dev_mode_on(void);
// On: ESP_ERR_INVALID_STATE while locked or with the clock not set.
esp_err_t dev_mode_set(bool on);
// From the main loop: ends Dev Mode when its time is up.
void dev_mode_tick(void);

// Unlocked or Dev Mode.
bool usb_access_open(void);

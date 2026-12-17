// Sticky Vault - sets the clock over Wi-Fi (SNTP), at most once a day.
//
// No Wi-Fi setup of its own: while the vault is open, the Wi-Fi networks
// are the vault's entries whose URL is "wifi:<network name>" (the same
// entries the QR Code key turns into a Wi-Fi join code), so the Wi-Fi
// password stays in the encrypted vault. Wi-Fi is on only for the few
// seconds a sync takes (station only, nothing listens), then switched off
// and its memory freed. The clock chip (PCF8563) keeps time in between.
#pragma once

#include <stdbool.h>
#include <stdint.h>

// Call from the main loop; starts a sync in the background when one is due.
void clock_sync_tick(void);

// For the home page: unix time of the last Wi-Fi sync, 0 = never.
int64_t clock_sync_last(void);

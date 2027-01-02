// The 2FA code of a KeePass entry, whichever program set it up: KeePassXC ("otp"), KeePass
// 2.47 or newer ("TimeOtp-...", https://keepass.info/help/base/placeholders.html#otp) or
// older plugins ("TOTP Seed"). Plain C, host-tested.
#pragma once

#include <stdbool.h>

#include "kp_db.h"
#include "totp.h"

#ifdef __cplusplus
extern "C" {
#endif

bool kp_entry_has_totp(const kp_entry_t *e);

// As totp_from_otp_field(): the key goes into `secret`, which out->secret points at.
esp_err_t kp_entry_totp(const kp_entry_t *e, uint8_t *secret, size_t secret_size, totp_params_t *out);

#ifdef __cplusplus
}
#endif

// Sticky Vault - the last 32 KB of the log, kept on the Sticky (v0.18.6) so
// a failure can be read afterwards, not only while the flasher's log box was
// open (Tom had no log of a failed pairing). Kept in PSRAM across restarts
// and copied to the card (vault/log.txt) each minute and before sleep, so
// it survives sleep and power off too. Logs never hold secrets (CLAUDE.md), so neither does it.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Start keeping log lines (first thing in app_main, after the power latch).
void log_ring_start(void);
// After the card is ready: when the power was off (or the Sticky slept),
// put the card's copy (vault/log.txt) back in front of this run's lines.
void log_ring_load_saved(void);
// Write the log to the card's vault/log.txt (only if new lines came).
// Also a wipe hook: before sleep and restart.
void log_ring_save(void);
// From the main loop: saves at most once a minute.
void log_ring_tick(void);
// Print everything kept, between "---- the Sticky's log ----" and
// "---- end of the Sticky's log ----" (USB command "logdump").
void log_ring_dump(void);

#ifdef __cplusplus
}
#endif

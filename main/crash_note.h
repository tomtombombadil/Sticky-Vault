// Sticky Vault - remembers where a crash happened, for the next start's log.
#pragma once

// Logs the last crash, if there was one, and gets ready for the next. Only
// code addresses are kept, never registers, stack contents or text, so no
// secret can end up in it.
void crash_note_report(void);

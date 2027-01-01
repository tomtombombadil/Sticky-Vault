// Sticky Vault - remembers where a crash happened. See crash_note.h.
//
// The crash details only go out on USB at that moment, when nobody listens.
// esp_panic_handler is wrapped (-Wl,--wrap in CMakeLists.txt): the call chain
// goes into RTC memory, which survives the restart (not a power off).
// Decode: xtensa-esp32s3-elf-addr2line -pfiaC -e build/sticky_vault.elf <addresses>
#include "crash_note.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_cpu_utils.h"
#include "esp_debug_helpers.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_private/panic_internal.h"
#include "xtensa_context.h"

#define CRASH_MAGIC 0x53564352u
#define CRASH_DEPTH 16

static RTC_NOINIT_ATTR struct {
    uint32_t magic;
    uint32_t core, cause, count;
    uint32_t pc[CRASH_DEPTH];
    char build[9];  // start of the crashed firmware's ELF SHA-256
} s_crash;

void __real_esp_panic_handler(panic_info_t *info);

void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t *info)
{
    if (s_crash.magic != CRASH_MAGIC && info->frame != NULL) {  // the first one counts
        const XtExcFrame *f = (const XtExcFrame *)info->frame;
        s_crash.core = (uint32_t)info->core;
        s_crash.cause = (uint32_t)f->exccause;
        s_crash.count = 0;
        s_crash.magic = CRASH_MAGIC;
        esp_backtrace_frame_t at = {.pc = (uint32_t)f->pc, .sp = (uint32_t)f->a1, .next_pc = (uint32_t)f->a0,
                                    .exc_frame = f};
        for (int i = 0; i < CRASH_DEPTH; i++) {
            s_crash.pc[i] = esp_cpu_process_stack_pc(at.pc);
            s_crash.count = (uint32_t)i + 1;
            if (at.next_pc == 0 || !esp_backtrace_get_next_frame(&at)) break;
        }
    }
    __real_esp_panic_handler(info);
}

void crash_note_report(void)
{
    if (s_crash.magic == CRASH_MAGIC && s_crash.count <= CRASH_DEPTH) {
        s_crash.build[8] = 0;
        char line[CRASH_DEPTH * 11 + 1] = "";
        for (uint32_t i = 0; i < s_crash.count; i++) {
            snprintf(line + strlen(line), sizeof line - strlen(line), " 0x%08" PRIx32, s_crash.pc[i]);
        }
        ESP_LOGW("crash", "build %s, core %" PRIu32 ", cause %" PRIu32 ", at%s", s_crash.build, s_crash.core,
                 s_crash.cause, line);
    }
    s_crash.magic = 0;
    esp_app_get_elf_sha256(s_crash.build, sizeof s_crash.build);
}

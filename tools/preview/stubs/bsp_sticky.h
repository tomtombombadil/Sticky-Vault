// Preview stand-in for the board header: only what the screens use.
#pragma once
typedef void (*bsp_wipe_hook_t)(void);
static inline int bsp_register_wipe_hook(bsp_wipe_hook_t hook) { (void)hook; return 0; }

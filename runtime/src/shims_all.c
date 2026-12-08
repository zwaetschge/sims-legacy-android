/* shims_all.c - register every Win32 / Vulkan / DirectSound / Steam shim module for The Sims Legacy Collection. */
#include "tmrt.h"
void tm_k32_core_register(void);
void tm_k32_str_register(void);
void tm_k32_file_register(void);
void tm_misc_register(void);
void tm_net_register(void);
void ac_win32_register(void);
void ac_dsound_register(void);
void sims_compat_register(void);
void sims_vk32_register(void);

void tm_shims_register_all(void) {
    tm_k32_core_register();
    tm_k32_str_register();
    tm_k32_file_register();
    tm_misc_register();
    tm_net_register();
    ac_win32_register();
    ac_dsound_register();
    sims_compat_register();
    sims_vk32_register();
}

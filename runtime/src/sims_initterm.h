#pragma once
#include "tmrt.h"

/* PE32 CRT tables are half-open ranges of 32-bit function pointers.
 * Only the C initializer table has a return value. */
static uint32_t sims_run_initializers(uint32_t first, uint32_t end, int check_result) {
    for (uint32_t p = first; p < end; p += 4) {
        uint32_t fn = rd32(p);
        if (!fn) continue;
        uint32_t result = tm_call_guest(fn, 0);
        if (check_result && result) return result;
    }
    return 0;
}

static void sims_initterm(void) {
    sims_run_initializers(ARG(0), ARG(1), 0);
    RETC(0);
}

static void sims_initterm_e(void) {
    uint32_t result = sims_run_initializers(ARG(0), ARG(1), 1);
    RETC(result);
}

static void sims_register_initializers(void) {
    static const tm_shim_def defs[] = {
        { "msvcrt.dll", "_initterm", sims_initterm },
        { "ucrtbase.dll", "_initterm", sims_initterm },
        { "ucrtbase.dll", "_initterm_e", sims_initterm_e },
        { "api-ms-win-crt-runtime-l1-1-0.dll", "_initterm", sims_initterm },
        { "api-ms-win-crt-runtime-l1-1-0.dll", "_initterm_e", sims_initterm_e },
    };
    tm_register_shims(defs, sizeof defs / sizeof defs[0]);
}

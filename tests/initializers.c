/* Run from the repository root with sh tests/initializers.sh */
#include "sims_initterm.h"
#include <assert.h>
#include <stdlib.h>

static unsigned char memory[0x98a000];
ptrdiff_t g_mem_base;
__thread recomp_cpu_t g_cpu;
int tm_log_level;
void tm_log(int level, const char *fmt, ...) { (void)level; (void)fmt; }
void tm_fatal(const char *fmt, ...) { (void)fmt; abort(); }
extern int tm_lookup_import_jit(uint32_t, tm_shim_fn *, uint32_t *);

static unsigned calls;
static uint32_t failure;
uint32_t tm_call_guest(uint32_t fn, int nargs, ...) {
    assert(!nargs && ++calls <= 3 && fn == calls * 16);
    return calls == 2 ? failure : 0;
}

static void run(const char *dll, const char *name, unsigned slots, unsigned expected, uint32_t result) {
    uint32_t va = tm_import_va(dll, name, 0), target = 0;
    tm_shim_fn shim = NULL;
    assert(va && va == tm_proc_address(dll, name));
    assert(tm_lookup_import_jit(va, &shim, &target) == 1 && shim);
    calls = 0;
    g_esp = 0x1000;
    wr32(g_esp, 0x12345678);
    wr32(g_esp + 4, 0x97b15c);
    wr32(g_esp + 8, 0x97b15c + slots * 4);
    shim();
    assert(calls == expected && g_eax == result && g_esp == 0x1004);
    assert(rd32(0x1000) == 0x12345678);
}

int main(void) {
    g_mem_base = (ptrdiff_t)memory;
    sims_register_initializers();
    const char *api = "api-ms-win-crt-runtime-l1-1-0.dll";
    wr32(0x97b15c, 16);
    wr32(0x97b160, 0);
    wr32(0x97b164, 32);
    wr32(0x97b168, 48);
    run(api, "_initterm_e", 0, 0, 0);
    run(api, "_initterm_e", 3, 2, 0);
    failure = 0xfffffffeu;
    run(api, "_initterm_e", 4, 2, failure);
    run("UCRTBASE.DLL", "_initterm_e", 4, 2, failure);
    run(api, "_initterm", 4, 3, 0);
    run("msvcrt.dll", "_initterm", 4, 3, 0);
}

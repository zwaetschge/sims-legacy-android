/*
 * sims_compat.c - Win32 / Steamworks / GDI32 / USER32 / KERNEL32 / OLEAUT32 /
 * ADVAPI32 / VERSION / WINMM / WININET / SHELL32 / IMM32 / MSVFW32 / DWMAPI / MSVCRT
 * shims for The Sims Legacy Collection (Sims.exe, x86-32).
 */
#define _GNU_SOURCE
#include "tmrt.h"
#include <ctype.h>

extern void tm_user32_post_input(uint32_t msg, uint32_t wp, uint32_t lp);
extern void tm_user32_client_size(int *w, int *h);
extern uint32_t tm_k32_open_ansi(const char *fn, uint32_t access, uint32_t disp);
extern void tm_register_data_import(const char *dll, const char *name, uint32_t guest_va);
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

/* Multi-PE JIT modules loaded from the user's game folder (ijl10 before gimex). */
const tm_lifted_module tm_lifted_modules[] = {
    { "ijl10.dll", 0x60100000u, NULL, 0 },
    { "gimex.dll", 0x60000000u, NULL, 0 },
    { NULL, 0, NULL, 0 }
};

/* Helper: stub returning constant value for stdcall N args */
#define STUB0(name, val, n) static void shim_##name(void) { RET((uint32_t)(val), (n)); }

/* ======================== KERNEL32 additions ======================== */
static void shim_GetProcessHeaps(void) {
    uint32_t n = ARG(0), buf = ARG(1);
    if (n >= 1 && buf) wr32(buf, tm_heap_process());
    RET(1, 2);
}
static void shim_GetTempPathW(void) {
    uint32_t cap = ARG(0), buf = ARG(1);
    const char *p = "C:\\Temp\\";
    uint32_t len = (uint32_t)strlen(p);
    if (buf && cap > len) tm_u2w(p, buf, (int)cap);
    RET(len, 2);
}
static void shim_GetTempFileNameA(void) {
    const char *dir = ARGS(0), *pfx = ARGS(1);
    uint32_t uniq = ARG(2), out = ARG(3);
    static uint32_t seq = 1;
    uint32_t id = uniq ? uniq : seq++;
    if (out) snprintf((char *)G2H(out), 260, "%s\\%s%04X.tmp", dir ? dir : "C:\\Temp", pfx ? pfx : "sim", id & 0xFFFF);
    RET(id, 4);
}
static void shim_GetProcessWorkingSetSize(void) {
    uint32_t pmin = ARG(1), pmax = ARG(2);
    if (pmin) wr32(pmin, 32u << 20);
    if (pmax) wr32(pmax, 512u << 20);
    RET(1, 3);
}
STUB0(SetProcessWorkingSetSize, 1, 3)
static void shim_GetComputerNameA(void) {
    uint32_t buf = ARG(0), plen = ARG(1);
    const char *nm = "SIMS-ANDROID";
    uint32_t len = (uint32_t)strlen(nm);
    if (buf && plen && rd32(plen) > len) { memcpy(G2H(buf), nm, len + 1); wr32(plen, len); RET(1, 2); }
    RET(0, 2);
}
static void shim_GetDiskFreeSpaceA(void) {
    if (ARG(1)) wr32(ARG(1), 8);      /* sectors/cluster */
    if (ARG(2)) wr32(ARG(2), 512);    /* bytes/sector */
    if (ARG(3)) wr32(ARG(3), 1000000);/* free clusters (~4 GB) */
    if (ARG(4)) wr32(ARG(4), 2000000);/* total clusters */
    RET(1, 5);
}
static void shim_GetVolumeInformationA(void) {
    if (ARG(1) && ARG(2)) snprintf((char *)G2H(ARG(1)), ARG(2), "SIMS");
    if (ARG(3)) wr32(ARG(3), 0x51452026u);
    if (ARG(4)) wr32(ARG(4), 255);
    if (ARG(5)) wr32(ARG(5), 0x0000000Fu);
    if (ARG(6) && ARG(7)) snprintf((char *)G2H(ARG(6)), ARG(7), "NTFS");
    RET(1, 8);
}
static void shim_lstrcmpiA(void) {
    const char *a = ARGS(0), *b = ARGS(1);
    RET((uint32_t)strcasecmp(a ? a : "", b ? b : ""), 2);
}
static void shim_lstrcpynA(void) {
    uint32_t dst = ARG(0); const char *src = ARGS(1); int n = (int)ARG(2);
    if (dst && n > 0) {
        char *d = (char *)G2H(dst);
        if (src) { strncpy(d, src, (size_t)(n - 1)); d[n - 1] = 0; } else d[0] = 0;
    }
    RET(dst, 3);
}
static void shim_lstrlenA(void) { const char *s = ARGS(0); RET(s ? (uint32_t)strlen(s) : 0, 1); }
static void shim_GlobalFree(void) { uint32_t p = ARG(0); if (p) tm_gfree(p); RET(0, 1); }
static void shim_GlobalSize(void) { uint32_t p = ARG(0); RET(p ? tm_heap_size(tm_heap_process(), 0, p) : 0, 1); }
static void shim_LocalAlloc(void) {
    uint32_t fl = ARG(0), sz = ARG(1);
    uint32_t p = tm_galloc(sz ? sz : 1);
    if (p && (fl & 0x40)) memset(G2H(p), 0, sz);
    RET(p, 2);
}
static void shim_MoveFileExA(void) {
    const char *s = ARGS(0), *d = ARGS(1);
    char hs[1024], hd[1024];
    if (!s || !d || tm_path_to_host(s, hs, sizeof hs) < 0 || tm_path_to_host(d, hd, sizeof hd) < 0) RET(0, 3);
    RET(rename(hs, hd) == 0 ? 1 : 0, 3);
}
static void shim_OpenFile(void) {
    const char *fn = ARGS(0); uint32_t of = ARG(1), style = ARG(2);
    char host[1024];
    if (!fn || tm_path_to_host(fn, host, sizeof host) < 0) RET(0xFFFFFFFFu, 3);
    if (of) { wr8(of, 136); snprintf((char *)G2H(of + 8), 128, "%s", fn); }
    if (style & 0x4000) { struct stat st; RET(stat(host, &st) == 0 ? 1 : 0xFFFFFFFFu, 3); }
    uint32_t access = (style & 2) ? 0xC0000000u : (style & 1) ? 0x40000000u : 0x80000000u;
    uint32_t disp   = (style & 0x1000) ? 2u : 3u;
    RET(tm_k32_open_ansi(fn, access, disp), 3);
}
static void shim__lclose(void) {
    uint32_t h = ARG(0);
    RET(tm_handle_close(h) ? 0u : 0xFFFFFFFFu, 1);
}
STUB0(UnlockFileEx, 1, 5)
STUB0(QueueUserAPC, 1, 3)
STUB0(FlushInstructionCache, 1, 3)
STUB0(FlushProcessWriteBuffers, 0, 0)
STUB0(GetCurrentProcessorNumber, 0, 0)
STUB0(CreateProcessW, 0, 10)
STUB0(OpenProcess, 0, 3)
STUB0(GetExitCodeProcess, 0, 2)
STUB0(VirtualAllocEx, 0, 5)
STUB0(VirtualProtectEx, 0, 5)
STUB0(WriteProcessMemory, 0, 5)
STUB0(ReadProcessMemory, 0, 5)
STUB0(VirtualQueryEx, 0, 4)
static void shim_CreateNamedPipeW(void) {
    tm_object *o = (tm_object *)calloc(1, sizeof *o);
    o->kind = TMO_MISC;
    RET(tm_handle_new(o), 8);
}
static void shim_CreatePipe(void) {
    uint32_t hr = ARG(0), hw = ARG(1);
    tm_object *or_ = (tm_object *)calloc(1, sizeof *or_); or_->kind = TMO_MISC;
    tm_object *ow_ = (tm_object *)calloc(1, sizeof *ow_); ow_->kind = TMO_MISC;
    if (hr) wr32(hr, tm_handle_new(or_));
    if (hw) wr32(hw, tm_handle_new(ow_));
    RET(1, 4);
}
STUB0(WaitNamedPipeW, 0, 2)
STUB0(GetNamedPipeInfo, 0, 5)
STUB0(SetNamedPipeHandleState, 1, 4)
STUB0(TransactNamedPipe, 0, 7)
STUB0(ReadConsoleW, 0, 5)
STUB0(CreateSymbolicLinkW, 0, 3)
STUB0(CreateHardLinkW, 0, 3)
STUB0(DeviceIoControl, 0, 8)
STUB0(SetFileInformationByHandle, 1, 4)
STUB0(SetEnvironmentVariableW, 1, 2)
static void shim_FormatMessageW(void) {
    uint32_t out = ARG(4), cap = ARG(5);
    if (out && cap > 4) tm_u2w("err", out, (int)cap);
    RET(3, 7);
}
extern void tm_exit_thread(uint32_t code);
static void shim_FreeLibraryAndExitThread(void) {
    uint32_t code = ARG(1);
    tm_set_last_error(0);
    tm_exit_thread(code);
}
static void shim_FreeLibraryWhenCallbackReturns(void) { RET(0, 2); }
static void shim_InterlockedFlushSList(void) {
    uint32_t hdr = ARG(0);
    uint32_t first = hdr ? rd32(hdr) : 0;
    if (hdr) { wr32(hdr, 0); wr16(hdr + 4, 0); }
    RET(first, 1);
}
/* SRW locks + ConditionVariable + InitOnce (safe under tmrt cooperative machine lock) */
static pthread_mutex_t g_srw_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_srw_cv = PTHREAD_COND_INITIALIZER;
static void shim_AcquireSRWLockExclusive(void) { uint32_t p = ARG(0); if (p) wr32(p, 1); RET(0, 1); }
static void shim_ReleaseSRWLockExclusive(void) { uint32_t p = ARG(0); if (p) wr32(p, 0); RET(0, 1); }
static void shim_TryAcquireSRWLockExclusive(void) { uint32_t p = ARG(0); if (!p || rd32(p)) RET(0, 1); wr32(p, 1); RET(1, 1); }
static void shim_AcquireSRWLockShared(void) { RET(0, 1); }
static void shim_ReleaseSRWLockShared(void) { RET(0, 1); }
static void shim_TryAcquireSRWLockShared(void) { RET(1, 1); }
static void shim_SleepConditionVariableSRW(void) {
    uint32_t ms = ARG(2);
    TM_BLOCKING_BEGIN();
    pthread_mutex_lock(&g_srw_mu);
    if (ms == 0xFFFFFFFFu) {
        pthread_cond_wait(&g_srw_cv, &g_srw_mu);
    } else {
        struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += ms / 1000;
        ts.tv_nsec += (long)(ms % 1000) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
        pthread_cond_timedwait(&g_srw_cv, &g_srw_mu, &ts);
    }
    pthread_mutex_unlock(&g_srw_mu);
    TM_BLOCKING_END();
    RET(1, 4);
}
static void shim_WakeAllConditionVariable(void) {
    pthread_mutex_lock(&g_srw_mu);
    pthread_cond_broadcast(&g_srw_cv);
    pthread_mutex_unlock(&g_srw_mu);
    RET(0, 1);
}
static void shim_InitOnceExecuteOnce(void) {
    uint32_t once = ARG(0), fn = ARG(1), param = ARG(2), ctx = ARG(3);
    if (!once) RET(0, 4);
    uint32_t st = rd32(once);
    if (st & 2) {
        if (ctx) wr32(ctx, st & ~3u);
        RET(1, 4);
    }
    uint32_t tmp_ctx = tm_galloc(4);
    wr32(tmp_ctx, 0);
    uint32_t ok = fn ? tm_call_guest(fn, 3, once, param, tmp_ctx) : 1;
    uint32_t outv = rd32(tmp_ctx);
    tm_gfree(tmp_ctx);
    if (ok) {
        wr32(once, (outv & ~3u) | 2u);
        if (ctx) wr32(ctx, outv);
        RET(1, 4);
    }
    RET(0, 4);
}
static void shim_CreateEventExW(void) {
    /* CreateEventExW(sa, name, flags, access) -> flags bit 0 = manual, bit 1 = initial */
    uint32_t fl = ARG(2);
    tm_object *o = (tm_object *)calloc(1, sizeof *o);
    o->kind = TMO_EVENT;
    o->manual_reset = (fl & 1) ? 1 : 0;
    o->signaled = (fl & 2) ? 1 : 0;
    RET(tm_handle_new(o), 4);
}
static void shim_CompareStringEx(void) {
    uint32_t fl = ARG(1), s1 = ARG(2), n1 = ARG(3), s2 = ARG(4), n2 = ARG(5);
    char b1[512], b2[512];
    tm_w2u_n(s1, (int)n1, b1, sizeof b1);
    tm_w2u_n(s2, (int)n2, b2, sizeof b2);
    int r = (fl & 1) ? strcasecmp(b1, b2) : strcmp(b1, b2);
    RET(r < 0 ? 1 : r > 0 ? 3 : 2, 9);
}
static void shim_LCMapStringEx(void) {
    uint32_t fl = ARG(1), src = ARG(2), slen = ARG(3), dst = ARG(4), dcap = ARG(5);
    if (!src) RET(0, 9);
    int n = (int)slen;
    if (n < 0) { n = 0; while (rd16(src + (uint32_t)n * 2)) n++; n++; }
    if (!dst || !dcap) RET((uint32_t)n, 9);
    int c = n < (int)dcap ? n : (int)dcap;
    for (int i = 0; i < c; i++) {
        uint16_t ch = rd16(src + (uint32_t)i * 2);
        if ((fl & 0x100) && ch >= 'A' && ch <= 'Z') ch += 32;
        else if ((fl & 0x200) && ch >= 'a' && ch <= 'z') ch -= 32;
        wr16(dst + (uint32_t)i * 2, ch);
    }
    RET((uint32_t)c, 9);
}
static void shim_GetLocaleInfoEx(void) {
    uint32_t lctype = ARG(1), dst = ARG(2), cap = ARG(3);
    const char *val = "en-US";
    if ((lctype & 0xFFFF) == 0x000D) val = "0";
    if (dst && cap > strlen(val)) tm_u2w(val, dst, (int)cap);
    RET((uint32_t)strlen(val) + 1, 4);
}
static void shim_GetDateFormatW(void) {
    uint32_t dst = ARG(4), cap = ARG(5);
    if (dst && cap > 10) tm_u2w("2026-01-01", dst, (int)cap);
    RET(11, 6);
}
static void shim_GetTimeFormatW(void) {
    uint32_t dst = ARG(4), cap = ARG(5);
    if (dst && cap > 8) tm_u2w("12:00:00", dst, (int)cap);
    RET(9, 6);
}
static void shim_SystemTimeToTzSpecificLocalTime(void) {
    if (ARG(1) && ARG(2)) memcpy(G2H(ARG(2)), G2H(ARG(1)), 16);
    RET(1, 3);
}
static void shim_SetCurrentDirectoryW(void) {
    char p[1024]; tm_w2u(ARG(0), p, sizeof p);
    TM_INFO("SetCurrentDirectoryW(%s)", p);
    RET(1, 1);
}
static void shim_SearchPathA(void) {
    const char *path = ARGS(0), *fn = ARGS(1); uint32_t cap = ARG(3), out = ARG(4), fp = ARG(5);
    char cand[1024], host[1024];
    snprintf(cand, sizeof cand, "%s\\%s", path ? path : "C:\\Sims", fn ? fn : "");
    if (tm_path_to_host(cand, host, sizeof host) == 0 && access(host, F_OK) == 0) {
        if (out && cap > strlen(cand)) {
            snprintf((char *)G2H(out), cap, "%s", cand);
            if (fp) { const char *sl = strrchr((const char *)G2H(out), '\\'); wr32(fp, sl ? out + (uint32_t)(sl + 1 - (const char *)G2H(out)) : out); }
        }
        RET((uint32_t)strlen(cand), 6);
    }
    RET(0, 6);
}
/* Threadpool Wait/Timer minimal stubs (used by Crashpad) */
STUB0(CreateThreadpoolWait, 0x5001, 3)
STUB0(SetThreadpoolWait, 0, 3)
STUB0(CloseThreadpoolWait, 0, 1)
STUB0(CreateThreadpoolTimer, 0x5002, 3)
STUB0(SetThreadpoolTimer, 0, 4)
STUB0(WaitForThreadpoolTimerCallbacks, 0, 2)
STUB0(CloseThreadpoolTimer, 0, 1)

/* ======================== USER32 additions ======================== */
static void shim_AdjustWindowRectEx(void) { RET(1, 4); }
STUB0(LoadIconA, 0x1001, 2)
STUB0(DestroyCursor, 1, 1)
STUB0(LoadCursorFromFileA, 0x1002, 1)
STUB0(SetProcessDPIAware, 1, 0)
STUB0(GetMenu, 0, 1)
static uint32_t g_capture_hwnd;
static void shim_ReleaseCapture(void) { g_capture_hwnd = 0; RET(1, 0); }
static void shim_SetCapture(void) { uint32_t old = g_capture_hwnd; g_capture_hwnd = ARG(0); RET(old, 1); }
STUB0(MoveWindow, 1, 6)
STUB0(GetClassInfoA, 0, 3)
STUB0(InvalidateRect, 1, 3)
STUB0(GetDoubleClickTime, 500, 0)
STUB0(FindWindowExA, 0, 4)
STUB0(SetWindowLongA, 0, 3)
STUB0(CreateMenu, 0x2001, 0)
STUB0(CreatePopupMenu, 0x2002, 0)
STUB0(DestroyMenu, 1, 1)
STUB0(AppendMenuA, 1, 4)
STUB0(RemoveMenu, 1, 3)
STUB0(GetMenuItemCount, 0, 1)
STUB0(GetMenuItemInfoA, 0, 4)
STUB0(SetMenuItemInfoA, 1, 4)
STUB0(TrackPopupMenu, 0, 7)
STUB0(InvertRect, 1, 2)
STUB0(FrameRect, 1, 3)
STUB0(FillRect, 1, 3)
STUB0(DrawTextA, 16, 5)
static void shim_PostMessageA(void) {
    tm_user32_post_input(ARG(1), ARG(2), ARG(3));
    RET(1, 4);
}
static void shim_MsgWaitForMultipleObjects(void) {
    uint32_t ms = ARG(3);
    if (ms && ms < 20) usleep(ms * 1000);
    else if (ms) usleep(1000);
    RET(ARG(0) /* WAIT_OBJECT_0 + nCount -> message available */, 5);
}
static void shim_EnumDisplayDevicesA(void) {
    uint32_t idx = ARG(1), dd = ARG(2);
    if (idx > 0 || !dd) RET(0, 4);
    snprintf((char *)G2H(dd + 4), 32, "\\\\.\\DISPLAY1");
    snprintf((char *)G2H(dd + 36), 128, "Vulkan Android Display");
    wr32(dd + 164, 5); /* ATTACHED_TO_DESKTOP | PRIMARY_DEVICE */
    RET(1, 4);
}
static void shim_EnumDisplaySettingsA(void) {
    uint32_t idx = ARG(1), dm = ARG(2);
    static const int modes[][2] = { {800,600}, {1024,768}, {1280,720}, {1280,800}, {1600,900}, {1920,1080} };
    int cw = 1280, ch = 720; tm_user32_client_size(&cw, &ch);
    if (!dm) RET(0, 3);
    int w = cw, h = ch;
    if (idx == 0xFFFFFFFFu || idx == 0xFFFFFFFEu) { w = cw; h = ch; }
    else if (idx < 6) { w = modes[idx][0]; h = modes[idx][1]; }
    else RET(0, 3);
    wr32(dm + 40, 0x001C0000u); /* DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY */
    wr32(dm + 104, 32);
    wr32(dm + 108, (uint32_t)w);
    wr32(dm + 112, (uint32_t)h);
    wr32(dm + 120, 60);
    RET(1, 3);
}
static void shim_GetMonitorInfoA(void) {
    uint32_t mi = ARG(1);
    int w = 1280, h = 720; tm_user32_client_size(&w, &h);
    if (mi) {
        wr32(mi + 4, 0); wr32(mi + 8, 0); wr32(mi + 12, (uint32_t)w); wr32(mi + 16, (uint32_t)h);
        wr32(mi + 20, 0); wr32(mi + 24, 0); wr32(mi + 28, (uint32_t)w); wr32(mi + 32, (uint32_t)h);
        wr32(mi + 36, 1); /* MONITORINFOF_PRIMARY */
    }
    RET(1, 2);
}
/* Win32 RECT helpers */
static void shim_PtInRect(void) {
    uint32_t r = ARG(0); int32_t x = (int32_t)ARG(1), y = (int32_t)ARG(2);
    if (!r) RET(0, 3);
    int32_t l = (int32_t)rd32(r), t = (int32_t)rd32(r+4), ri = (int32_t)rd32(r+8), b = (int32_t)rd32(r+12);
    RET((x >= l && x < ri && y >= t && y < b) ? 1 : 0, 3);
}
static void shim_IsRectEmpty(void) {
    uint32_t r = ARG(0);
    if (!r) RET(1, 1);
    RET(((int32_t)rd32(r) >= (int32_t)rd32(r+8) || (int32_t)rd32(r+4) >= (int32_t)rd32(r+12)) ? 1 : 0, 1);
}
static void shim_OffsetRect(void) {
    uint32_t r = ARG(0); int32_t dx = (int32_t)ARG(1), dy = (int32_t)ARG(2);
    if (r) {
        wr32(r, (uint32_t)((int32_t)rd32(r)+dx)); wr32(r+4, (uint32_t)((int32_t)rd32(r+4)+dy));
        wr32(r+8, (uint32_t)((int32_t)rd32(r+8)+dx)); wr32(r+12, (uint32_t)((int32_t)rd32(r+12)+dy));
    }
    RET(1, 3);
}
static void shim_InflateRect(void) {
    uint32_t r = ARG(0); int32_t dx = (int32_t)ARG(1), dy = (int32_t)ARG(2);
    if (r) {
        wr32(r, (uint32_t)((int32_t)rd32(r)-dx)); wr32(r+4, (uint32_t)((int32_t)rd32(r+4)-dy));
        wr32(r+8, (uint32_t)((int32_t)rd32(r+8)+dx)); wr32(r+12, (uint32_t)((int32_t)rd32(r+12)+dy));
    }
    RET(1, 3);
}
static void shim_IntersectRect(void) {
    uint32_t d = ARG(0), a = ARG(1), b = ARG(2);
    if (!d || !a || !b) RET(0, 3);
    int32_t l = (int32_t)rd32(a) > (int32_t)rd32(b) ? (int32_t)rd32(a) : (int32_t)rd32(b);
    int32_t t = (int32_t)rd32(a+4) > (int32_t)rd32(b+4) ? (int32_t)rd32(a+4) : (int32_t)rd32(b+4);
    int32_t ri = (int32_t)rd32(a+8) < (int32_t)rd32(b+8) ? (int32_t)rd32(a+8) : (int32_t)rd32(b+8);
    int32_t bt = (int32_t)rd32(a+12) < (int32_t)rd32(b+12) ? (int32_t)rd32(a+12) : (int32_t)rd32(b+12);
    if (l >= ri || t >= bt) { wr32(d,0); wr32(d+4,0); wr32(d+8,0); wr32(d+12,0); RET(0, 3); }
    wr32(d,(uint32_t)l); wr32(d+4,(uint32_t)t); wr32(d+8,(uint32_t)ri); wr32(d+12,(uint32_t)bt);
    RET(1, 3);
}
static void shim_UnionRect(void) {
    uint32_t d = ARG(0), a = ARG(1), b = ARG(2);
    if (!d || !a || !b) RET(0, 3);
    int ea = (int32_t)rd32(a) >= (int32_t)rd32(a+8) || (int32_t)rd32(a+4) >= (int32_t)rd32(a+12);
    int eb = (int32_t)rd32(b) >= (int32_t)rd32(b+8) || (int32_t)rd32(b+4) >= (int32_t)rd32(b+12);
    if (ea && eb) { wr32(d,0); wr32(d+4,0); wr32(d+8,0); wr32(d+12,0); RET(0, 3); }
    if (ea) { memcpy(G2H(d), G2H(b), 16); RET(1, 3); }
    if (eb) { memcpy(G2H(d), G2H(a), 16); RET(1, 3); }
    int32_t l = (int32_t)rd32(a) < (int32_t)rd32(b) ? (int32_t)rd32(a) : (int32_t)rd32(b);
    int32_t t = (int32_t)rd32(a+4) < (int32_t)rd32(b+4) ? (int32_t)rd32(a+4) : (int32_t)rd32(b+4);
    int32_t ri = (int32_t)rd32(a+8) > (int32_t)rd32(b+8) ? (int32_t)rd32(a+8) : (int32_t)rd32(b+8);
    int32_t bt = (int32_t)rd32(a+12) > (int32_t)rd32(b+12) ? (int32_t)rd32(a+12) : (int32_t)rd32(b+12);
    wr32(d,(uint32_t)l); wr32(d+4,(uint32_t)t); wr32(d+8,(uint32_t)ri); wr32(d+12,(uint32_t)bt);
    RET(1, 3);
}
/* Simple guest-va sprintf for wsprintfA (cdecl!) and wvsprintfA (stdcall!) */
static int guest_vfmt(char *out, size_t cap, const char *fmt, uint32_t va_args) {
    size_t pos = 0; uint32_t ap = va_args;
    for (const char *p = fmt; p && *p && pos + 1 < cap; p++) {
        if (*p != '%') { out[pos++] = *p; continue; }
        char spec[32]; size_t sp = 0; spec[sp++] = '%';
        p++;
        while (*p && strchr("-+ #0123456789.*hlL", *p) && sp + 2 < sizeof spec) spec[sp++] = *p++;
        if (!*p) break;
        spec[sp++] = *p; spec[sp] = 0;
        char tmp[256]; tmp[0] = 0;
        if (*p == '%') { tmp[0] = '%'; tmp[1] = 0; }
        else if (*p == 's' || *p == 'S') {
            uint32_t s = rd32(ap); ap += 4;
            snprintf(tmp, sizeof tmp, "%s", s ? (const char *)G2H(s) : "(null)");
        } else if (*p == 'c' || *p == 'C') {
            uint32_t v = rd32(ap); ap += 4;
            snprintf(tmp, sizeof tmp, "%c", (char)v);
        } else {
            uint32_t v = rd32(ap); ap += 4;
            snprintf(tmp, sizeof tmp, spec, v);
        }
        size_t tl = strlen(tmp);
        if (pos + tl >= cap) tl = cap - 1 - pos;
        memcpy(out + pos, tmp, tl); pos += tl;
    }
    out[pos] = 0;
    return (int)pos;
}
static void shim_wsprintfA(void) {
    char *dst = (char *)G2H(ARG(0)); const char *fmt = ARGS(1);
    int n = dst && fmt ? guest_vfmt(dst, 1024, fmt, g_esp + 12) : 0;
    RETC((uint32_t)n); /* wsprintfA is cdecl! */
}
static void shim_wvsprintfA(void) {
    char *dst = (char *)G2H(ARG(0)); const char *fmt = ARGS(1); uint32_t ap = ARG(2);
    int n = dst && fmt ? guest_vfmt(dst, 1024, fmt, ap) : 0;
    RET((uint32_t)n, 3);
}

/* ======================== GDI32 additions ======================== */
STUB0(UnrealizeObject, 1, 1)
STUB0(SetMapMode, 1, 2)
STUB0(SetBkMode, 1, 2)
STUB0(SetBkColor, 0, 2)
STUB0(GetBkColor, 0, 1)
STUB0(DPtoLP, 1, 3)
STUB0(CreateFontA, 0x3001, 14)
STUB0(CreateFontIndirectW, 0x3002, 1)
STUB0(SelectPalette, 0x3003, 3)
STUB0(RealizePalette, 0, 1)
STUB0(CreatePalette, 0x3004, 1)
STUB0(GetSystemPaletteEntries, 0, 4)
STUB0(BitBlt, 1, 9)
STUB0(MoveToEx, 1, 4)
STUB0(LineTo, 1, 3)
STUB0(Ellipse, 1, 5)
STUB0(CreateSolidBrush, 0x3005, 1)
STUB0(CreatePen, 0x3006, 3)
STUB0(GetStockObject, 0x3007, 1)
STUB0(GetFontUnicodeRanges, 0, 2)
STUB0(EnumFontFamiliesExW, 1, 5)
static void shim_GetTextMetricsA(void) {
    uint32_t tm = ARG(1);
    if (tm) { memset(G2H(tm), 0, 56); wr32(tm+0, 16); wr32(tm+4, 13); wr32(tm+8, 3); wr32(tm+20, 8); wr32(tm+24, 16); }
    RET(1, 2);
}
static void shim_GetTextExtentPoint32A(void) {
    int len = (int)ARG(2); uint32_t sz = ARG(3);
    if (sz) { wr32(sz, (uint32_t)(len > 0 ? len * 8 : 8)); wr32(sz + 4, 16); }
    RET(1, 4);
}
static void shim_GetObjectA(void) {
    uint32_t cb = ARG(1), buf = ARG(2);
    if (buf && cb) memset(G2H(buf), 0, cb);
    RET(cb, 3);
}
static void shim_GetTextFaceW(void) {
    uint32_t cap = ARG(1), out = ARG(2);
    if (out && cap > 6) tm_u2w("Arial", out, (int)cap);
    RET(6, 3);
}

/* ======================== ADVAPI32 / VERSION / WINMM / WININET / SHELL32 / IMM32 / MSVFW32 / DWMAPI ======================== */
static void shim_RegOpenKeyA(void) { if (ARG(2)) wr32(ARG(2), 0x4001); RET(0, 3); }
static void shim_RegCreateKeyExA(void) { if (ARG(7)) wr32(ARG(7), 0x4001); if (ARG(8)) wr32(ARG(8), 2); RET(0, 9); }
STUB0(RegSetValueExA, 0, 6)
STUB0(RegEnumValueA, 259 /* ERROR_NO_MORE_ITEMS */, 8)
STUB0(BuildSecurityDescriptorW, 5, 9)
STUB0(BuildExplicitAccessWithNameW, 0, 5)
static void shim_ConvertStringSecurityDescriptorToSecurityDescriptorW(void) {
    uint32_t out_sd = ARG(2), out_sz = ARG(3);
    uint32_t sd = tm_galloc(64);
    if (sd) memset(G2H(sd), 0, 64);
    if (out_sd) wr32(out_sd, sd);
    if (out_sz) wr32(out_sz, 64);
    RET(1, 4);
}
static void shim_SystemFunction036(void) {
    uint32_t buf = ARG(0), len = ARG(1);
    if (buf && len) {
        FILE *f = fopen("/dev/urandom", "rb");
        if (f) { (void)fread(G2H(buf), 1, len, f); fclose(f); }
    }
    RET(1, 2);
}
static void shim_GetFileVersionInfoSizeA(void) {
    if (ARG(1)) wr32(ARG(1), 0);
    RET(256, 2);
}
static void shim_GetFileVersionInfoA(void) {
    uint32_t len = ARG(2), data = ARG(3);
    if (data && len >= 128) {
        memset(G2H(data), 0, len < 256 ? len : 256);
        wr32(data + 0, 0xFEEF04BDu);  /* VS_FIXEDFILEINFO.dwSignature */
        wr32(data + 4, 0x00010000u);  /* dwStrucVersion */
        wr32(data + 8, 0x00010000u);  /* dwFileVersionMS (1.0) */
        wr32(data + 12, 0x00000000u); /* dwFileVersionLS (0.0) */
        wr32(data + 16, 0x00010000u); /* dwProductVersionMS */
        wr32(data + 20, 0x00000000u); /* dwProductVersionLS */
        wr16(data + 56, 0x0409);      /* VarFileInfo Translation: en-US */
        wr16(data + 58, 0x04E4);      /* Windows-1252 */
        strcpy((char *)G2H(data + 64), "1.0.0.0");
    }
    RET(1, 4);
}
static void shim_VerQueryValueA(void) {
    uint32_t blk = ARG(0); const char *sub = ARGS(1); uint32_t pbuf = ARG(2), plen = ARG(3);
    if (!blk || !pbuf) RET(0, 4);
    if (sub && strcmp(sub, "\\") == 0) {
        wr32(pbuf, blk); if (plen) wr32(plen, 52);
    } else if (sub && strstr(sub, "Translation")) {
        wr32(pbuf, blk + 56); if (plen) wr32(plen, 4);
    } else {
        wr32(pbuf, blk + 64); if (plen) wr32(plen, 8);
    }
    RET(1, 4);
}
extern uint32_t tm_mmtimer_create(uint32_t delay_ms, uint32_t cb, uint32_t user, uint32_t fu_event);
extern uint32_t tm_mmtimer_kill(uint32_t id);
static void shim_timeSetEvent(void) {
    uint32_t delay = ARG(0), cb = ARG(2), user = ARG(3), fu = ARG(4);
    uint32_t id = tm_mmtimer_create(delay, cb, user, fu);
    TM_INFO("[sims] timeSetEvent(delay=%u cb=%08X user=%08X fu=%X) -> id=%u", delay, cb, user, fu, id);
    RET(id, 5);
}
static void shim_timeKillEvent(void) {
    uint32_t id = ARG(0);
    TM_INFO("[sims] timeKillEvent(%u)", id);
    RET(tm_mmtimer_kill(id), 1);
}
STUB0(HttpSendRequestExA, 0, 5)
STUB0(HttpEndRequestA, 0, 4)
STUB0(InternetWriteFile, 0, 4)
STUB0(ShellExecuteExA, 0, 1)
static void shim_SHGetKnownFolderPath(void) {
    /* Return C:\Users\Player\Saved Games (mapped to userDir/saves) via CoTaskMemAlloc */
    uint32_t out = ARG(3);
    if (out) {
        uint32_t buf = tm_galloc(260 * 2);
        tm_u2w("C:\\Users\\Player\\Saved Games", buf, 260);
        wr32(out, buf);
        RET(0, 4);
    }
    RET(0x80070057u, 4);
}
STUB0(CoInitializeSecurity, 0, 9)
static void shim_StringFromGUID2(void) {
    uint32_t g = ARG(0), out = ARG(1), cap = ARG(2);
    if (!g || !out || cap < 39) RET(0, 3);
    char s[64];
    snprintf(s, sizeof s, "{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
             rd32(g), rd16(g+4), rd16(g+6), rd8(g+8), rd8(g+9), rd8(g+10), rd8(g+11), rd8(g+12), rd8(g+13), rd8(g+14), rd8(g+15));
    tm_u2w(s, out, (int)cap);
    RET(39, 3);
}
STUB0(DwmSetWindowAttribute, 0, 4)
STUB0(ImmGetDefaultIMEWnd, 0, 1)
STUB0(ImmGetContext, 0, 1)
STUB0(ImmReleaseContext, 1, 2)
STUB0(ImmGetCompositionStringA, 0, 4)
STUB0(ImmGetCandidateListA, 0, 4)
STUB0(ICLocate, 0, 5)
STUB0(ICGetInfo, 0, 3)
STUB0(ICCompress, 0xFFFFFFFFu, 13)
STUB0(ICDecompress, 0xFFFFFFFFu, 6)
STUB0(ICSendMessage, 0, 4)

/* ======================== OLEAUT32 ordinals (BSTR & VARIANT) ======================== */
static void shim_SysAllocString(void) { /* #2 */
    uint32_t s = ARG(0);
    if (!s) RET(0, 1);
    uint32_t n = 0; while (rd16(s + n * 2)) n++;
    uint32_t blk = tm_galloc(4 + (n + 1) * 2);
    wr32(blk, n * 2);
    memcpy(G2H(blk + 4), G2H(s), (n + 1) * 2);
    RET(blk + 4, 1);
}
static void shim_SysFreeString(void) { /* #6 */
    uint32_t b = ARG(0); if (b >= 4) tm_gfree(b - 4); RET(0, 1);
}
static void shim_VariantInit(void) { /* #8 */
    uint32_t v = ARG(0); if (v) memset(G2H(v), 0, 16); RET(0, 1);
}
static void shim_VariantClear(void) { /* #9 */
    uint32_t v = ARG(0); if (v) memset(G2H(v), 0, 16); RET(0, 1);
}
static void shim_VariantChangeType(void) { /* #12 */ RET(0x80020005u, 4); }
static void shim_SafeArrayCreate(void) { /* #200..202 stubs */ RET(0, 3); }
STUB0(OleAut201, 0, 2)
STUB0(OleAut202, 0, 1)

/* ======================== Offline steam_api.dll (x86-32) ======================== */
static uint32_t g_steam_fake_iface;
static uint32_t g_steam_apps_iface;
static uint32_t g_steam_lang_va;
static void steam_ret0_cdecl(void) { RETC(0); }
static void steam_ret1_cdecl(void) { RETC(1); }
static void steam_ret1_this1(void) { RET(1, 1); }
static void steam_apps_get_lang(void) {
    if (!g_steam_lang_va) {
        const char *lang = getenv("SIMS_LANG");
        if (!lang || !*lang) lang = "english";
        g_steam_lang_va = tm_galloc((uint32_t)strlen(lang) + 1);
        strcpy((char *)G2H(g_steam_lang_va), lang);
    }
    RET(g_steam_lang_va, 0);
}
static uint32_t steam_get_fake_iface(void) {
    if (!g_steam_fake_iface) {
        uint32_t vt = tm_galloc(128 * 4);
        uint32_t fn0 = tm_import_va("steam_api.dll", "__fake_method0", 1);
        for (int i = 0; i < 128; i++) wr32(vt + (uint32_t)i * 4, fn0);
        g_steam_fake_iface = tm_galloc(16);
        wr32(g_steam_fake_iface, vt);
    }
    return g_steam_fake_iface;
}
static uint32_t steam_get_apps_iface(void) {
    if (!g_steam_apps_iface) {
        uint32_t vt = tm_galloc(128 * 4);
        uint32_t fn0 = tm_import_va("steam_api.dll", "__fake_method0", 1);
        uint32_t fn1 = tm_import_va("steam_api.dll", "__apps_ret1", 1);
        uint32_t fn1a = tm_import_va("steam_api.dll", "__apps_ret1_arg1", 1);
        uint32_t fnlang = tm_import_va("steam_api.dll", "__apps_get_lang", 1);
        for (int i = 0; i < 128; i++) wr32(vt + (uint32_t)i * 4, fn0);
        wr32(vt + 0 * 4, fn1);    /* BIsSubscribed() -> true */
        wr32(vt + 4 * 4, fnlang); /* GetCurrentGameLanguage() -> "english" */
        wr32(vt + 5 * 4, fnlang); /* GetAvailableGameLanguages() -> "english" */
        wr32(vt + 6 * 4, fn1a);   /* BIsSubscribedApp(appId) -> true */
        wr32(vt + 7 * 4, fn1a);   /* BIsDlcInstalled(appId) -> true */
        g_steam_apps_iface = tm_galloc(16);
        wr32(g_steam_apps_iface, vt);
    }
    return g_steam_apps_iface;
}
static void shim_SteamInternal_SteamAPI_Init(void) {
    TM_INFO("[steam] SteamInternal_SteamAPI_Init -> OK (offline)");
    RETC(0); /* k_ESteamAPIInitResult_OK == 0 */
}
static void shim_SteamInternal_ContextInit(void) {
    uint32_t ctx = ARG(0);
    if (ctx) {
        uint32_t init_fn = rd32(ctx);
        wr32(ctx + 4, 1); /* counter */
        if (init_fn) tm_call_guest(init_fn, 1, ctx + 8);
        RETC(ctx + 8);
    }
    RETC(steam_get_fake_iface());
}
static void shim_SteamInternal_FindOrCreateUserInterface(void) {
    const char *ver = ARGS(1);
    TM_INFO("[steam] FindOrCreateUserInterface(%s) -> fake", ver ? ver : "?");
    if (ver && strncmp(ver, "STEAMAPPS", 9) == 0) RETC(steam_get_apps_iface());
    RETC(steam_get_fake_iface());
}

/* ======================== MSVCRT.dll (for ijl10.dll) ======================== */
static void shim_msvcrt_malloc(void) { RETC(tm_galloc(ARG(0) ? ARG(0) : 1)); }
static void shim_msvcrt_free(void) { uint32_t p = ARG(0); if (p) tm_gfree(p); RETC(0); }
static void shim_msvcrt_initterm(void) {
    uint32_t a = ARG(0), b = ARG(1);
    for (uint32_t p = a; p < b; p += 4) { uint32_t f = rd32(p); if (f) tm_call_guest(f, 0); }
    RETC(0);
}
static void shim_msvcrt_except3(void) { RETC(1); }
static void shim_msvcrt_ftol(void) {
    double v = g_st[0];
    if (++g_fp_sp >= RECOMP_X87_SLOTS - 8) g_fp_sp = RECOMP_X87_SLOTS / 2;
    int64_t iv = (int64_t)v;
    g_eax = (uint32_t)(uint64_t)iv;
    g_edx = (uint32_t)((uint64_t)iv >> 32);
    g_esp += 4;
}
static void shim_msvcrt_strchr(void) {
    uint32_t s = ARG(0); int c = (int)(char)ARG(1);
    if (!s) RETC(0);
    const char *hs = (const char *)G2H(s);
    const char *p = strchr(hs, c);
    RETC(p ? s + (uint32_t)(p - hs) : 0);
}
static void shim_msvcrt_strrchr(void) {
    uint32_t s = ARG(0); int c = (int)(char)ARG(1);
    if (!s) RETC(0);
    const char *hs = (const char *)G2H(s);
    const char *p = strrchr(hs, c);
    RETC(p ? s + (uint32_t)(p - hs) : 0);
}
static void shim_msvcrt_sprintf(void) {
    uint32_t dst = ARG(0); const char *fmt = ARGS(1);
    if (!dst || !fmt) RETC(0);
    int n = guest_vfmt((char *)G2H(dst), 4096, fmt, g_esp + 12);
    RETC((uint32_t)n);
}
static void shim_msvcrt_vsnprintf(void) {
    uint32_t dst = ARG(0), cap = ARG(1); const char *fmt = ARGS(2); uint32_t va = ARG(3);
    if (!dst || !cap || !fmt) RETC(0);
    int n = guest_vfmt((char *)G2H(dst), cap, fmt, va);
    RETC((uint32_t)n);
}
static void shim_msvcrt_exit(void) {
    g_guest_exit_code = (int)ARG(0);
    g_guest_exit_requested = 1;
    exit((int)ARG(0));
}
static void shim_LocalFree(void) { tm_gfree(ARG(0)); RET(0, 1); }
static void shim_lstrcmpA(void) {
    const char *a = ARGS(0), *b = ARGS(1);
    RET((uint32_t)strcmp(a ? a : "", b ? b : ""), 2);
}
static void shim_GetSystemDirectoryA(void) {
    uint32_t buf = ARG(0), cap = ARG(1);
    const char *s = "C:\\Windows\\System32";
    uint32_t n = (uint32_t)strlen(s);
    if (buf && cap > n) memcpy(G2H(buf), s, n + 1);
    RET(n, 2);
}
static void shim_GetEnvironmentStrings(void) {
    static uint32_t s_env = 0;
    if (!s_env) { s_env = tm_galloc(4); wr32(s_env, 0); }
    RET(s_env, 0);
}
STUB0(FatalAppExitA, 0, 2)
STUB0(SetHandleCount, 32, 1)
STUB0(GetStringTypeA, 1, 5)
STUB0(EnumSystemLocalesA, 1, 2)
STUB0(SetEnvironmentVariableA, 1, 2)
STUB0(OpenClipboard, 0, 1)
STUB0(EmptyClipboard, 1, 0)
STUB0(GetClipboardData, 0, 1)
STUB0(SetClipboardData, 0, 2)
STUB0(CloseClipboard, 1, 0)

/* ======================== Registration ======================== */
void sims_compat_register(void) {
    static const tm_shim_def defs[] = {
        /* KERNEL32 */
        { "kernel32.dll", "GetProcessHeaps", shim_GetProcessHeaps },
        { "kernel32.dll", "GetTempPathW", shim_GetTempPathW },
        { "kernel32.dll", "GetTempFileNameA", shim_GetTempFileNameA },
        { "kernel32.dll", "GetProcessWorkingSetSize", shim_GetProcessWorkingSetSize },
        { "kernel32.dll", "SetProcessWorkingSetSize", shim_SetProcessWorkingSetSize },
        { "kernel32.dll", "GetComputerNameA", shim_GetComputerNameA },
        { "kernel32.dll", "GetDiskFreeSpaceA", shim_GetDiskFreeSpaceA },
        { "kernel32.dll", "GetVolumeInformationA", shim_GetVolumeInformationA },
        { "kernel32.dll", "lstrcmpiA", shim_lstrcmpiA },
        { "kernel32.dll", "lstrcpynA", shim_lstrcpynA },
        { "kernel32.dll", "lstrlenA", shim_lstrlenA },
        { "kernel32.dll", "GlobalFree", shim_GlobalFree },
        { "kernel32.dll", "GlobalSize", shim_GlobalSize },
        { "kernel32.dll", "LocalAlloc", shim_LocalAlloc },
        { "kernel32.dll", "MoveFileExA", shim_MoveFileExA },
        { "kernel32.dll", "OpenFile", shim_OpenFile },
        { "kernel32.dll", "_lclose", shim__lclose },
        { "kernel32.dll", "UnlockFileEx", shim_UnlockFileEx },
        { "kernel32.dll", "QueueUserAPC", shim_QueueUserAPC },
        { "kernel32.dll", "FlushInstructionCache", shim_FlushInstructionCache },
        { "kernel32.dll", "FlushProcessWriteBuffers", shim_FlushProcessWriteBuffers },
        { "kernel32.dll", "GetCurrentProcessorNumber", shim_GetCurrentProcessorNumber },
        { "kernel32.dll", "CreateProcessW", shim_CreateProcessW },
        { "kernel32.dll", "OpenProcess", shim_OpenProcess },
        { "kernel32.dll", "GetExitCodeProcess", shim_GetExitCodeProcess },
        { "kernel32.dll", "VirtualAllocEx", shim_VirtualAllocEx },
        { "kernel32.dll", "VirtualProtectEx", shim_VirtualProtectEx },
        { "kernel32.dll", "WriteProcessMemory", shim_WriteProcessMemory },
        { "kernel32.dll", "ReadProcessMemory", shim_ReadProcessMemory },
        { "kernel32.dll", "VirtualQueryEx", shim_VirtualQueryEx },
        { "kernel32.dll", "CreateNamedPipeW", shim_CreateNamedPipeW },
        { "kernel32.dll", "WaitNamedPipeW", shim_WaitNamedPipeW },
        { "kernel32.dll", "GetNamedPipeInfo", shim_GetNamedPipeInfo },
        { "kernel32.dll", "SetNamedPipeHandleState", shim_SetNamedPipeHandleState },
        { "kernel32.dll", "TransactNamedPipe", shim_TransactNamedPipe },
        { "kernel32.dll", "CreatePipe", shim_CreatePipe },
        { "kernel32.dll", "ReadConsoleW", shim_ReadConsoleW },
        { "kernel32.dll", "CreateSymbolicLinkW", shim_CreateSymbolicLinkW },
        { "kernel32.dll", "CreateHardLinkW", shim_CreateHardLinkW },
        { "kernel32.dll", "DeviceIoControl", shim_DeviceIoControl },
        { "kernel32.dll", "SetFileInformationByHandle", shim_SetFileInformationByHandle },
        { "kernel32.dll", "SetEnvironmentVariableW", shim_SetEnvironmentVariableW },
        { "kernel32.dll", "FormatMessageW", shim_FormatMessageW },
        { "kernel32.dll", "FreeLibraryAndExitThread", shim_FreeLibraryAndExitThread },
        { "kernel32.dll", "FreeLibraryWhenCallbackReturns", shim_FreeLibraryWhenCallbackReturns },
        { "kernel32.dll", "InterlockedFlushSList", shim_InterlockedFlushSList },
        { "kernel32.dll", "AcquireSRWLockExclusive", shim_AcquireSRWLockExclusive },
        { "kernel32.dll", "ReleaseSRWLockExclusive", shim_ReleaseSRWLockExclusive },
        { "kernel32.dll", "TryAcquireSRWLockExclusive", shim_TryAcquireSRWLockExclusive },
        { "kernel32.dll", "AcquireSRWLockShared", shim_AcquireSRWLockShared },
        { "kernel32.dll", "ReleaseSRWLockShared", shim_ReleaseSRWLockShared },
        { "kernel32.dll", "TryAcquireSRWLockShared", shim_TryAcquireSRWLockShared },
        { "kernel32.dll", "SleepConditionVariableSRW", shim_SleepConditionVariableSRW },
        { "kernel32.dll", "WakeAllConditionVariable", shim_WakeAllConditionVariable },
        { "kernel32.dll", "InitOnceExecuteOnce", shim_InitOnceExecuteOnce },
        { "kernel32.dll", "CreateEventExW", shim_CreateEventExW },
        { "kernel32.dll", "CompareStringEx", shim_CompareStringEx },
        { "kernel32.dll", "LCMapStringEx", shim_LCMapStringEx },
        { "kernel32.dll", "GetLocaleInfoEx", shim_GetLocaleInfoEx },
        { "kernel32.dll", "GetDateFormatW", shim_GetDateFormatW },
        { "kernel32.dll", "GetTimeFormatW", shim_GetTimeFormatW },
        { "kernel32.dll", "SystemTimeToTzSpecificLocalTime", shim_SystemTimeToTzSpecificLocalTime },
        { "kernel32.dll", "SetCurrentDirectoryW", shim_SetCurrentDirectoryW },
        { "kernel32.dll", "SearchPathA", shim_SearchPathA },
        { "kernel32.dll", "CreateThreadpoolWait", shim_CreateThreadpoolWait },
        { "kernel32.dll", "SetThreadpoolWait", shim_SetThreadpoolWait },
        { "kernel32.dll", "CloseThreadpoolWait", shim_CloseThreadpoolWait },
        { "kernel32.dll", "CreateThreadpoolTimer", shim_CreateThreadpoolTimer },
        { "kernel32.dll", "SetThreadpoolTimer", shim_SetThreadpoolTimer },
        { "kernel32.dll", "WaitForThreadpoolTimerCallbacks", shim_WaitForThreadpoolTimerCallbacks },
        { "kernel32.dll", "CloseThreadpoolTimer", shim_CloseThreadpoolTimer },
        /* USER32 */
        { "user32.dll", "AdjustWindowRectEx", shim_AdjustWindowRectEx },
        { "user32.dll", "LoadIconA", shim_LoadIconA },
        { "user32.dll", "DestroyCursor", shim_DestroyCursor },
        { "user32.dll", "LoadCursorFromFileA", shim_LoadCursorFromFileA },
        { "user32.dll", "SetProcessDPIAware", shim_SetProcessDPIAware },
        { "user32.dll", "GetMenu", shim_GetMenu },
        { "user32.dll", "ReleaseCapture", shim_ReleaseCapture },
        { "user32.dll", "SetCapture", shim_SetCapture },
        { "user32.dll", "MoveWindow", shim_MoveWindow },
        { "user32.dll", "GetClassInfoA", shim_GetClassInfoA },
        { "user32.dll", "InvalidateRect", shim_InvalidateRect },
        { "user32.dll", "GetDoubleClickTime", shim_GetDoubleClickTime },
        { "user32.dll", "FindWindowExA", shim_FindWindowExA },
        { "user32.dll", "SetWindowLongA", shim_SetWindowLongA },
        { "user32.dll", "CreateMenu", shim_CreateMenu },
        { "user32.dll", "CreatePopupMenu", shim_CreatePopupMenu },
        { "user32.dll", "DestroyMenu", shim_DestroyMenu },
        { "user32.dll", "AppendMenuA", shim_AppendMenuA },
        { "user32.dll", "RemoveMenu", shim_RemoveMenu },
        { "user32.dll", "GetMenuItemCount", shim_GetMenuItemCount },
        { "user32.dll", "GetMenuItemInfoA", shim_GetMenuItemInfoA },
        { "user32.dll", "SetMenuItemInfoA", shim_SetMenuItemInfoA },
        { "user32.dll", "TrackPopupMenu", shim_TrackPopupMenu },
        { "user32.dll", "InvertRect", shim_InvertRect },
        { "user32.dll", "FrameRect", shim_FrameRect },
        { "user32.dll", "FillRect", shim_FillRect },
        { "user32.dll", "DrawTextA", shim_DrawTextA },
        { "user32.dll", "PostMessageA", shim_PostMessageA },
        { "user32.dll", "MsgWaitForMultipleObjects", shim_MsgWaitForMultipleObjects },
        { "user32.dll", "EnumDisplayDevicesA", shim_EnumDisplayDevicesA },
        { "user32.dll", "EnumDisplaySettingsA", shim_EnumDisplaySettingsA },
        { "user32.dll", "GetMonitorInfoA", shim_GetMonitorInfoA },
        { "user32.dll", "PtInRect", shim_PtInRect },
        { "user32.dll", "IsRectEmpty", shim_IsRectEmpty },
        { "user32.dll", "OffsetRect", shim_OffsetRect },
        { "user32.dll", "InflateRect", shim_InflateRect },
        { "user32.dll", "IntersectRect", shim_IntersectRect },
        { "user32.dll", "UnionRect", shim_UnionRect },
        { "user32.dll", "wsprintfA", shim_wsprintfA },
        { "user32.dll", "wvsprintfA", shim_wvsprintfA },
        /* GDI32 */
        { "gdi32.dll", "UnrealizeObject", shim_UnrealizeObject },
        { "gdi32.dll", "SetMapMode", shim_SetMapMode },
        { "gdi32.dll", "SetBkMode", shim_SetBkMode },
        { "gdi32.dll", "SetBkColor", shim_SetBkColor },
        { "gdi32.dll", "GetBkColor", shim_GetBkColor },
        { "gdi32.dll", "DPtoLP", shim_DPtoLP },
        { "gdi32.dll", "CreateFontA", shim_CreateFontA },
        { "gdi32.dll", "CreateFontIndirectW", shim_CreateFontIndirectW },
        { "gdi32.dll", "SelectPalette", shim_SelectPalette },
        { "gdi32.dll", "RealizePalette", shim_RealizePalette },
        { "gdi32.dll", "CreatePalette", shim_CreatePalette },
        { "gdi32.dll", "GetSystemPaletteEntries", shim_GetSystemPaletteEntries },
        { "gdi32.dll", "BitBlt", shim_BitBlt },
        { "gdi32.dll", "MoveToEx", shim_MoveToEx },
        { "gdi32.dll", "LineTo", shim_LineTo },
        { "gdi32.dll", "Ellipse", shim_Ellipse },
        { "gdi32.dll", "CreateSolidBrush", shim_CreateSolidBrush },
        { "gdi32.dll", "CreatePen", shim_CreatePen },
        { "gdi32.dll", "GetStockObject", shim_GetStockObject },
        { "gdi32.dll", "GetFontUnicodeRanges", shim_GetFontUnicodeRanges },
        { "gdi32.dll", "EnumFontFamiliesExW", shim_EnumFontFamiliesExW },
        { "gdi32.dll", "GetTextMetricsA", shim_GetTextMetricsA },
        { "gdi32.dll", "GetTextExtentPoint32A", shim_GetTextExtentPoint32A },
        { "gdi32.dll", "GetObjectA", shim_GetObjectA },
        { "gdi32.dll", "GetTextFaceW", shim_GetTextFaceW },
        /* ADVAPI32 / VERSION / WINMM / WININET / SHELL32 / OLE32 / DWMAPI / IMM32 / MSVFW32 */
        { "advapi32.dll", "RegOpenKeyA", shim_RegOpenKeyA },
        { "advapi32.dll", "RegCreateKeyExA", shim_RegCreateKeyExA },
        { "advapi32.dll", "RegSetValueExA", shim_RegSetValueExA },
        { "advapi32.dll", "RegEnumValueA", shim_RegEnumValueA },
        { "advapi32.dll", "BuildSecurityDescriptorW", shim_BuildSecurityDescriptorW },
        { "advapi32.dll", "BuildExplicitAccessWithNameW", shim_BuildExplicitAccessWithNameW },
        { "advapi32.dll", "ConvertStringSecurityDescriptorToSecurityDescriptorW", shim_ConvertStringSecurityDescriptorToSecurityDescriptorW },
        { "advapi32.dll", "SystemFunction036", shim_SystemFunction036 },
        { "version.dll", "GetFileVersionInfoSizeA", shim_GetFileVersionInfoSizeA },
        { "version.dll", "GetFileVersionInfoA", shim_GetFileVersionInfoA },
        { "version.dll", "VerQueryValueA", shim_VerQueryValueA },
        { "winmm.dll", "timeSetEvent", shim_timeSetEvent },
        { "winmm.dll", "timeKillEvent", shim_timeKillEvent },
        { "wininet.dll", "HttpSendRequestExA", shim_HttpSendRequestExA },
        { "wininet.dll", "HttpEndRequestA", shim_HttpEndRequestA },
        { "wininet.dll", "InternetWriteFile", shim_InternetWriteFile },
        { "shell32.dll", "SHGetKnownFolderPath", shim_SHGetKnownFolderPath },
        { "shell32.dll", "ShellExecuteExA", shim_ShellExecuteExA },
        { "ole32.dll", "CoInitializeSecurity", shim_CoInitializeSecurity },
        { "ole32.dll", "StringFromGUID2", shim_StringFromGUID2 },
        { "dwmapi.dll", "DwmSetWindowAttribute", shim_DwmSetWindowAttribute },
        { "imm32.dll", "ImmGetDefaultIMEWnd", shim_ImmGetDefaultIMEWnd },
        { "imm32.dll", "ImmGetContext", shim_ImmGetContext },
        { "imm32.dll", "ImmReleaseContext", shim_ImmReleaseContext },
        { "imm32.dll", "ImmGetCompositionStringA", shim_ImmGetCompositionStringA },
        { "imm32.dll", "ImmGetCandidateListA", shim_ImmGetCandidateListA },
        { "msvfw32.dll", "ICLocate", shim_ICLocate },
        { "msvfw32.dll", "ICGetInfo", shim_ICGetInfo },
        { "msvfw32.dll", "ICCompress", shim_ICCompress },
        { "msvfw32.dll", "ICDecompress", shim_ICDecompress },
        { "msvfw32.dll", "ICSendMessage", shim_ICSendMessage },
        /* OLEAUT32 ordinals */
        { "oleaut32.dll", "#2", shim_SysAllocString },
        { "oleaut32.dll", "#6", shim_SysFreeString },
        { "oleaut32.dll", "#8", shim_VariantInit },
        { "oleaut32.dll", "#9", shim_VariantClear },
        { "oleaut32.dll", "#12", shim_VariantChangeType },
        { "oleaut32.dll", "#200", shim_SafeArrayCreate },
        { "oleaut32.dll", "#201", shim_OleAut201 },
        { "oleaut32.dll", "#202", shim_OleAut202 },
        /* steam_api.dll (offline) */
        { "steam_api.dll", "__fake_method0", steam_ret0_cdecl },
        { "steam_api.dll", "__apps_ret1", steam_ret1_cdecl },
        { "steam_api.dll", "__apps_ret1_arg1", steam_ret1_this1 },
        { "steam_api.dll", "__apps_get_lang", steam_apps_get_lang },
        { "steam_api.dll", "SteamInternal_SteamAPI_Init", shim_SteamInternal_SteamAPI_Init },
        { "steam_api.dll", "SteamInternal_ContextInit", shim_SteamInternal_ContextInit },
        { "steam_api.dll", "SteamInternal_FindOrCreateUserInterface", shim_SteamInternal_FindOrCreateUserInterface },
        { "steam_api.dll", "SteamAPI_Init", steam_ret1_cdecl },
        { "steam_api.dll", "SteamAPI_Shutdown", steam_ret0_cdecl },
        { "steam_api.dll", "SteamAPI_RunCallbacks", steam_ret0_cdecl },
        { "steam_api.dll", "SteamAPI_RegisterCallback", steam_ret0_cdecl },
        { "steam_api.dll", "SteamAPI_UnregisterCallback", steam_ret0_cdecl },
        { "steam_api.dll", "SteamAPI_GetHSteamUser", steam_ret1_cdecl },
        /* MSVCRT.dll (ijl10.dll) */
        { "msvcrt.dll", "malloc", shim_msvcrt_malloc },
        { "msvcrt.dll", "??2@YAPAXI@Z", shim_msvcrt_malloc },
        { "msvcrt.dll", "free", shim_msvcrt_free },
        { "msvcrt.dll", "??3@YAXPAX@Z", shim_msvcrt_free },
        { "msvcrt.dll", "_initterm", shim_msvcrt_initterm },
        { "msvcrt.dll", "_except_handler3", shim_msvcrt_except3 },
        { "msvcrt.dll", "_ftol", shim_msvcrt_ftol },
        { "msvcrt.dll", "strchr", shim_msvcrt_strchr },
        { "msvcrt.dll", "strrchr", shim_msvcrt_strrchr },
        { "msvcrt.dll", "sprintf", shim_msvcrt_sprintf },
        { "msvcrt.dll", "_vsnprintf", shim_msvcrt_vsnprintf },
        { "msvcrt.dll", "exit", shim_msvcrt_exit },
        /* Extra kernel32 + user32 for ijl10.dll & gimex.dll */
        { "kernel32.dll", "LocalFree", shim_LocalFree },
        { "kernel32.dll", "lstrcmpA", shim_lstrcmpA },
        { "kernel32.dll", "GetSystemDirectoryA", shim_GetSystemDirectoryA },
        { "kernel32.dll", "GetEnvironmentStrings", shim_GetEnvironmentStrings },
        { "kernel32.dll", "FatalAppExitA", shim_FatalAppExitA },
        { "kernel32.dll", "SetHandleCount", shim_SetHandleCount },
        { "kernel32.dll", "GetStringTypeA", shim_GetStringTypeA },
        { "kernel32.dll", "EnumSystemLocalesA", shim_EnumSystemLocalesA },
        { "kernel32.dll", "SetEnvironmentVariableA", shim_SetEnvironmentVariableA },
        { "user32.dll", "OpenClipboard", shim_OpenClipboard },
        { "user32.dll", "EmptyClipboard", shim_EmptyClipboard },
        { "user32.dll", "GetClipboardData", shim_GetClipboardData },
        { "user32.dll", "SetClipboardData", shim_SetClipboardData },
        { "user32.dll", "CloseClipboard", shim_CloseClipboard },
    };
    tm_register_shims(defs, sizeof(defs) / sizeof(defs[0]));
    /* Imported DATA variables (must resolve to valid guest memory, not shim thunk VAs) */
    uint32_t adj_fdiv = tm_galloc(4);
    wr32(adj_fdiv, 0);
    tm_register_data_import("msvcrt.dll", "_adjust_fdiv", adj_fdiv);
}

/*
 * jni_main.c - Android JNI host for The Sims Legacy Collection (ch.plum.simsrecomp).
 *
 * Runs Sims.exe on a big-stack thread via Cranelift Lazy JIT (or optional Self-Build AOT
 * with Lazy-JIT fallback), renders directly through our x86-32 <-> ARM64 Vulkan bridge
 * (gfx/vk32/vk32_bridge.c), and mixes DirectSound audio to AAudio.
 */
#define _GNU_SOURCE
#include "tmrt.h"
#ifdef AC_LAZY_JIT
#include "ac_jit.h"
#endif
#include <jni.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_status[512] = "";
#define TAIL_LINES 80
static char g_tail[TAIL_LINES][256];
static int g_tail_n;
static char g_paths[4][1024];
static FILE *g_logfile;
static size_t g_log_bytes;
#define MAX_LOG_BYTES (4u << 20)

/* Unused AC1 hooks kept as empty stubs for shared runtime/src/core.c compatibility */
void ac_game_register(void) {}
void tm_parallel_register(void) {}
recomp_func_t tm_parallel_wrap_export(const char *dll, const char *name, recomp_func_t fn) {
    (void)dll; (void)name; return fn;
}

extern void simsLoadCustomVulkanDriver(const char *tempDir);
extern const char *simsGetVulkanDriverSummary(void);
extern const char *simsGetDetectedGpu(void);
extern void sims_vk_set_window(void *win);
extern uint32_t sims_vk_present_count(void);
extern void sims_vk_set_max_fps(int fps);
extern void sims_vk_pause(int paused);
extern void tm_user32_set_screen(int w, int h);
extern void tm_user32_set_fill(int on);
extern void tm_audio_pause(int paused);

static void log_sink(int level, const char *line) {
    int prio = level == TM_LOG_ERR ? ANDROID_LOG_ERROR :
               level == TM_LOG_WARN ? ANDROID_LOG_WARN : ANDROID_LOG_INFO;
    __android_log_print(prio, "SimsRecomp", "[%u] %s", tm_thread_id(), line);
    pthread_mutex_lock(&g_mu);
    snprintf(g_tail[g_tail_n % TAIL_LINES], 256, "%s", line);
    g_tail_n++;
    if (g_logfile && g_log_bytes < MAX_LOG_BYTES) {
        int n = fprintf(g_logfile, "[%u] %s\n", tm_thread_id(), line);
        if (n > 0) g_log_bytes += (size_t)n;
        fflush(g_logfile);
    }
    pthread_mutex_unlock(&g_mu);
}

static void status_sink(const char *line) {
    pthread_mutex_lock(&g_mu);
    snprintf(g_status, sizeof g_status, "%s", line);
    pthread_mutex_unlock(&g_mu);
}

static void on_signal(int sig, siginfo_t *si, void *uc) {
    (void)uc;
    uintptr_t a = (uintptr_t)si->si_addr, b = (uintptr_t)g_mem_base;
    char msg[256];
    uint32_t fn = tm_cpu_bound() ? g_cur_func : 0;
    if (a >= b && a < b + 0x100000000ull)
        snprintf(msg, sizeof msg, "signal %d at guest %08X in func %08X", sig, (unsigned)(a - b), fn);
    else
        snprintf(msg, sizeof msg, "signal %d at host %p in func %08X", sig, si->si_addr, fn);
    status_sink(msg);
    TM_ERR("CRASH: %s", msg);
    tm_dump_state(msg);
    /* Save crash summary for Export Log (GitHub) */
    char cp[1100]; snprintf(cp, sizeof cp, "%s/last_crash.txt", g_paths[2]);
    FILE *cf = fopen(cp, "w");
    if (cf) {
        fprintf(cf, "CRASH: %s\nGPU: %s\n%s\n", msg, simsGetDetectedGpu(), simsGetVulkanDriverSummary());
        fclose(cf);
    }
    sleep(20);
    _exit(128 + sig);
}

static void fatal_hold(const char *why) {
    TM_ERR("FATAL: %s", why ? why : "unknown");
    for (;;) pause();
}

static unsigned long g_ram_mb;
static void *boot(void *arg) {
    (void)arg;
    tm_path_set_roots(g_paths[1], g_paths[2], g_paths[3]);
    char lp[1100]; snprintf(lp, sizeof lp, "%s/simsrecomp.log", g_paths[2]);
    g_logfile = fopen(lp, "w");
    g_log_bytes = 0;

    TM_INFO("Sims Legacy Android (mode=%s, JIT cache v6)",
#ifdef AC_LAZY_JIT
            "Lazy-JIT"
#else
            "AOT+JIT"
#endif
    );
    TM_INFO("GPU: %s", simsGetDetectedGpu());
    TM_INFO("%s", simsGetVulkanDriverSummary());
    TM_INFO("Device RAM: %lu MB", g_ram_mb);

    char dp[1100]; snprintf(dp, sizeof dp, "%s/last_diag.txt", g_paths[2]);
    FILE *df = fopen(dp, "w");
    if (df) {
        fprintf(df, "GPU: %s\n%s\nDevice RAM: %lu MB\n",
                simsGetDetectedGpu(), simsGetVulkanDriverSummary(), g_ram_mb);
        fclose(df);
    }

    int r = tm_run(g_paths[0]);
    tm_status("Guest entry returned %d", r);
    return NULL;
}

JNIEXPORT void JNICALL Java_ch_plum_simsrecomp_MainActivity_nativeStart(
        JNIEnv *env, jclass c, jstring exe, jstring game, jstring user, jstring temp) {
    (void)c;
    jstring s[4] = { exe, game, user, temp };
    for (int i = 0; i < 4; i++) {
        const char *u = (*env)->GetStringUTFChars(env, s[i], NULL);
        snprintf(g_paths[i], 1024, "%s", u);
        (*env)->ReleaseStringUTFChars(env, s[i], u);
    }
    simsLoadCustomVulkanDriver(g_paths[3]);
    long pages = sysconf(_SC_PHYS_PAGES), psize = sysconf(_SC_PAGESIZE);
    g_ram_mb = (pages > 0 && psize > 0) ? (unsigned long)(((uint64_t)pages * (uint64_t)psize) >> 20) : 0;

    char ep[1100]; snprintf(ep, sizeof ep, "%s/stderr.log", g_paths[2]);
    if (freopen(ep, "w", stderr)) setvbuf(stderr, NULL, _IOLBF, 0);

    tm_log_sink = log_sink;
    tm_status_sink = status_sink;
    tm_fatal_hook = fatal_hold;
    if (getenv("TM_TRACE")) tm_log_level = TM_LOG_TRACE;

    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_signal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);
    sigaction(SIGFPE, &sa, NULL);

    pthread_attr_t a; pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 64u << 20);
    pthread_t t; pthread_create(&t, &a, boot, NULL);
    pthread_attr_destroy(&a);
}

JNIEXPORT jstring JNICALL Java_ch_plum_simsrecomp_MainActivity_nativeStatus(JNIEnv *env, jclass c) {
    (void)c;
    pthread_mutex_lock(&g_mu);
    jstring r = (*env)->NewStringUTF(env, g_status);
    pthread_mutex_unlock(&g_mu);
    return r;
}

JNIEXPORT jstring JNICALL Java_ch_plum_simsrecomp_MainActivity_nativeLogTail(JNIEnv *env, jclass c) {
    (void)c;
    static char buf[TAIL_LINES * 258];
    pthread_mutex_lock(&g_mu);
    size_t k = 0;
    int start = g_tail_n > TAIL_LINES ? g_tail_n - TAIL_LINES : 0;
    for (int i = start; i < g_tail_n; i++)
        k += (size_t)snprintf(buf + k, sizeof buf - k, "%s\n", g_tail[i % TAIL_LINES]);
    buf[k] = 0;
    pthread_mutex_unlock(&g_mu);
    return (*env)->NewStringUTF(env, buf);
}

JNIEXPORT void JNICALL Java_ch_plum_simsrecomp_MainActivity_nativeSetSurface(
        JNIEnv *env, jclass c, jobject surface, jint reqW, jint reqH) {
    (void)c;
    ANativeWindow *w = surface ? ANativeWindow_fromSurface(env, surface) : NULL;
    if (w) {
        int ww = ANativeWindow_getWidth(w), hh = ANativeWindow_getHeight(w);
        if (reqW > 0 && reqH > 0) {
            /* Explicit WINDOW_FORMAT_RGBA_8888 (prevents RGB_565 fallback on Mali/Samsung) */
            ANativeWindow_setBuffersGeometry(w, reqW, reqH, WINDOW_FORMAT_RGBA_8888);
            ww = reqW; hh = reqH;
        }
        tm_user32_set_screen(ww, hh);
        tm_user32_set_fill(1);
        __android_log_print(ANDROID_LOG_INFO, "SimsRecomp", "surface %dx%d", ww, hh);
        int32_t (*set_rate)(ANativeWindow *, float, int8_t) =
            (int32_t (*)(ANativeWindow *, float, int8_t))dlsym(RTLD_DEFAULT, "ANativeWindow_setFrameRate");
        const char *hz = getenv("TM_REFRESH_HZ");
        float rate = hz && *hz ? (float)atof(hz) : 60.0f;
        if (set_rate && rate > 0) set_rate(w, rate, 0);
    }
    sims_vk_set_window(w);
    if (w) ANativeWindow_release(w);
}

JNIEXPORT jint JNICALL Java_ch_plum_simsrecomp_MainActivity_nativePresentCount(JNIEnv *env, jclass c) {
    (void)env; (void)c;
    return (jint)sims_vk_present_count();
}

JNIEXPORT void JNICALL Java_ch_plum_simsrecomp_MainActivity_nativeSetMaxFps(JNIEnv *env, jclass c, jint fps) {
    (void)env; (void)c;
    sims_vk_set_max_fps(fps);
}

JNIEXPORT void JNICALL Java_ch_plum_simsrecomp_MainActivity_nativeMouse(
        JNIEnv *env, jclass c, jfloat nx, jfloat ny, jint buttons, jint wheel) {
    (void)env; (void)c;
    tm_input_mouse(nx, ny, buttons, wheel);
}

extern void tm_input_char(uint32_t ch);
JNIEXPORT void JNICALL Java_ch_plum_simsrecomp_MainActivity_nativeKey(JNIEnv *env, jclass c, jint vk, jboolean down) {
    (void)env; (void)c;
    tm_input_key(vk, down ? 1 : 0);
}

JNIEXPORT void JNICALL Java_ch_plum_simsrecomp_MainActivity_nativeChar(JNIEnv *env, jclass c, jint ch) {
    (void)env; (void)c;
    tm_input_char((uint32_t)ch);
}

JNIEXPORT void JNICALL Java_ch_plum_simsrecomp_MainActivity_nativePause(JNIEnv *env, jclass c, jboolean paused) {
    (void)env; (void)c;
    __android_log_print(ANDROID_LOG_INFO, "SimsRecomp", "%s", paused ? "pause" : "resume");
    sims_vk_pause(paused ? 1 : 0);
    tm_audio_pause(paused ? 1 : 0);
}

JNIEXPORT void JNICALL Java_ch_plum_simsrecomp_MainActivity_nativeSetEnv(JNIEnv *env, jclass c, jstring k, jstring v) {
    (void)c;
    const char *ks = (*env)->GetStringUTFChars(env, k, NULL);
    const char *vs = (*env)->GetStringUTFChars(env, v, NULL);
    setenv(ks, vs, 1);
    __android_log_print(ANDROID_LOG_INFO, "SimsRecomp", "env %s=%s", ks, vs);
    (*env)->ReleaseStringUTFChars(env, k, ks);
    (*env)->ReleaseStringUTFChars(env, v, vs);
}

JNIEXPORT jboolean JNICALL Java_ch_plum_simsrecomp_MainActivity_nativeIsLazyJit(JNIEnv *env, jclass c) {
    (void)env; (void)c;
#ifdef AC_LAZY_JIT
    return JNI_TRUE;
#else
    return JNI_FALSE;
#endif
}

JNIEXPORT jlongArray JNICALL Java_ch_plum_simsrecomp_MainActivity_nativeJitStats(JNIEnv *env, jclass c) {
    (void)c;
    jlong vals[2] = { 0, 0 };
#ifdef AC_LAZY_JIT
    uint64_t comp = 0, cached = 0;
    ac_jit_stats(&comp, &cached);
    vals[0] = (jlong)comp;
    vals[1] = (jlong)cached;
#endif
    jlongArray arr = (*env)->NewLongArray(env, 2);
    if (arr) (*env)->SetLongArrayRegion(env, arr, 0, 2, vals);
    return arr;
}

JNIEXPORT jint JNICALL Java_ch_plum_simsrecomp_MainActivity_nativeClearJitCache(JNIEnv *env, jclass c, jstring dir) {
    (void)c;
#ifdef AC_LAZY_JIT
    const char *ds = (*env)->GetStringUTFChars(env, dir, NULL);
    int n = ac_jit_clear_cache(ds);
    (*env)->ReleaseStringUTFChars(env, dir, ds);
    return (jint)n;
#else
    (void)env; (void)dir;
    return 0;
#endif
}

JNIEXPORT void JNICALL Java_ch_plum_simsrecomp_MainActivity_nativeRequestExit(JNIEnv *env, jclass c) {
    (void)env; (void)c;
    g_guest_exit_requested = 1;
    tm_audio_pause(1);
    sims_vk_pause(1);
}

/*
 * host/main_host.c - Linux x86-64 debug host for The Sims Legacy Collection (Sims.exe).
 * Renders via native x86-32 -> x86-64 Vulkan thunk bridge (gfx/vk32/vk32_bridge.c)
 * into an X11 window (Xvfb + Mesa Lavapipe).
 *
 * Usage: simshost <game_folder>/Sims.exe [user_dir]
 */
#define _GNU_SOURCE
#include "tmrt.h"
#include <X11/Xlib.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>

extern void tm_input_mouse(float nx, float ny, int buttons, int wheel);
extern uint32_t sims_vk_present_count(void);
static void *auto_skip_thread(void *arg) {
    (void)arg;
    while (sims_vk_present_count() < 15) usleep(100000);
    for (int i = 0; i < 6; i++) {
        usleep(400000);
        tm_input_key(0x1B, 1); usleep(60000); tm_input_key(0x1B, 0); /* VK_ESCAPE */
        tm_input_key(0x20, 1); usleep(60000); tm_input_key(0x20, 0); /* VK_SPACE */
        tm_input_mouse(0.5f, 0.5f, 1, 0); usleep(60000); tm_input_mouse(0.5f, 0.5f, 0, 0);
    }
    return NULL;
}

static void *auto_click_thread(void *arg) {
    const char *spec = (const char *)arg;
    float nx = 0.723f, ny = 0.368f;
    sscanf(spec, "%f,%f", &nx, &ny);
    while (sims_vk_present_count() < 450) usleep(100000);
    usleep(500000);
    TM_INFO("[host] SIMS_AUTO_CLICK moving+clicking (%.3f, %.3f)", nx, ny);
    tm_input_mouse(nx, ny, 0, 0);
    usleep(200000);
    tm_input_mouse(nx, ny, 1, 0);
    usleep(120000);
    tm_input_mouse(nx, ny, 0, 0);
    return NULL;
}

void sims_vk_set_x11_window(void *dpy, unsigned long win);
void tm_user32_set_screen(int w, int h);
void ac_game_register(void) {}
void tm_parallel_register(void) {}
recomp_func_t tm_parallel_wrap_export(const char *dll, const char *name, recomp_func_t fn) {
    (void)dll; (void)name; return fn;
}

static void on_sig(int sig, siginfo_t *si, void *uc) {
    (void)uc;
    uintptr_t a = (uintptr_t)si->si_addr, b = (uintptr_t)g_mem_base;
    char m[128];
    if (a >= b && a < b + 0x100000000ull)
        snprintf(m, sizeof m, "signal %d at guest %08X in func %08X", sig, (unsigned)(a - b), g_cur_func);
    else
        snprintf(m, sizeof m, "signal %d at host %p in func %08X", sig, si->si_addr, g_cur_func);
    tm_dump_state(m);
    fflush(stderr);
    _exit(139);
}

int main(int argc, char **argv) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_sig;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, 0);
    sigaction(SIGBUS, &sa, 0);
    sigaction(SIGFPE, &sa, 0);
    sigaction(SIGILL, &sa, 0);

    if (argc < 2) {
        fprintf(stderr, "usage: %s <game_folder>/Sims.exe [user_dir]\n", argv[0]);
        return 2;
    }
    if (getenv("TM_TRACE")) tm_log_level = TM_LOG_TRACE;

    char game[1024];
    snprintf(game, sizeof game, "%s", argv[1]);
    char *sl = strrchr(game, '/');
    if (sl) *sl = 0; else strcpy(game, ".");
    const char *user = argc > 2 ? argv[2] : "/tmp/sims-user";
    char temp[1100];
    snprintf(temp, sizeof temp, "%s/Temp", user);
    tm_path_set_roots(game, user, temp);
    tm_user32_set_screen(1280, 720);

    if (getenv("DISPLAY")) {
        XInitThreads();
        Display *dpy = XOpenDisplay(NULL);
        if (dpy) {
            Window win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), 0, 0, 1280, 720, 0, 0, 0);
            XMapWindow(dpy, win);
            XSync(dpy, False);
            sims_vk_set_x11_window(dpy, (unsigned long)win);
            TM_INFO("[host] X11 window %lu (1280x720) ready", (unsigned long)win);
        } else {
            fprintf(stderr, "[host] could not open X display\n");
        }
    }

    if (getenv("SIMS_AUTO_SKIP")) {
        pthread_t th; pthread_create(&th, NULL, auto_skip_thread, NULL); pthread_detach(th);
    }
    if (getenv("SIMS_AUTO_CLICK")) {
        pthread_t th; pthread_create(&th, NULL, auto_click_thread, (void *)getenv("SIMS_AUTO_CLICK")); pthread_detach(th);
    }
    int r = tm_run(argv[1]);
    fprintf(stderr, "tm_run returned %d\n", r);
    return r;
}

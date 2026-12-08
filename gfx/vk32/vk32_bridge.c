/*
 * vk32_bridge.c - Clean-room x86-32 (Win32 stdcall) <-> 64-bit native Vulkan bridge
 * for The Sims Legacy Collection (Sims.exe -> vulkan-1.dll).
 *
 * Win32 x86-32 Vulkan ABI:
 *   - All Vulkan entry points are __stdcall (callee pops arguments).
 *   - Dispatchable handles (VkInstance, VkPhysicalDevice, VkDevice, VkQueue,
 *     VkCommandBuffer) are 32-bit pointers on guest -> mapped via handle table.
 *   - Non-dispatchable handles (VkBuffer, VkImage, VkDeviceMemory, VkSwapchainKHR,
 *     VkSurfaceKHR, ...) and VkDeviceSize are 64-bit (2 stack slots, 8-byte aligned).
 *   - VK_KHR_win32_surface <-> VK_KHR_android_surface (Android) / VK_KHR_xlib_surface (Linux).
 */
#define _GNU_SOURCE
#include "tmrt.h"
#include <dlfcn.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef __ANDROID__
#define VK_USE_PLATFORM_ANDROID_KHR
#include <android/native_window.h>
#else
#define VK_USE_PLATFORM_XLIB_KHR
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#endif
#include <vulkan/vulkan.h>

/* 64-bit stdcall argument helper (two 32-bit stack slots, little-endian) */
static inline uint64_t ARG64(uint32_t slot) {
    return (uint64_t)ARG(slot) | ((uint64_t)ARG(slot + 1) << 32);
}
static inline uint64_t rd64g(uint32_t va) { uint64_t v; memcpy(&v, G2H(va), 8); return v; }
static inline void     wr64g(uint32_t va, uint64_t v) { memcpy(G2H(va), &v, 8); }

/* ---- Platform window bridge (set by host/main.c or Android jni_main.c) ---- */
static pthread_mutex_t g_vk_mu = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_vk_paused;
static volatile int g_vk_max_fps;
static uint64_t g_last_present_ns;

void sims_vk_set_max_fps(int fps) { g_vk_max_fps = fps; }
void sims_vk_pause(int paused) { g_vk_paused = paused; }

#ifdef __ANDROID__
static ANativeWindow *g_vk_window;
void sims_vk_set_window(void *win) {
    pthread_mutex_lock(&g_vk_mu);
    if (g_vk_window) ANativeWindow_release(g_vk_window);
    g_vk_window = (ANativeWindow *)win;
    if (g_vk_window) ANativeWindow_acquire(g_vk_window);
    pthread_mutex_unlock(&g_vk_mu);
}
#else
static Display *g_x11_dpy;
static Window   g_x11_win;
void sims_vk_set_x11_window(void *dpy, unsigned long win) { g_x11_dpy = (Display *)dpy; g_x11_win = (Window)win; }
#endif

/* ---- Host Vulkan loader (supports libadrenotools Turnip/Custom injection on Android) ---- */
static void *g_vk_lib;
static PFN_vkGetInstanceProcAddr g_vk_gipa;

void sims_vk_set_instance_proc_addr(void *entry) {
    if (entry) g_vk_gipa = (PFN_vkGetInstanceProcAddr)entry;
}

static PFN_vkGetInstanceProcAddr vk_loader_gipa(void) {
    if (g_vk_gipa) return g_vk_gipa;
#ifdef __ANDROID__
    g_vk_lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
#else
    g_vk_lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!g_vk_lib) g_vk_lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
#endif
    if (g_vk_lib) g_vk_gipa = (PFN_vkGetInstanceProcAddr)dlsym(g_vk_lib, "vkGetInstanceProcAddr");
    return g_vk_gipa;
}

/* ---- Dispatchable handle table: guest 32-bit handle <-> host 64-bit pointer ---- */
#define MAX_DHANDLES 4096
static void *g_dhandles[MAX_DHANDLES]; /* index 1..MAX_DHANDLES-1 -> guest handle = 0x7D000000 | idx */
static uint32_t g_next_dh = 1;

static uint32_t dh_wrap(void *host_ptr) {
    if (!host_ptr) return 0;
    pthread_mutex_lock(&g_vk_mu);
    for (uint32_t i = 1; i < g_next_dh; i++) {
        if (g_dhandles[i] == host_ptr) { pthread_mutex_unlock(&g_vk_mu); return 0x7D000000u | i; }
    }
    uint32_t idx = (g_next_dh < MAX_DHANDLES) ? g_next_dh++ : 0;
    if (idx) g_dhandles[idx] = host_ptr;
    pthread_mutex_unlock(&g_vk_mu);
    return idx ? (0x7D000000u | idx) : 0;
}
static void *dh_unwrap(uint32_t gh) {
    if ((gh & 0xFFFF0000u) != 0x7D000000u) return NULL;
    uint32_t idx = gh & 0xFFFFu;
    if (idx == 0 || idx >= MAX_DHANDLES) return NULL;
    return g_dhandles[idx];
}
static void dh_free(uint32_t gh) {
    if ((gh & 0xFFFF0000u) != 0x7D000000u) return;
    uint32_t idx = gh & 0xFFFFu;
    if (idx > 0 && idx < MAX_DHANDLES) g_dhandles[idx] = NULL;
}

/* ---- Active Vulkan host state ---- */
static VkInstance       g_inst;
static VkPhysicalDevice g_phys_dev;
static VkDevice         g_dev;
static uint32_t         g_present_count;
uint32_t sims_vk_present_count(void) { return g_present_count; }

/* ---- Shadow mappings for vkMapMemory (32-bit guest VA <-> 64-bit host pointer) ---- */
#define MAX_MAPS 512
typedef struct {
    VkDeviceMemory mem;
    void          *host_ptr;
    uint32_t       guest_va;
    uint64_t       offset;
    uint64_t       size;
    int            active;
} VkMapEntry;
static VkMapEntry g_maps[MAX_MAPS];

/* ---- Resource tracking for safe shadow-map synchronization ----
 * On unified-memory GPUs (Lavapipe, Adreno/Mali UMA), a single HOST_VISIBLE | DEVICE_LOCAL
 * VkDeviceMemory allocation can hold BOTH CPU-written VkBuffers AND GPU-written
 * VK_IMAGE_TILING_OPTIMAL VkImages (render targets, uploaded textures).
 * Syncing the whole mapped block would overwrite GPU-rendered images with stale shadow zeroes.
 * Fix: track VkBuffer & VkImage bindings and ONLY sync CPU-writable VkBuffer subranges
 * when an allocation contains OPTIMAL VkImages. */
#define MAX_RES_TRK 8192
typedef struct {
    VkBuffer       buf;
    VkDeviceMemory mem;
    uint64_t       off;
    uint64_t       size;
    int            active;
} VkBufTrack;
typedef struct {
    VkImage        img;
    VkDeviceMemory mem;
    uint64_t       off;
    uint64_t       size;
    VkImageTiling  tiling;
    int            active;
} VkImgTrack;
static VkBufTrack g_buf_trk[MAX_RES_TRK];
static VkImgTrack g_img_trk[MAX_RES_TRK];
static int g_buf_trk_hi, g_img_trk_hi;

static void buf_trk_create(VkBuffer buf, uint64_t size) {
    pthread_mutex_lock(&g_vk_mu);
    for (int i = 0; i < MAX_RES_TRK; i++) {
        if (!g_buf_trk[i].active) {
            g_buf_trk[i] = (VkBufTrack){ buf, VK_NULL_HANDLE, 0, size, 1 };
            if (i + 1 > g_buf_trk_hi) g_buf_trk_hi = i + 1;
            break;
        }
    }
    pthread_mutex_unlock(&g_vk_mu);
}
static void buf_trk_bind(VkBuffer buf, VkDeviceMemory mem, uint64_t off) {
    pthread_mutex_lock(&g_vk_mu);
    for (int i = 0; i < g_buf_trk_hi; i++) {
        if (g_buf_trk[i].active && g_buf_trk[i].buf == buf) {
            g_buf_trk[i].mem = mem; g_buf_trk[i].off = off;
            break;
        }
    }
    pthread_mutex_unlock(&g_vk_mu);
}
static void buf_trk_destroy(VkBuffer buf) {
    pthread_mutex_lock(&g_vk_mu);
    for (int i = 0; i < g_buf_trk_hi; i++) {
        if (g_buf_trk[i].active && g_buf_trk[i].buf == buf) {
            g_buf_trk[i].active = 0;
            while (g_buf_trk_hi > 0 && !g_buf_trk[g_buf_trk_hi - 1].active) g_buf_trk_hi--;
            break;
        }
    }
    pthread_mutex_unlock(&g_vk_mu);
}
static void img_trk_create(VkImage img, VkImageTiling tiling) {
    pthread_mutex_lock(&g_vk_mu);
    for (int i = 0; i < MAX_RES_TRK; i++) {
        if (!g_img_trk[i].active) {
            g_img_trk[i] = (VkImgTrack){ img, VK_NULL_HANDLE, 0, 0, tiling, 1 };
            if (i + 1 > g_img_trk_hi) g_img_trk_hi = i + 1;
            break;
        }
    }
    pthread_mutex_unlock(&g_vk_mu);
}
static void img_trk_req(VkImage img, uint64_t size) {
    pthread_mutex_lock(&g_vk_mu);
    for (int i = 0; i < g_img_trk_hi; i++) {
        if (g_img_trk[i].active && g_img_trk[i].img == img) { g_img_trk[i].size = size; break; }
    }
    pthread_mutex_unlock(&g_vk_mu);
}
static void img_trk_bind(VkImage img, VkDeviceMemory mem, uint64_t off) {
    pthread_mutex_lock(&g_vk_mu);
    for (int i = 0; i < g_img_trk_hi; i++) {
        if (g_img_trk[i].active && g_img_trk[i].img == img) { g_img_trk[i].mem = mem; g_img_trk[i].off = off; break; }
    }
    pthread_mutex_unlock(&g_vk_mu);
}
static void img_trk_destroy(VkImage img) {
    pthread_mutex_lock(&g_vk_mu);
    for (int i = 0; i < g_img_trk_hi; i++) {
        if (g_img_trk[i].active && g_img_trk[i].img == img) {
            g_img_trk[i].active = 0;
            while (g_img_trk_hi > 0 && !g_img_trk[g_img_trk_hi - 1].active) g_img_trk_hi--;
            break;
        }
    }
    pthread_mutex_unlock(&g_vk_mu);
}

static int page_is_nonzero(const uint8_t *p, size_t n) {
    const uint64_t *q = (const uint64_t *)p;
    size_t nq = n >> 3;
    for (size_t i = 0; i < nq; i++) if (q[i]) return 1;
    for (size_t i = nq << 3; i < n; i++) if (p[i]) return 1;
    return 0;
}

static void map_sync_one(const VkMapEntry *m, int is_unmap) {
    if (!m->active || !m->host_ptr || !m->guest_va || m->size == 0) return;
    uint64_t m_start = m->offset, m_end = m->offset + m->size;
    int synced_any_bound = 0, has_opt_img = 0;

    for (int j = 0; j < g_img_trk_hi; j++) {
        if (!g_img_trk[j].active || g_img_trk[j].mem != m->mem) continue;
        if (g_img_trk[j].tiling == VK_IMAGE_TILING_OPTIMAL) {
            has_opt_img = 1;
        } else if (g_img_trk[j].size > 0) {
            uint64_t b0 = g_img_trk[j].off, b1 = b0 + g_img_trk[j].size;
            if (b1 <= m_start || b0 >= m_end) continue;
            if (b0 < m_start) b0 = m_start;
            if (b1 > m_end) b1 = m_end;
            uint64_t rel = b0 - m_start, len = b1 - b0;
            memcpy((uint8_t *)m->host_ptr + rel, (const uint8_t *)G2H(m->guest_va) + rel, (size_t)len);
            synced_any_bound = 1;
        }
    }
    for (int j = 0; j < g_buf_trk_hi; j++) {
        if (!g_buf_trk[j].active || g_buf_trk[j].mem != m->mem || g_buf_trk[j].size == 0) continue;
        uint64_t b0 = g_buf_trk[j].off, b1 = b0 + g_buf_trk[j].size;
        if (b1 <= m_start || b0 >= m_end) continue;
        if (b0 < m_start) b0 = m_start;
        if (b1 > m_end) b1 = m_end;
        uint64_t rel = b0 - m_start, len = b1 - b0;
        memcpy((uint8_t *)m->host_ptr + rel, (const uint8_t *)G2H(m->guest_va) + rel, (size_t)len);
        synced_any_bound = 1;
    }
    /* On vkUnmapMemory of an allocation with no bound resources yet, copy only non-zero 4 KiB pages
     * so unwritten huge VMA slabs never waste bandwidth or touch unbacked pages. */
    if (is_unmap && !synced_any_bound && !has_opt_img) {
        const uint8_t *src = (const uint8_t *)G2H(m->guest_va);
        uint8_t *dst = (uint8_t *)m->host_ptr;
        for (uint64_t off = 0; off < m->size; off += 4096) {
            size_t chunk = (m->size - off >= 4096) ? 4096 : (size_t)(m->size - off);
            if (page_is_nonzero(src + off, chunk)) memcpy(dst + off, src + off, chunk);
        }
    }
}

static void maps_sync_to_host(VkDeviceMemory filter) {
    pthread_mutex_lock(&g_vk_mu);
    for (int i = 0; i < MAX_MAPS; i++) {
        if (!g_maps[i].active) continue;
        if (filter && g_maps[i].mem != filter) continue;
        map_sync_one(&g_maps[i], 0);
    }
    pthread_mutex_unlock(&g_vk_mu);
}

/* ---- Helper: load host Vulkan function pointer ---- */
static PFN_vkVoidFunction load_inst_fn(VkInstance inst, const char *name) {
    PFN_vkGetInstanceProcAddr g = vk_loader_gipa();
    return g ? g(inst, name) : NULL;
}
static PFN_vkVoidFunction load_dev_fn(VkDevice dev, const char *name) {
    if (!dev) return load_inst_fn(g_inst, name);
    PFN_vkGetDeviceProcAddr gdp = (PFN_vkGetDeviceProcAddr)load_inst_fn(g_inst, "vkGetDeviceProcAddr");
    PFN_vkVoidFunction f = gdp ? gdp(dev, name) : NULL;
    return f ? f : load_inst_fn(g_inst, name);
}

/* ======================== Core Instance / Enum / Device ======================== */

static void vk32_EnumerateInstanceExtensionProperties(void) {
    const char *layer = ARGS(0); uint32_t pcnt = ARG(1), pprops = ARG(2);
    PFN_vkEnumerateInstanceExtensionProperties fn = (PFN_vkEnumerateInstanceExtensionProperties)load_inst_fn(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties");
    if (!fn) RET(VK_ERROR_INITIALIZATION_FAILED, 3);
    uint32_t cnt = pcnt ? rd32(pcnt) : 0;
    VkExtensionProperties *props = (pprops && cnt) ? (VkExtensionProperties *)malloc(cnt * sizeof(*props)) : NULL;
    VkResult r = fn(layer, &cnt, props);
    if (props && (r == VK_SUCCESS || r == VK_INCOMPLETE)) {
        /* Rewrite platform surface extension name to VK_KHR_win32_surface for Win32 guest */
        for (uint32_t i = 0; i < cnt; i++) {
            if (!strcmp(props[i].extensionName, "VK_KHR_android_surface") ||
                !strcmp(props[i].extensionName, "VK_KHR_xlib_surface")) {
                snprintf(props[i].extensionName, sizeof(props[i].extensionName), "VK_KHR_win32_surface");
            }
        }
        memcpy(G2H(pprops), props, cnt * sizeof(*props));
    }
    if (pcnt) wr32(pcnt, cnt);
    free(props);
    RET(r, 3);
}

static void vk32_EnumerateInstanceLayerProperties(void) {
    uint32_t pcnt = ARG(0), pprops = ARG(1);
    if (pcnt) wr32(pcnt, 0);
    (void)pprops;
    RET(VK_SUCCESS, 2);
}

static void vk32_CreateInstance(void) {
    uint32_t ci32 = ARG(0), pinst = ARG(2);
    PFN_vkCreateInstance fn = (PFN_vkCreateInstance)load_inst_fn(VK_NULL_HANDLE, "vkCreateInstance");
    if (!fn || !ci32 || !pinst) RET(VK_ERROR_INITIALIZATION_FAILED, 3);
    /* Guest VkInstanceCreateInfo (32-bit):
     * +0 sType, +4 pNext, +8 flags, +12 pApplicationInfo,
     * +16 enabledLayerCount, +20 ppEnabledLayerNames,
     * +24 enabledExtensionCount, +28 ppEnabledExtensionNames */
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    uint32_t app32 = rd32(ci32 + 12);
    if (app32) {
        uint32_t an = rd32(app32 + 8), en = rd32(app32 + 16);
        app.pApplicationName = an ? (const char *)G2H(an) : "SimsLegacy";
        app.applicationVersion = rd32(app32 + 12);
        app.pEngineName = en ? (const char *)G2H(en) : "Sims";
        app.engineVersion = rd32(app32 + 20);
        app.apiVersion = rd32(app32 + 24);
    }
    uint32_t nexts = rd32(ci32 + 24), ext_arr32 = rd32(ci32 + 28);
    const char *exts[64]; uint32_t out_ext = 0;
    for (uint32_t i = 0; i < nexts && out_ext < 64; i++) {
        uint32_t s = rd32(ext_arr32 + i * 4);
        const char *nm = s ? (const char *)G2H(s) : "";
        if (!strcmp(nm, "VK_KHR_win32_surface")) {
#ifdef __ANDROID__
            nm = "VK_KHR_android_surface";
#else
            nm = "VK_KHR_xlib_surface";
#endif
        } else if (!strcmp(nm, "VK_EXT_debug_utils")) {
            continue; /* skip optional debug utils on mobile/lavapipe */
        }
        exts[out_ext++] = nm;
    }
    VkInstanceCreateInfo ci = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    ci.flags = rd32(ci32 + 8);
    ci.pApplicationInfo = app32 ? &app : NULL;
    ci.enabledExtensionCount = out_ext;
    ci.ppEnabledExtensionNames = exts;
    VkInstance inst = VK_NULL_HANDLE;
    VkResult r = fn(&ci, NULL, &inst);
    TM_INFO("[vk32] vkCreateInstance(api=0x%x, exts=%u) -> %d inst=%p", app.apiVersion, out_ext, r, (void *)inst);
    if (r == VK_SUCCESS) {
        g_inst = inst;
        wr32(pinst, dh_wrap(inst));
    }
    RET(r, 3);
}

static void vk32_DestroyInstance(void) {
    uint32_t gi = ARG(0);
    VkInstance inst = (VkInstance)dh_unwrap(gi);
    PFN_vkDestroyInstance fn = (PFN_vkDestroyInstance)load_inst_fn(inst, "vkDestroyInstance");
    if (fn && inst) fn(inst, NULL);
    dh_free(gi);
    if (inst == g_inst) g_inst = VK_NULL_HANDLE;
    RET(0, 2);
}

static void vk32_EnumeratePhysicalDevices(void) {
    VkInstance inst = (VkInstance)dh_unwrap(ARG(0));
    uint32_t pcnt = ARG(1), pdevs = ARG(2);
    PFN_vkEnumeratePhysicalDevices fn = (PFN_vkEnumeratePhysicalDevices)load_inst_fn(inst, "vkEnumeratePhysicalDevices");
    if (!fn || !inst) RET(VK_ERROR_INITIALIZATION_FAILED, 3);
    uint32_t cnt = pcnt ? rd32(pcnt) : 0;
    VkPhysicalDevice devs[16];
    if (cnt > 16) cnt = 16;
    VkResult r = fn(inst, &cnt, pdevs ? devs : NULL);
    if (pdevs && (r == VK_SUCCESS || r == VK_INCOMPLETE)) {
        for (uint32_t i = 0; i < cnt; i++) wr32(pdevs + i * 4, dh_wrap(devs[i]));
    }
    if (pcnt) wr32(pcnt, cnt);
    RET(r, 3);
}

static void vk32_GetPhysicalDeviceProperties(void) {
    VkPhysicalDevice pd = (VkPhysicalDevice)dh_unwrap(ARG(0));
    uint32_t out = ARG(1);
    PFN_vkGetPhysicalDeviceProperties fn = (PFN_vkGetPhysicalDeviceProperties)load_inst_fn(g_inst, "vkGetPhysicalDeviceProperties");
    if (fn && pd && out) {
        VkPhysicalDeviceProperties props; memset(&props, 0, sizeof props);
        fn(pd, &props);
        /* MSVC x86-32 sizeof(VkPhysicalDeviceProperties) == 816 vs linux64 == 824 because
         * limits.minMemoryMapAlignment is size_t (4B on 32-bit vs 8B on 64-bit). */
        size_t pre = offsetof(VkPhysicalDeviceProperties, limits) + offsetof(VkPhysicalDeviceLimits, minMemoryMapAlignment);
        size_t post_src = offsetof(VkPhysicalDeviceProperties, limits) + offsetof(VkPhysicalDeviceLimits, minTexelBufferOffsetAlignment);
        size_t post_dst = post_src - 8;
        memcpy(G2H(out), &props, pre);
        wr32(out + (uint32_t)pre, (uint32_t)props.limits.minMemoryMapAlignment);
        wr32(out + (uint32_t)pre + 4, 0);
        memcpy(G2H(out + (uint32_t)post_dst), (const uint8_t *)&props + post_src, sizeof(props) - post_src);
        static int logged;
        if (!logged) {
            logged = 1;
            TM_INFO("[vk32] PhysicalDevice: '%s' api=%u.%u.%u vendor=0x%04x (minUbo=%llu)",
                    props.deviceName, VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion),
                    VK_VERSION_PATCH(props.apiVersion), props.vendorID,
                    (unsigned long long)props.limits.minUniformBufferOffsetAlignment);
        }
    }
    RET(0, 2);
}

static void vk32_GetPhysicalDeviceFeatures(void) {
    VkPhysicalDevice pd = (VkPhysicalDevice)dh_unwrap(ARG(0));
    uint32_t out = ARG(1);
    PFN_vkGetPhysicalDeviceFeatures fn = (PFN_vkGetPhysicalDeviceFeatures)load_inst_fn(g_inst, "vkGetPhysicalDeviceFeatures");
    if (fn && pd && out) fn(pd, (VkPhysicalDeviceFeatures *)G2H(out));
    RET(0, 2);
}

static void vk32_GetPhysicalDeviceMemoryProperties(void) {
    VkPhysicalDevice pd = (VkPhysicalDevice)dh_unwrap(ARG(0));
    uint32_t out = ARG(1);
    PFN_vkGetPhysicalDeviceMemoryProperties fn = (PFN_vkGetPhysicalDeviceMemoryProperties)load_inst_fn(g_inst, "vkGetPhysicalDeviceMemoryProperties");
    if (fn && pd && out) fn(pd, (VkPhysicalDeviceMemoryProperties *)G2H(out));
    RET(0, 2);
}

static void vk32_GetPhysicalDeviceMemoryProperties2(void) {
    VkPhysicalDevice pd = (VkPhysicalDevice)dh_unwrap(ARG(0));
    uint32_t out32 = ARG(1);
    /* Guest VkPhysicalDeviceMemoryProperties2: +0 sType, +4 pNext (4B), +8 VkPhysicalDeviceMemoryProperties */
    PFN_vkGetPhysicalDeviceMemoryProperties fn = (PFN_vkGetPhysicalDeviceMemoryProperties)load_inst_fn(g_inst, "vkGetPhysicalDeviceMemoryProperties");
    if (fn && pd && out32) fn(pd, (VkPhysicalDeviceMemoryProperties *)G2H(out32 + 8));
    RET(0, 2);
}

static void vk32_GetPhysicalDeviceFormatProperties(void) {
    VkPhysicalDevice pd = (VkPhysicalDevice)dh_unwrap(ARG(0));
    VkFormat fmt = (VkFormat)ARG(1); uint32_t out = ARG(2);
    PFN_vkGetPhysicalDeviceFormatProperties fn = (PFN_vkGetPhysicalDeviceFormatProperties)load_inst_fn(g_inst, "vkGetPhysicalDeviceFormatProperties");
    if (fn && pd && out) fn(pd, fmt, (VkFormatProperties *)G2H(out));
    RET(0, 3);
}

static void vk32_GetPhysicalDeviceQueueFamilyProperties(void) {
    VkPhysicalDevice pd = (VkPhysicalDevice)dh_unwrap(ARG(0));
    uint32_t pcnt = ARG(1), pprops = ARG(2);
    PFN_vkGetPhysicalDeviceQueueFamilyProperties fn = (PFN_vkGetPhysicalDeviceQueueFamilyProperties)load_inst_fn(g_inst, "vkGetPhysicalDeviceQueueFamilyProperties");
    uint32_t cnt = pcnt ? rd32(pcnt) : 0;
    if (fn && pd) fn(pd, &cnt, pprops ? (VkQueueFamilyProperties *)G2H(pprops) : NULL);
    if (pcnt) wr32(pcnt, cnt);
    RET(0, 3);
}

static void vk32_EnumerateDeviceExtensionProperties(void) {
    VkPhysicalDevice pd = (VkPhysicalDevice)dh_unwrap(ARG(0));
    const char *layer = ARGS(1); uint32_t pcnt = ARG(2), pprops = ARG(3);
    PFN_vkEnumerateDeviceExtensionProperties fn = (PFN_vkEnumerateDeviceExtensionProperties)load_inst_fn(g_inst, "vkEnumerateDeviceExtensionProperties");
    uint32_t cnt = pcnt ? rd32(pcnt) : 0;
    VkResult r = (fn && pd) ? fn(pd, layer, &cnt, pprops ? (VkExtensionProperties *)G2H(pprops) : NULL) : VK_ERROR_INITIALIZATION_FAILED;
    if (pcnt) wr32(pcnt, cnt);
    RET(r, 4);
}

static void vk32_EnumerateDeviceLayerProperties(void) {
    if (ARG(1)) wr32(ARG(1), 0);
    RET(VK_SUCCESS, 3);
}

static void vk32_CreateWin32SurfaceKHR(void) {
    VkInstance inst = (VkInstance)dh_unwrap(ARG(0));
    uint32_t psurf = ARG(3);
    if (!inst || !psurf) RET(VK_ERROR_INITIALIZATION_FAILED, 4);
    VkSurfaceKHR surf = VK_NULL_HANDLE;
    VkResult r = VK_ERROR_INITIALIZATION_FAILED;
#ifdef __ANDROID__
    PFN_vkCreateAndroidSurfaceKHR fn = (PFN_vkCreateAndroidSurfaceKHR)load_inst_fn(inst, "vkCreateAndroidSurfaceKHR");
    /* Wait up to 3s for SurfaceView.surfaceCreated on cold Activity startup */
    for (int w = 0; w < 300 && !g_vk_window; w++) {
        TM_BLOCKING_BEGIN();
        usleep(10000);
        TM_BLOCKING_END();
    }
    if (fn && g_vk_window) {
        VkAndroidSurfaceCreateInfoKHR ci = { VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR };
        ci.window = g_vk_window;
        r = fn(inst, &ci, NULL, &surf);
    }
#else
    PFN_vkCreateXlibSurfaceKHR fn = (PFN_vkCreateXlibSurfaceKHR)load_inst_fn(inst, "vkCreateXlibSurfaceKHR");
    if (fn && g_x11_dpy && g_x11_win) {
        VkXlibSurfaceCreateInfoKHR ci = { VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR };
        ci.dpy = g_x11_dpy; ci.window = g_x11_win;
        r = fn(inst, &ci, NULL, &surf);
    }
#endif
    TM_INFO("[vk32] vkCreateWin32SurfaceKHR -> %d surf=%#llx", r, (unsigned long long)surf);
    if (r == VK_SUCCESS) wr64g(psurf, (uint64_t)(uintptr_t)surf);
    RET(r, 4);
}

static void vk32_DestroySurfaceKHR(void) {
    VkInstance inst = (VkInstance)dh_unwrap(ARG(0));
    VkSurfaceKHR surf = (VkSurfaceKHR)(uintptr_t)ARG64(1);
    PFN_vkDestroySurfaceKHR fn = (PFN_vkDestroySurfaceKHR)load_inst_fn(inst, "vkDestroySurfaceKHR");
    if (fn && inst && surf) fn(inst, surf, NULL);
    RET(0, 4); /* inst(1) + surf(2) + alloc(1) = 4 */
}

static void vk32_GetPhysicalDeviceSurfaceSupportKHR(void) {
    VkPhysicalDevice pd = (VkPhysicalDevice)dh_unwrap(ARG(0));
    uint32_t qfi = ARG(1);
    VkSurfaceKHR surf = (VkSurfaceKHR)(uintptr_t)ARG64(2);
    uint32_t psup = ARG(4);
    PFN_vkGetPhysicalDeviceSurfaceSupportKHR fn = (PFN_vkGetPhysicalDeviceSurfaceSupportKHR)load_inst_fn(g_inst, "vkGetPhysicalDeviceSurfaceSupportKHR");
    VkBool32 sup = VK_FALSE;
    VkResult r = (fn && pd) ? fn(pd, qfi, surf, &sup) : VK_ERROR_INITIALIZATION_FAILED;
    if (psup) wr32(psup, sup);
    RET(r, 5);
}

static void vk32_GetPhysicalDeviceSurfaceCapabilitiesKHR(void) {
    VkPhysicalDevice pd = (VkPhysicalDevice)dh_unwrap(ARG(0));
    VkSurfaceKHR surf = (VkSurfaceKHR)(uintptr_t)ARG64(1);
    uint32_t out = ARG(3);
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR fn = (PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR)load_inst_fn(g_inst, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    VkResult r = (fn && pd && out) ? fn(pd, surf, (VkSurfaceCapabilitiesKHR *)G2H(out)) : VK_ERROR_INITIALIZATION_FAILED;
    RET(r, 4);
}

static void vk32_GetPhysicalDeviceSurfaceFormatsKHR(void) {
    VkPhysicalDevice pd = (VkPhysicalDevice)dh_unwrap(ARG(0));
    VkSurfaceKHR surf = (VkSurfaceKHR)(uintptr_t)ARG64(1);
    uint32_t pcnt = ARG(3), pfmts = ARG(4);
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR fn = (PFN_vkGetPhysicalDeviceSurfaceFormatsKHR)load_inst_fn(g_inst, "vkGetPhysicalDeviceSurfaceFormatsKHR");
    uint32_t cnt = pcnt ? rd32(pcnt) : 0;
    VkResult r = (fn && pd) ? fn(pd, surf, &cnt, pfmts ? (VkSurfaceFormatKHR *)G2H(pfmts) : NULL) : VK_ERROR_INITIALIZATION_FAILED;
    if (pcnt) wr32(pcnt, cnt);
    RET(r, 5);
}

static void vk32_GetPhysicalDeviceSurfacePresentModesKHR(void) {
    VkPhysicalDevice pd = (VkPhysicalDevice)dh_unwrap(ARG(0));
    VkSurfaceKHR surf = (VkSurfaceKHR)(uintptr_t)ARG64(1);
    uint32_t pcnt = ARG(3), pmodes = ARG(4);
    PFN_vkGetPhysicalDeviceSurfacePresentModesKHR fn = (PFN_vkGetPhysicalDeviceSurfacePresentModesKHR)load_inst_fn(g_inst, "vkGetPhysicalDeviceSurfacePresentModesKHR");
    uint32_t cnt = pcnt ? rd32(pcnt) : 0;
    VkResult r = (fn && pd) ? fn(pd, surf, &cnt, pmodes ? (VkPresentModeKHR *)G2H(pmodes) : NULL) : VK_ERROR_INITIALIZATION_FAILED;
    if (pcnt) wr32(pcnt, cnt);
    RET(r, 5);
}

static void vk32_CreateDevice(void) {
    VkPhysicalDevice pd = (VkPhysicalDevice)dh_unwrap(ARG(0));
    uint32_t ci32 = ARG(1), pdev = ARG(3);
    PFN_vkCreateDevice fn = (PFN_vkCreateDevice)load_inst_fn(g_inst, "vkCreateDevice");
    if (!fn || !pd || !ci32 || !pdev) RET(VK_ERROR_INITIALIZATION_FAILED, 4);
    /* Guest VkDeviceCreateInfo (32-bit):
     * +0 sType, +4 pNext, +8 flags, +12 queueCreateInfoCount, +16 pQueueCreateInfos,
     * +20 enabledLayerCount, +24 ppEnabledLayerNames,
     * +28 enabledExtensionCount, +32 ppEnabledExtensionNames, +36 pEnabledFeatures */
    uint32_t qcnt = rd32(ci32 + 12), qarr32 = rd32(ci32 + 16);
    VkDeviceQueueCreateInfo qci[8];
    if (qcnt > 8) qcnt = 8;
    for (uint32_t i = 0; i < qcnt; i++) {
        /* Guest VkDeviceQueueCreateInfo (32-bit, sizeof=24):
         * +0 sType, +4 pNext, +8 flags, +12 queueFamilyIndex, +16 queueCount, +20 pQueuePriorities */
        uint32_t q = qarr32 + i * 24;
        memset(&qci[i], 0, sizeof qci[i]);
        qci[i].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci[i].flags = rd32(q + 8);
        qci[i].queueFamilyIndex = rd32(q + 12);
        qci[i].queueCount = rd32(q + 16);
        uint32_t prio = rd32(q + 20);
        qci[i].pQueuePriorities = prio ? (const float *)G2H(prio) : NULL;
    }
    uint32_t ecnt = rd32(ci32 + 28), earr32 = rd32(ci32 + 32);
    const char *exts[64]; uint32_t out_ext = 0;
    for (uint32_t i = 0; i < ecnt && out_ext < 64; i++) {
        uint32_t s = rd32(earr32 + i * 4);
        if (s) exts[out_ext++] = (const char *)G2H(s);
    }
    uint32_t feat32 = rd32(ci32 + 36);
    VkDeviceCreateInfo ci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    ci.flags = rd32(ci32 + 8);
    ci.queueCreateInfoCount = qcnt;
    ci.pQueueCreateInfos = qci;
    ci.enabledExtensionCount = out_ext;
    ci.ppEnabledExtensionNames = exts;
    ci.pEnabledFeatures = feat32 ? (const VkPhysicalDeviceFeatures *)G2H(feat32) : NULL;
    VkDevice dev = VK_NULL_HANDLE;
    VkResult r = fn(pd, &ci, NULL, &dev);
    TM_INFO("[vk32] vkCreateDevice(queues=%u, exts=%u) -> %d dev=%p", qcnt, out_ext, r, (void *)dev);
    if (r == VK_SUCCESS) { g_phys_dev = pd; g_dev = dev; wr32(pdev, dh_wrap(dev)); }
    RET(r, 4);
}

static void vk32_DestroyDevice(void) {
    uint32_t gd = ARG(0); VkDevice dev = (VkDevice)dh_unwrap(gd);
    PFN_vkDestroyDevice fn = (PFN_vkDestroyDevice)load_dev_fn(dev, "vkDestroyDevice");
    if (fn && dev) fn(dev, NULL);
    dh_free(gd);
    if (dev == g_dev) g_dev = VK_NULL_HANDLE;
    RET(0, 2);
}

static void vk32_GetDeviceQueue(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t qfi = ARG(1), qi = ARG(2), pq = ARG(3);
    PFN_vkGetDeviceQueue fn = (PFN_vkGetDeviceQueue)load_dev_fn(dev, "vkGetDeviceQueue");
    VkQueue q = VK_NULL_HANDLE;
    if (fn && dev) fn(dev, qfi, qi, &q);
    if (pq) wr32(pq, dh_wrap(q));
    RET(0, 4);
}

static void vk32_DeviceWaitIdle(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    PFN_vkDeviceWaitIdle fn = (PFN_vkDeviceWaitIdle)load_dev_fn(dev, "vkDeviceWaitIdle");
    TM_BLOCKING_BEGIN();
    VkResult r = (fn && dev) ? fn(dev) : VK_SUCCESS;
    TM_BLOCKING_END();
    RET(r, 1);
}

static void vk32_QueueWaitIdle(void) {
    VkQueue q = (VkQueue)dh_unwrap(ARG(0));
    PFN_vkQueueWaitIdle fn = (PFN_vkQueueWaitIdle)load_dev_fn(g_dev, "vkQueueWaitIdle");
    TM_BLOCKING_BEGIN();
    VkResult r = (fn && q) ? fn(q) : VK_SUCCESS;
    TM_BLOCKING_END();
    RET(r, 1);
}

/* ---- Dynamic lookup: vkGetInstanceProcAddr & vkGetDeviceProcAddr ---- */
static void vk32_unimpl_trap(void) {
    TM_WARN("[vk32] unimplemented Vulkan function called at eip=%08X", rd32(g_esp));
    RET(VK_ERROR_EXTENSION_NOT_PRESENT, 0);
}

static uint32_t vk32_lookup(const char *name) {
    if (!name || !*name) return 0;
    uint32_t va = tm_proc_address("vulkan-1.dll", name);
    if (va) return va;
    TM_WARN("[vk32] missing Vulkan export: %s", name);
    return tm_import_va("vulkan-1.dll", name, 1);
}

static void vk32_GetInstanceProcAddr(void) {
    const char *name = ARGS(1);
    uint32_t va = vk32_lookup(name);
    RET(va, 2);
}

static void vk32_GetDeviceProcAddr(void) {
    const char *name = ARGS(1);
    uint32_t va = vk32_lookup(name);
    RET(va, 2);
}

/* ---- Swapchain ---- */
static void vk32_CreateSwapchainKHR(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t ci32 = ARG(1), psc = ARG(3);
    PFN_vkCreateSwapchainKHR fn = (PFN_vkCreateSwapchainKHR)load_dev_fn(dev, "vkCreateSwapchainKHR");
    if (!fn || !dev || !ci32 || !psc) RET(VK_ERROR_INITIALIZATION_FAILED, 4);
    /* Guest VkSwapchainCreateInfoKHR (32-bit, 8-byte aligned VkSurfaceKHR/oldSwapchain):
     * +0 sType, +4 pNext, +8 flags, +12 pad?, NO: MSVC alignof(uint64_t)==8 -> +16 surface(8),
     * +24 minImageCount, +28 imageFormat, +32 imageColorSpace, +36 imageExtent(8),
     * +44 imageArrayLayers, +48 imageUsage, +52 imageSharingMode, +56 queueFamilyIndexCount,
     * +60 pQueueFamilyIndices(4), +64 preTransform, +68 compositeAlpha, +72 presentMode,
     * +76 clipped, +80 oldSwapchain(8) */
    VkSwapchainCreateInfoKHR ci = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    ci.flags = rd32(ci32 + 8);
    ci.surface = (VkSurfaceKHR)(uintptr_t)rd64g(ci32 + 16);
    ci.minImageCount = rd32(ci32 + 24);
    ci.imageFormat = (VkFormat)rd32(ci32 + 28);
    ci.imageColorSpace = (VkColorSpaceKHR)rd32(ci32 + 32);
    ci.imageExtent.width = rd32(ci32 + 36);
    ci.imageExtent.height = rd32(ci32 + 40);
    ci.imageArrayLayers = rd32(ci32 + 44);
    ci.imageUsage = rd32(ci32 + 48);
    ci.imageSharingMode = (VkSharingMode)rd32(ci32 + 52);
    ci.queueFamilyIndexCount = rd32(ci32 + 56);
    uint32_t qfi = rd32(ci32 + 60);
    ci.pQueueFamilyIndices = qfi ? (const uint32_t *)G2H(qfi) : NULL;
    ci.preTransform = (VkSurfaceTransformFlagBitsKHR)rd32(ci32 + 64);
    ci.compositeAlpha = (VkCompositeAlphaFlagBitsKHR)rd32(ci32 + 68);
    ci.presentMode = (VkPresentModeKHR)rd32(ci32 + 72);
    ci.clipped = rd32(ci32 + 76);
    ci.oldSwapchain = (VkSwapchainKHR)(uintptr_t)rd64g(ci32 + 80);
#ifdef __ANDROID__
    /* Mali / rotated-panel Android safety: ensure preTransform, compositeAlpha & extent are supported */
    if (g_phys_dev && ci.surface) {
        PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR getCaps =
            (PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR)load_inst_fn(g_inst, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
        VkSurfaceCapabilitiesKHR caps;
        if (getCaps && getCaps(g_phys_dev, ci.surface, &caps) == VK_SUCCESS) {
            if (caps.currentExtent.width != 0xFFFFFFFFu && caps.currentExtent.width > 0 && caps.currentExtent.height > 0) {
                ci.imageExtent = caps.currentExtent;
            } else {
                if (ci.imageExtent.width < caps.minImageExtent.width) ci.imageExtent.width = caps.minImageExtent.width;
                if (ci.imageExtent.width > caps.maxImageExtent.width) ci.imageExtent.width = caps.maxImageExtent.width;
                if (ci.imageExtent.height < caps.minImageExtent.height) ci.imageExtent.height = caps.minImageExtent.height;
                if (ci.imageExtent.height > caps.maxImageExtent.height) ci.imageExtent.height = caps.maxImageExtent.height;
            }
            if ((caps.supportedTransforms & ci.preTransform) == 0) {
                ci.preTransform = (caps.supportedTransforms & caps.currentTransform) ? caps.currentTransform : VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
            }
            if ((caps.supportedCompositeAlpha & ci.compositeAlpha) == 0) {
                static const VkCompositeAlphaFlagBitsKHR kOrder[] = {
                    VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
                    VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR
                };
                for (int k = 0; k < 4; k++) if (caps.supportedCompositeAlpha & kOrder[k]) { ci.compositeAlpha = kOrder[k]; break; }
            }
            if (ci.minImageCount < caps.minImageCount) ci.minImageCount = caps.minImageCount;
            if (caps.maxImageCount > 0 && ci.minImageCount > caps.maxImageCount) ci.minImageCount = caps.maxImageCount;
        }
    }
#endif
    VkSwapchainKHR sc = VK_NULL_HANDLE;
    VkResult r = fn(dev, &ci, NULL, &sc);
    TM_INFO("[vk32] vkCreateSwapchainKHR(%ux%u fmt=%d tr=%#x alpha=%#x) -> %d",
            ci.imageExtent.width, ci.imageExtent.height, ci.imageFormat, ci.preTransform, ci.compositeAlpha, r);
    if (r == VK_SUCCESS) wr64g(psc, (uint64_t)(uintptr_t)sc);
    RET(r, 4);
}

static void vk32_DestroySwapchainKHR(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkSwapchainKHR sc = (VkSwapchainKHR)(uintptr_t)ARG64(1);
    PFN_vkDestroySwapchainKHR fn = (PFN_vkDestroySwapchainKHR)load_dev_fn(dev, "vkDestroySwapchainKHR");
    if (fn && dev && sc) fn(dev, sc, NULL);
    RET(0, 4);
}

static void vk32_GetSwapchainImagesKHR(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkSwapchainKHR sc = (VkSwapchainKHR)(uintptr_t)ARG64(1);
    uint32_t pcnt = ARG(3), pimgs = ARG(4);
    PFN_vkGetSwapchainImagesKHR fn = (PFN_vkGetSwapchainImagesKHR)load_dev_fn(dev, "vkGetSwapchainImagesKHR");
    uint32_t cnt = pcnt ? rd32(pcnt) : 0;
    VkResult r = (fn && dev) ? fn(dev, sc, &cnt, pimgs ? (VkImage *)G2H(pimgs) : NULL) : VK_ERROR_INITIALIZATION_FAILED;
    if (pcnt) wr32(pcnt, cnt);
    RET(r, 5);
}

static void vk32_AcquireNextImageKHR(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkSwapchainKHR sc = (VkSwapchainKHR)(uintptr_t)ARG64(1);
    uint64_t timeout = ARG64(3);
    VkSemaphore sem = (VkSemaphore)(uintptr_t)ARG64(5);
    VkFence fence = (VkFence)(uintptr_t)ARG64(7);
    uint32_t pidx = ARG(9);
    PFN_vkAcquireNextImageKHR fn = (PFN_vkAcquireNextImageKHR)load_dev_fn(dev, "vkAcquireNextImageKHR");
    uint32_t idx = 0;
    TM_BLOCKING_BEGIN();
    VkResult r = (fn && dev) ? fn(dev, sc, timeout, sem, fence, &idx) : VK_ERROR_INITIALIZATION_FAILED;
    TM_BLOCKING_END();
    if (pidx) wr32(pidx, idx);
    RET(r, 10);
}

static void vk32_QueuePresentKHR(void) {
    VkQueue q = (VkQueue)dh_unwrap(ARG(0));
    uint32_t pi32 = ARG(1);
    PFN_vkQueuePresentKHR fn = (PFN_vkQueuePresentKHR)load_dev_fn(g_dev, "vkQueuePresentKHR");
    if (!fn || !q || !pi32) RET(VK_ERROR_INITIALIZATION_FAILED, 2);
    /* Guest VkPresentInfoKHR (32-bit):
     * +0 sType, +4 pNext, +8 waitSemaphoreCount, +12 pWaitSemaphores,
     * +16 swapchainCount, +20 pSwapchains, +24 pImageIndices, +28 pResults */
    VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    pi.waitSemaphoreCount = rd32(pi32 + 8);
    uint32_t ws = rd32(pi32 + 12), scs = rd32(pi32 + 20), idxs = rd32(pi32 + 24), res = rd32(pi32 + 28);
    pi.pWaitSemaphores = ws ? (const VkSemaphore *)G2H(ws) : NULL;
    pi.swapchainCount = rd32(pi32 + 16);
    pi.pSwapchains = scs ? (const VkSwapchainKHR *)G2H(scs) : NULL;
    pi.pImageIndices = idxs ? (const uint32_t *)G2H(idxs) : NULL;
    pi.pResults = res ? (VkResult *)G2H(res) : NULL;
    TM_BLOCKING_BEGIN();
    while (g_vk_paused && !g_guest_exit_requested) usleep(20000);
    VkResult r = fn(q, &pi);
    int max_fps = g_vk_max_fps;
    if (max_fps > 0) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t now = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
        uint64_t target_ns = 1000000000ull / (uint64_t)max_fps;
        if (g_last_present_ns && now - g_last_present_ns < target_ns) {
            usleep((useconds_t)((target_ns - (now - g_last_present_ns)) / 1000ull));
            clock_gettime(CLOCK_MONOTONIC, &ts);
            now = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
        }
        g_last_present_ns = now;
    }
    TM_BLOCKING_END();
#ifdef __ANDROID__
    /* Do not trigger unnecessary swapchain recreate on VK_SUBOPTIMAL_KHR (Mali/Android) */
    if (r == VK_SUBOPTIMAL_KHR) r = VK_SUCCESS;
#endif
    g_present_count++;
    if (g_present_count == 1 || (g_present_count % 100) == 0) {
        TM_INFO("[vk32] Present #%u -> %d", g_present_count, r);
#ifndef __ANDROID__
        const char *shot_dir = getenv("SIMS_SHOT_DIR");
        if (shot_dir && *shot_dir && g_x11_dpy && g_x11_win && g_present_count >= 100) {
            XImage *xi = XGetImage(g_x11_dpy, g_x11_win, 0, 0, 1280, 720, AllPlanes, ZPixmap);
            if (xi) {
                char ppm[512];
                snprintf(ppm, sizeof ppm, "%s/frame_%04u.ppm", shot_dir, g_present_count);
                FILE *pf = fopen(ppm, "wb");
                if (pf) {
                    fprintf(pf, "P6\n1280 720\n255\n");
                    for (int y = 0; y < 720; y++) {
                        for (int x = 0; x < 1280; x++) {
                            unsigned long px = XGetPixel(xi, x, y);
                            uint8_t rgb[3] = { (uint8_t)((px >> 16) & 0xFF), (uint8_t)((px >> 8) & 0xFF), (uint8_t)(px & 0xFF) };
                            fwrite(rgb, 1, 3, pf);
                        }
                    }
                    fclose(pf);
                }
                XDestroyImage(xi);
            }
        }
#endif
    }
    RET(r, 2);
}

/* Track allocation sizes so VK_WHOLE_SIZE maps the exact allocation size. */
#define MAX_ALLOCS 4096
typedef struct { VkDeviceMemory mem; uint64_t size; } VkAllocEntry;
static VkAllocEntry g_allocs[MAX_ALLOCS];
static uint64_t alloc_find_size(VkDeviceMemory mem) {
    for (int i = 0; i < MAX_ALLOCS; i++) if (g_allocs[i].mem == mem) return g_allocs[i].size;
    return 0;
}

/* ---- Memory, Map/Unmap & Sync ---- */
static void vk32_AllocateMemory(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t ai32 = ARG(1), pmem = ARG(3);
    PFN_vkAllocateMemory fn = (PFN_vkAllocateMemory)load_dev_fn(dev, "vkAllocateMemory");
    /* Guest VkMemoryAllocateInfo (32-bit): +0 sType, +4 pNext, +8 allocationSize(8), +16 memoryTypeIndex(4) */
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = rd64g(ai32 + 8);
    ai.memoryTypeIndex = rd32(ai32 + 16);
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkResult r = (fn && dev) ? fn(dev, &ai, NULL, &mem) : VK_ERROR_INITIALIZATION_FAILED;
    if (r != VK_SUCCESS) TM_WARN("[vk32] vkAllocateMemory(sz=%llu type=%u) -> %d", (unsigned long long)ai.allocationSize, ai.memoryTypeIndex, r);
    if (r == VK_SUCCESS && mem) {
        pthread_mutex_lock(&g_vk_mu);
        for (int i = 0; i < MAX_ALLOCS; i++) {
            if (!g_allocs[i].mem) { g_allocs[i].mem = mem; g_allocs[i].size = ai.allocationSize; break; }
        }
        pthread_mutex_unlock(&g_vk_mu);
        if (pmem) wr64g(pmem, (uint64_t)(uintptr_t)mem);
    }
    RET(r, 4);
}

static void vk32_FreeMemory(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkDeviceMemory mem = (VkDeviceMemory)(uintptr_t)ARG64(1);
    uint32_t free_vas[16]; int n_free = 0;
    pthread_mutex_lock(&g_vk_mu);
    for (int i = 0; i < MAX_ALLOCS; i++) {
        if (g_allocs[i].mem == mem) { g_allocs[i].mem = VK_NULL_HANDLE; g_allocs[i].size = 0; break; }
    }
    /* Vulkan allows vkFreeMemory on an implicitly mapped allocation: drop stale shadow maps! */
    for (int i = 0; i < MAX_MAPS; i++) {
        if (g_maps[i].active && g_maps[i].mem == mem) {
            if (n_free < 16) free_vas[n_free++] = g_maps[i].guest_va;
            g_maps[i].active = 0;
            g_maps[i].host_ptr = NULL;
        }
    }
    for (int i = 0; i < g_buf_trk_hi; i++) if (g_buf_trk[i].active && g_buf_trk[i].mem == mem) g_buf_trk[i].mem = VK_NULL_HANDLE;
    for (int i = 0; i < g_img_trk_hi; i++) if (g_img_trk[i].active && g_img_trk[i].mem == mem) g_img_trk[i].mem = VK_NULL_HANDLE;
    pthread_mutex_unlock(&g_vk_mu);
    for (int i = 0; i < n_free; i++) tm_vm_free(free_vas[i], 0, 0x8000);
    PFN_vkFreeMemory fn = (PFN_vkFreeMemory)load_dev_fn(dev, "vkFreeMemory");
    if (fn && dev && mem) fn(dev, mem, NULL);
    RET(0, 4);
}

static void vk32_MapMemory(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkDeviceMemory mem = (VkDeviceMemory)(uintptr_t)ARG64(1);
    uint64_t off = ARG64(3), sz = ARG64(5);
    VkMemoryMapFlags fl = ARG(7); uint32_t ppdata = ARG(8);
    PFN_vkMapMemory fn = (PFN_vkMapMemory)load_dev_fn(dev, "vkMapMemory");
    void *hptr = NULL;
    VkResult r = (fn && dev) ? fn(dev, mem, off, sz, fl, &hptr) : VK_ERROR_INITIALIZATION_FAILED;
    if (r == VK_SUCCESS && hptr && ppdata) {
        uint64_t real_sz = sz;
        if (real_sz == VK_WHOLE_SIZE) {
            pthread_mutex_lock(&g_vk_mu);
            uint64_t asz = alloc_find_size(mem);
            pthread_mutex_unlock(&g_vk_mu);
            real_sz = (asz > off) ? (asz - off) : (4u << 20);
        }
        if (real_sz > (256u << 20)) real_sz = (256u << 20);
        uint32_t gsz = (uint32_t)real_sz;
        uint32_t gva = tm_vm_alloc(0, gsz ? gsz : 4096, 0x3000, 4);
        if (!gva) RET(VK_ERROR_OUT_OF_HOST_MEMORY, 9);
        /* Avoid slow uncached WC GPU memory readback on huge staging slabs (> 1 MiB);
         * explicit readbacks go through vkInvalidateMappedMemoryRanges. */
        if (gsz && gsz <= (1u << 20)) memcpy(G2H(gva), hptr, gsz);
        pthread_mutex_lock(&g_vk_mu);
        for (int i = 0; i < MAX_MAPS; i++) {
            if (!g_maps[i].active) {
                g_maps[i] = (VkMapEntry){ mem, hptr, gva, off, gsz, 1 };
                break;
            }
        }
        pthread_mutex_unlock(&g_vk_mu);
        static int mlog;
        if (mlog < 10) {
            mlog++;
            TM_INFO("[vk32] Map#%d mem=%#llx hptr=%p off=%llu sz=%llu -> gva=%08X (gsz=%u)",
                    mlog, (unsigned long long)mem, hptr, (unsigned long long)off, (unsigned long long)sz, gva, gsz);
        }
        wr32(ppdata, gva);
    }
    RET(r, 9);
}

static void vk32_UnmapMemory(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkDeviceMemory mem = (VkDeviceMemory)(uintptr_t)ARG64(1);
    uint32_t free_vas[16]; int n_free = 0;
    pthread_mutex_lock(&g_vk_mu);
    for (int i = 0; i < MAX_MAPS; i++) {
        if (g_maps[i].active && g_maps[i].mem == mem) {
            map_sync_one(&g_maps[i], 1);
            if (n_free < 16) free_vas[n_free++] = g_maps[i].guest_va;
            g_maps[i].active = 0;
            g_maps[i].host_ptr = NULL;
        }
    }
    pthread_mutex_unlock(&g_vk_mu);
    for (int i = 0; i < n_free; i++) tm_vm_free(free_vas[i], 0, 0x8000);
    PFN_vkUnmapMemory fn = (PFN_vkUnmapMemory)load_dev_fn(dev, "vkUnmapMemory");
    if (fn && dev && mem) fn(dev, mem);
    RET(0, 3);
}

static void vk32_FlushMappedMemoryRanges(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t cnt = ARG(1), arr32 = ARG(2);
    PFN_vkFlushMappedMemoryRanges fn = (PFN_vkFlushMappedMemoryRanges)load_dev_fn(dev, "vkFlushMappedMemoryRanges");
    VkMappedMemoryRange rngs[32];
    if (cnt > 32) cnt = 32;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t r32 = arr32 + i * 32; /* sType(0), pNext(4), memory(8), offset(16), size(24) */
        rngs[i].sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        rngs[i].pNext = NULL;
        rngs[i].memory = (VkDeviceMemory)(uintptr_t)rd64g(r32 + 8);
        rngs[i].offset = rd64g(r32 + 16);
        rngs[i].size = rd64g(r32 + 24);
        maps_sync_to_host(rngs[i].memory);
    }
    RET((fn && dev) ? fn(dev, cnt, rngs) : VK_SUCCESS, 3);
}

static void vk32_InvalidateMappedMemoryRanges(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t cnt = ARG(1), arr32 = ARG(2);
    PFN_vkInvalidateMappedMemoryRanges fn = (PFN_vkInvalidateMappedMemoryRanges)load_dev_fn(dev, "vkInvalidateMappedMemoryRanges");
    VkMappedMemoryRange rngs[32];
    if (cnt > 32) cnt = 32;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t r32 = arr32 + i * 32;
        rngs[i].sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        rngs[i].pNext = NULL;
        rngs[i].memory = (VkDeviceMemory)(uintptr_t)rd64g(r32 + 8);
        rngs[i].offset = rd64g(r32 + 16);
        rngs[i].size = rd64g(r32 + 24);
    }
    VkResult r = (fn && dev) ? fn(dev, cnt, rngs) : VK_SUCCESS;
    for (uint32_t i = 0; i < cnt; i++) {
        for (int j = 0; j < MAX_MAPS; j++)
            if (g_maps[j].active && g_maps[j].mem == rngs[i].memory)
                memcpy(G2H(g_maps[j].guest_va), g_maps[j].host_ptr, (size_t)g_maps[j].size);
    }
    RET(r, 3);
}

/* ---- Shaders, Buffers, Images, Views, Samplers ---- */
static void vk32_CreateShaderModule(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t ci32 = ARG(1), pout = ARG(3);
    PFN_vkCreateShaderModule fn = (PFN_vkCreateShaderModule)load_dev_fn(dev, "vkCreateShaderModule");
    /* VkShaderModuleCreateInfo (20): flags@8, codeSize@12, pCode@16 */
    VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    ci.flags = rd32(ci32 + 8);
    ci.codeSize = rd32(ci32 + 12);
    uint32_t pc = rd32(ci32 + 16);
    ci.pCode = pc ? (const uint32_t *)G2H(pc) : NULL;
    VkShaderModule mod = VK_NULL_HANDLE;
    VkResult r = (fn && dev) ? fn(dev, &ci, NULL, &mod) : VK_ERROR_INITIALIZATION_FAILED;
    if (r == VK_SUCCESS) {
        if (pout) wr64g(pout, (uint64_t)(uintptr_t)mod);
    }
    else TM_WARN("[vk32] vkCreateShaderModule -> %d (codeSize=%zu)", r, ci.codeSize);
    RET(r, 4);
}
static void vk32_DestroyShaderModule(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkShaderModule mod = (VkShaderModule)(uintptr_t)ARG64(1);
    PFN_vkDestroyShaderModule fn = (PFN_vkDestroyShaderModule)load_dev_fn(dev, "vkDestroyShaderModule");
    if (fn && dev && mod) fn(dev, mod, NULL);
    RET(0, 4);
}

static void vk32_CreateBuffer(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t ci32 = ARG(1), pout = ARG(3);
    PFN_vkCreateBuffer fn = (PFN_vkCreateBuffer)load_dev_fn(dev, "vkCreateBuffer");
    /* VkBufferCreateInfo (40): flags@8, size@16, usage@24, sharingMode@28, qfiCnt@32, pQfi@36 */
    VkBufferCreateInfo ci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    ci.flags = rd32(ci32 + 8);
    ci.size = rd64g(ci32 + 16);
    ci.usage = rd32(ci32 + 24);
    ci.sharingMode = (VkSharingMode)rd32(ci32 + 28);
    ci.queueFamilyIndexCount = rd32(ci32 + 32);
    uint32_t pq = rd32(ci32 + 36);
    ci.pQueueFamilyIndices = pq ? (const uint32_t *)G2H(pq) : NULL;
    VkBuffer buf = VK_NULL_HANDLE;
    VkResult r = (fn && dev) ? fn(dev, &ci, NULL, &buf) : VK_ERROR_INITIALIZATION_FAILED;
    if (r == VK_SUCCESS) {
        buf_trk_create(buf, ci.size);
        if (pout) wr64g(pout, (uint64_t)(uintptr_t)buf);
    }
    RET(r, 4);
}
static void vk32_DestroyBuffer(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkBuffer buf = (VkBuffer)(uintptr_t)ARG64(1);
    buf_trk_destroy(buf);
    PFN_vkDestroyBuffer fn = (PFN_vkDestroyBuffer)load_dev_fn(dev, "vkDestroyBuffer");
    if (fn && dev && buf) fn(dev, buf, NULL);
    RET(0, 4);
}
static void vk32_GetBufferMemoryRequirements(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkBuffer buf = (VkBuffer)(uintptr_t)ARG64(1);
    uint32_t pout = ARG(3);
    PFN_vkGetBufferMemoryRequirements fn = (PFN_vkGetBufferMemoryRequirements)load_dev_fn(dev, "vkGetBufferMemoryRequirements");
    if (fn && dev && pout) fn(dev, buf, (VkMemoryRequirements *)G2H(pout));
    RET(0, 4);
}
static void vk32_BindBufferMemory(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkBuffer buf = (VkBuffer)(uintptr_t)ARG64(1);
    VkDeviceMemory mem = (VkDeviceMemory)(uintptr_t)ARG64(3);
    VkDeviceSize off = ARG64(5);
    PFN_vkBindBufferMemory fn = (PFN_vkBindBufferMemory)load_dev_fn(dev, "vkBindBufferMemory");
    VkResult r = (fn && dev) ? fn(dev, buf, mem, off) : VK_ERROR_INITIALIZATION_FAILED;
    if (r == VK_SUCCESS) buf_trk_bind(buf, mem, off);
    if (r != VK_SUCCESS) TM_WARN("[vk32] vkBindBufferMemory -> %d", r);
    RET(r, 7);
}

static void vk32_CreateImage(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t ci32 = ARG(1), pout = ARG(3);
    PFN_vkCreateImage fn = (PFN_vkCreateImage)load_dev_fn(dev, "vkCreateImage");
    /* VkImageCreateInfo (68): flags@8, imageType@12, format@16, extent@20, mipLevels@32,
     * arrayLayers@36, samples@40, tiling@44, usage@48, sharingMode@52, qfiCnt@56, pQfi@60, initialLayout@64 */
    VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ci.flags = rd32(ci32 + 8);
    ci.imageType = (VkImageType)rd32(ci32 + 12);
    ci.format = (VkFormat)rd32(ci32 + 16);
    ci.extent.width = rd32(ci32 + 20);
    ci.extent.height = rd32(ci32 + 24);
    ci.extent.depth = rd32(ci32 + 28);
    ci.mipLevels = rd32(ci32 + 32);
    ci.arrayLayers = rd32(ci32 + 36);
    ci.samples = (VkSampleCountFlagBits)rd32(ci32 + 40);
    ci.tiling = (VkImageTiling)rd32(ci32 + 44);
    ci.usage = rd32(ci32 + 48);
    ci.sharingMode = (VkSharingMode)rd32(ci32 + 52);
    ci.queueFamilyIndexCount = rd32(ci32 + 56);
    uint32_t pq = rd32(ci32 + 60);
    ci.pQueueFamilyIndices = pq ? (const uint32_t *)G2H(pq) : NULL;
    ci.initialLayout = (VkImageLayout)rd32(ci32 + 64);
    VkImage img = VK_NULL_HANDLE;
    VkResult r = (fn && dev) ? fn(dev, &ci, NULL, &img) : VK_ERROR_INITIALIZATION_FAILED;
    if (r == VK_SUCCESS && pout) {
        img_trk_create(img, ci.tiling);
        wr64g(pout, (uint64_t)(uintptr_t)img);
    }
    RET(r, 4);
}
static void vk32_DestroyImage(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkImage img = (VkImage)(uintptr_t)ARG64(1);
    img_trk_destroy(img);
    PFN_vkDestroyImage fn = (PFN_vkDestroyImage)load_dev_fn(dev, "vkDestroyImage");
    if (fn && dev && img) fn(dev, img, NULL);
    RET(0, 4);
}
static void vk32_GetImageMemoryRequirements(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkImage img = (VkImage)(uintptr_t)ARG64(1);
    uint32_t pout = ARG(3);
    PFN_vkGetImageMemoryRequirements fn = (PFN_vkGetImageMemoryRequirements)load_dev_fn(dev, "vkGetImageMemoryRequirements");
    if (fn && dev && pout) {
        VkMemoryRequirements req;
        fn(dev, img, &req);
        img_trk_req(img, req.size);
        memcpy(G2H(pout), &req, sizeof req);
    }
    RET(0, 4);
}
static void vk32_BindImageMemory(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkImage img = (VkImage)(uintptr_t)ARG64(1);
    VkDeviceMemory mem = (VkDeviceMemory)(uintptr_t)ARG64(3);
    VkDeviceSize off = ARG64(5);
    PFN_vkBindImageMemory fn = (PFN_vkBindImageMemory)load_dev_fn(dev, "vkBindImageMemory");
    VkResult r = (fn && dev) ? fn(dev, img, mem, off) : VK_ERROR_INITIALIZATION_FAILED;
    if (r == VK_SUCCESS) img_trk_bind(img, mem, off);
    if (r != VK_SUCCESS) TM_WARN("[vk32] vkBindImageMemory -> %d", r);
    RET(r, 7);
}

static void vk32_CreateImageView(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t ci32 = ARG(1), pout = ARG(3);
    PFN_vkCreateImageView fn = (PFN_vkCreateImageView)load_dev_fn(dev, "vkCreateImageView");
    /* VkImageViewCreateInfo (72): flags@8, image@16, viewType@24, format@28, components@32(16B), subresourceRange@48(20B) */
    VkImageViewCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    ci.flags = rd32(ci32 + 8);
    ci.image = (VkImage)(uintptr_t)rd64g(ci32 + 16);
    ci.viewType = (VkImageViewType)rd32(ci32 + 24);
    ci.format = (VkFormat)rd32(ci32 + 28);
    memcpy(&ci.components, G2H(ci32 + 32), sizeof ci.components);
    memcpy(&ci.subresourceRange, G2H(ci32 + 48), sizeof ci.subresourceRange);
    VkImageView view = VK_NULL_HANDLE;
    VkResult r = (fn && dev) ? fn(dev, &ci, NULL, &view) : VK_ERROR_INITIALIZATION_FAILED;
    if (r == VK_SUCCESS && pout) wr64g(pout, (uint64_t)(uintptr_t)view);
    RET(r, 4);
}
static void vk32_DestroyImageView(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkImageView v = (VkImageView)(uintptr_t)ARG64(1);
    PFN_vkDestroyImageView fn = (PFN_vkDestroyImageView)load_dev_fn(dev, "vkDestroyImageView");
    if (fn && dev && v) fn(dev, v, NULL);
    RET(0, 4);
}

static void vk32_CreateSampler(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t ci32 = ARG(1), pout = ARG(3);
    PFN_vkCreateSampler fn = (PFN_vkCreateSampler)load_dev_fn(dev, "vkCreateSampler");
    /* VkSamplerCreateInfo (72): flags@8, magFilter@12 .. unnormalizedCoordinates@68 (all 32-bit values after pNext!) */
    VkSamplerCreateInfo ci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    ci.flags = rd32(ci32 + 8);
    memcpy(&ci.magFilter, G2H(ci32 + 12), 60);
    VkSampler s = VK_NULL_HANDLE;
    VkResult r = (fn && dev) ? fn(dev, &ci, NULL, &s) : VK_ERROR_INITIALIZATION_FAILED;
    if (r == VK_SUCCESS && pout) wr64g(pout, (uint64_t)(uintptr_t)s);
    RET(r, 4);
}
static void vk32_DestroySampler(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkSampler s = (VkSampler)(uintptr_t)ARG64(1);
    PFN_vkDestroySampler fn = (PFN_vkDestroySampler)load_dev_fn(dev, "vkDestroySampler");
    if (fn && dev && s) fn(dev, s, NULL);
    RET(0, 4);
}

/* ---- Descriptors ---- */
static void vk32_CreateDescriptorSetLayout(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t ci32 = ARG(1), pout = ARG(3);
    PFN_vkCreateDescriptorSetLayout fn = (PFN_vkCreateDescriptorSetLayout)load_dev_fn(dev, "vkCreateDescriptorSetLayout");
    /* VkDescriptorSetLayoutCreateInfo (20): flags@8, bindingCount@12, pBindings@16
     * VkDescriptorSetLayoutBinding (20): binding@0, descriptorType@4, descriptorCount@8, stageFlags@12, pImmutableSamplers@16 */
    uint32_t cnt = rd32(ci32 + 12), pb32 = rd32(ci32 + 16);
    VkDescriptorSetLayoutBinding binds[64];
    if (cnt > 64) cnt = 64;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t b = pb32 + i * 20;
        binds[i].binding = rd32(b + 0);
        binds[i].descriptorType = (VkDescriptorType)rd32(b + 4);
        binds[i].descriptorCount = rd32(b + 8);
        binds[i].stageFlags = rd32(b + 12);
        uint32_t ps = rd32(b + 16);
        binds[i].pImmutableSamplers = ps ? (const VkSampler *)G2H(ps) : NULL;
    }
    VkDescriptorSetLayoutCreateInfo ci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    ci.flags = rd32(ci32 + 8);
    ci.bindingCount = cnt;
    ci.pBindings = cnt ? binds : NULL;
    VkDescriptorSetLayout lay = VK_NULL_HANDLE;
    VkResult r = (fn && dev) ? fn(dev, &ci, NULL, &lay) : VK_ERROR_INITIALIZATION_FAILED;
    if (r == VK_SUCCESS && pout) wr64g(pout, (uint64_t)(uintptr_t)lay);
    RET(r, 4);
}
static void vk32_DestroyDescriptorSetLayout(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkDescriptorSetLayout lay = (VkDescriptorSetLayout)(uintptr_t)ARG64(1);
    PFN_vkDestroyDescriptorSetLayout fn = (PFN_vkDestroyDescriptorSetLayout)load_dev_fn(dev, "vkDestroyDescriptorSetLayout");
    if (fn && dev && lay) fn(dev, lay, NULL);
    RET(0, 4);
}
static void vk32_CreateDescriptorPool(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t ci32 = ARG(1), pout = ARG(3);
    PFN_vkCreateDescriptorPool fn = (PFN_vkCreateDescriptorPool)load_dev_fn(dev, "vkCreateDescriptorPool");
    /* VkDescriptorPoolCreateInfo (24): flags@8, maxSets@12, poolSizeCount@16, pPoolSizes@20 */
    VkDescriptorPoolCreateInfo ci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    ci.flags = rd32(ci32 + 8);
    ci.maxSets = rd32(ci32 + 12);
    ci.poolSizeCount = rd32(ci32 + 16);
    uint32_t ps = rd32(ci32 + 20);
    ci.pPoolSizes = ps ? (const VkDescriptorPoolSize *)G2H(ps) : NULL;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkResult r = (fn && dev) ? fn(dev, &ci, NULL, &pool) : VK_ERROR_INITIALIZATION_FAILED;
    if (r == VK_SUCCESS && pout) wr64g(pout, (uint64_t)(uintptr_t)pool);
    RET(r, 4);
}
static void vk32_DestroyDescriptorPool(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkDescriptorPool pool = (VkDescriptorPool)(uintptr_t)ARG64(1);
    PFN_vkDestroyDescriptorPool fn = (PFN_vkDestroyDescriptorPool)load_dev_fn(dev, "vkDestroyDescriptorPool");
    if (fn && dev && pool) fn(dev, pool, NULL);
    RET(0, 4);
}
static void vk32_AllocateDescriptorSets(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t ai32 = ARG(1), pout = ARG(2);
    PFN_vkAllocateDescriptorSets fn = (PFN_vkAllocateDescriptorSets)load_dev_fn(dev, "vkAllocateDescriptorSets");
    /* VkDescriptorSetAllocateInfo (24): descriptorPool@8, descriptorSetCount@16, pSetLayouts@20 */
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = (VkDescriptorPool)(uintptr_t)rd64g(ai32 + 8);
    ai.descriptorSetCount = rd32(ai32 + 16);
    uint32_t pl = rd32(ai32 + 20);
    ai.pSetLayouts = pl ? (const VkDescriptorSetLayout *)G2H(pl) : NULL;
    VkResult r = (fn && dev && pout) ? fn(dev, &ai, (VkDescriptorSet *)G2H(pout)) : VK_ERROR_INITIALIZATION_FAILED;
    RET(r, 3);
}
static void vk32_FreeDescriptorSets(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkDescriptorPool pool = (VkDescriptorPool)(uintptr_t)ARG64(1);
    uint32_t cnt = ARG(3), ps = ARG(4);
    PFN_vkFreeDescriptorSets fn = (PFN_vkFreeDescriptorSets)load_dev_fn(dev, "vkFreeDescriptorSets");
    RET((fn && dev) ? fn(dev, pool, cnt, ps ? (const VkDescriptorSet *)G2H(ps) : NULL) : VK_SUCCESS, 5);
}
static void vk32_UpdateDescriptorSets(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t wcnt = ARG(1), pw32 = ARG(2), ccnt = ARG(3), pc32 = ARG(4);
    PFN_vkUpdateDescriptorSets fn = (PFN_vkUpdateDescriptorSets)load_dev_fn(dev, "vkUpdateDescriptorSets");
    /* VkWriteDescriptorSet (48): dstSet@8, dstBinding@16, dstArrayElement@20, descriptorCount@24,
     * descriptorType@28, pImageInfo@32, pBufferInfo@36, pTexelBufferView@40 */
    VkWriteDescriptorSet writes[64];
    if (wcnt > 64) wcnt = 64;
    for (uint32_t i = 0; i < wcnt; i++) {
        uint32_t w = pw32 + i * 48;
        memset(&writes[i], 0, sizeof writes[i]);
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = (VkDescriptorSet)(uintptr_t)rd64g(w + 8);
        writes[i].dstBinding = rd32(w + 16);
        writes[i].dstArrayElement = rd32(w + 20);
        writes[i].descriptorCount = rd32(w + 24);
        writes[i].descriptorType = (VkDescriptorType)rd32(w + 28);
        uint32_t pi = rd32(w + 32), pb = rd32(w + 36), pt = rd32(w + 40);
        writes[i].pImageInfo = pi ? (const VkDescriptorImageInfo *)G2H(pi) : NULL;
        writes[i].pBufferInfo = pb ? (const VkDescriptorBufferInfo *)G2H(pb) : NULL;
        writes[i].pTexelBufferView = pt ? (const VkBufferView *)G2H(pt) : NULL;
    }
    VkCopyDescriptorSet copies[32];
    if (ccnt > 32) ccnt = 32;
    for (uint32_t i = 0; i < ccnt; i++) {
        uint32_t c = pc32 + i * 48;
        memset(&copies[i], 0, sizeof copies[i]);
        copies[i].sType = VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET;
        copies[i].srcSet = (VkDescriptorSet)(uintptr_t)rd64g(c + 8);
        copies[i].srcBinding = rd32(c + 16);
        copies[i].srcArrayElement = rd32(c + 20);
        copies[i].dstSet = (VkDescriptorSet)(uintptr_t)rd64g(c + 24);
        copies[i].dstBinding = rd32(c + 32);
        copies[i].dstArrayElement = rd32(c + 36);
        copies[i].descriptorCount = rd32(c + 40);
    }
    if (fn && dev) fn(dev, wcnt, wcnt ? writes : NULL, ccnt, ccnt ? copies : NULL);
    RET(0, 5);
}

/* ---- Pipeline Layouts, Render Passes, Framebuffers, Pipelines ---- */
static void vk32_CreatePipelineLayout(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t ci32 = ARG(1), pout = ARG(3);
    PFN_vkCreatePipelineLayout fn = (PFN_vkCreatePipelineLayout)load_dev_fn(dev, "vkCreatePipelineLayout");
    /* VkPipelineLayoutCreateInfo (28): flags@8, setLayoutCount@12, pSetLayouts@16, pushConstantRangeCount@20, pPushConstantRanges@24 */
    VkPipelineLayoutCreateInfo ci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    ci.flags = rd32(ci32 + 8);
    ci.setLayoutCount = rd32(ci32 + 12);
    uint32_t ps = rd32(ci32 + 16), pp = rd32(ci32 + 24);
    ci.pSetLayouts = ps ? (const VkDescriptorSetLayout *)G2H(ps) : NULL;
    ci.pushConstantRangeCount = rd32(ci32 + 20);
    ci.pPushConstantRanges = pp ? (const VkPushConstantRange *)G2H(pp) : NULL;
    VkPipelineLayout lay = VK_NULL_HANDLE;
    VkResult r = (fn && dev) ? fn(dev, &ci, NULL, &lay) : VK_ERROR_INITIALIZATION_FAILED;
    if (r == VK_SUCCESS && pout) wr64g(pout, (uint64_t)(uintptr_t)lay);
    RET(r, 4);
}
static void vk32_DestroyPipelineLayout(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkPipelineLayout lay = (VkPipelineLayout)(uintptr_t)ARG64(1);
    PFN_vkDestroyPipelineLayout fn = (PFN_vkDestroyPipelineLayout)load_dev_fn(dev, "vkDestroyPipelineLayout");
    if (fn && dev && lay) fn(dev, lay, NULL);
    RET(0, 4);
}

static void vk32_CreateRenderPass(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t ci32 = ARG(1), pout = ARG(3);
    PFN_vkCreateRenderPass fn = (PFN_vkCreateRenderPass)load_dev_fn(dev, "vkCreateRenderPass");
    /* VkRenderPassCreateInfo (36): flags@8, attachmentCount@12, pAttachments@16, subpassCount@20, pSubpasses@24, dependencyCount@28, pDependencies@32
     * VkSubpassDescription (40): flags@0, pipelineBindPoint@4, inputAttachmentCount@8, pInputAttachments@12,
     * colorAttachmentCount@16, pColorAttachments@20, pResolveAttachments@24, pDepthStencilAttachment@28,
     * preserveAttachmentCount@32, pPreserveAttachments@36 */
    uint32_t scnt = rd32(ci32 + 20), psub32 = rd32(ci32 + 24);
    VkSubpassDescription subs[16];
    if (scnt > 16) scnt = 16;
    for (uint32_t i = 0; i < scnt; i++) {
        uint32_t s = psub32 + i * 40;
        memset(&subs[i], 0, sizeof subs[i]);
        subs[i].flags = rd32(s + 0);
        subs[i].pipelineBindPoint = (VkPipelineBindPoint)rd32(s + 4);
        subs[i].inputAttachmentCount = rd32(s + 8);
        uint32_t pi = rd32(s + 12), pc = rd32(s + 20), pr = rd32(s + 24), pd = rd32(s + 28), pp = rd32(s + 36);
        subs[i].pInputAttachments = pi ? (const VkAttachmentReference *)G2H(pi) : NULL;
        subs[i].colorAttachmentCount = rd32(s + 16);
        subs[i].pColorAttachments = pc ? (const VkAttachmentReference *)G2H(pc) : NULL;
        subs[i].pResolveAttachments = pr ? (const VkAttachmentReference *)G2H(pr) : NULL;
        subs[i].pDepthStencilAttachment = pd ? (const VkAttachmentReference *)G2H(pd) : NULL;
        subs[i].preserveAttachmentCount = rd32(s + 32);
        subs[i].pPreserveAttachments = pp ? (const uint32_t *)G2H(pp) : NULL;
    }
    VkRenderPassCreateInfo ci = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    ci.flags = rd32(ci32 + 8);
    ci.attachmentCount = rd32(ci32 + 12);
    uint32_t pa = rd32(ci32 + 16), pdep = rd32(ci32 + 32);
    ci.pAttachments = pa ? (const VkAttachmentDescription *)G2H(pa) : NULL;
    ci.subpassCount = scnt;
    ci.pSubpasses = scnt ? subs : NULL;
    ci.dependencyCount = rd32(ci32 + 28);
    ci.pDependencies = pdep ? (const VkSubpassDependency *)G2H(pdep) : NULL;
    VkRenderPass rp = VK_NULL_HANDLE;
    VkResult r = (fn && dev) ? fn(dev, &ci, NULL, &rp) : VK_ERROR_INITIALIZATION_FAILED;
    if (r == VK_SUCCESS) { if (pout) wr64g(pout, (uint64_t)(uintptr_t)rp); }
    else TM_WARN("[vk32] vkCreateRenderPass -> %d", r);
    RET(r, 4);
}
static void vk32_DestroyRenderPass(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkRenderPass rp = (VkRenderPass)(uintptr_t)ARG64(1);
    PFN_vkDestroyRenderPass fn = (PFN_vkDestroyRenderPass)load_dev_fn(dev, "vkDestroyRenderPass");
    if (fn && dev && rp) fn(dev, rp, NULL);
    RET(0, 4);
}

static void vk32_CreateFramebuffer(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t ci32 = ARG(1), pout = ARG(3);
    PFN_vkCreateFramebuffer fn = (PFN_vkCreateFramebuffer)load_dev_fn(dev, "vkCreateFramebuffer");
    /* VkFramebufferCreateInfo (48): flags@8, renderPass@16, attachmentCount@24, pAttachments@28, width@32, height@36, layers@40 */
    VkFramebufferCreateInfo ci = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
    ci.flags = rd32(ci32 + 8);
    ci.renderPass = (VkRenderPass)(uintptr_t)rd64g(ci32 + 16);
    ci.attachmentCount = rd32(ci32 + 24);
    uint32_t pa = rd32(ci32 + 28);
    ci.pAttachments = pa ? (const VkImageView *)G2H(pa) : NULL;
    ci.width = rd32(ci32 + 32);
    ci.height = rd32(ci32 + 36);
    ci.layers = rd32(ci32 + 40);
    VkFramebuffer fb = VK_NULL_HANDLE;
    VkResult r = (fn && dev) ? fn(dev, &ci, NULL, &fb) : VK_ERROR_INITIALIZATION_FAILED;
    if (r == VK_SUCCESS) { if (pout) wr64g(pout, (uint64_t)(uintptr_t)fb); }
    else TM_WARN("[vk32] vkCreateFramebuffer -> %d", r);
    RET(r, 4);
}
static void vk32_DestroyFramebuffer(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkFramebuffer fb = (VkFramebuffer)(uintptr_t)ARG64(1);
    PFN_vkDestroyFramebuffer fn = (PFN_vkDestroyFramebuffer)load_dev_fn(dev, "vkDestroyFramebuffer");
    if (fn && dev && fb) fn(dev, fb, NULL);
    RET(0, 4);
}

static void convert_shader_stage(uint32_t s32, VkPipelineShaderStageCreateInfo *out, VkSpecializationInfo *spec_out, VkSpecializationMapEntry *entries_out) {
    /* VkPipelineShaderStageCreateInfo (32): flags@8, stage@12, module@16, pName@24, pSpecializationInfo@28 */
    memset(out, 0, sizeof *out);
    out->sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    out->flags = rd32(s32 + 8);
    out->stage = (VkShaderStageFlagBits)rd32(s32 + 12);
    out->module = (VkShaderModule)(uintptr_t)rd64g(s32 + 16);
    uint32_t pn = rd32(s32 + 24), ps = rd32(s32 + 28);
    out->pName = pn ? (const char *)G2H(pn) : "main";
    if (ps) {
        /* VkSpecializationInfo (16): mapEntryCount@0, pMapEntries@4, dataSize@8, pData@12
         * VkSpecializationMapEntry on 32-bit is 12B (constantID@0, offset@4, size@8), 16B on 64-bit! */
        uint32_t n = rd32(ps + 0);
        if (n > 32) n = 32;
        uint32_t pe = rd32(ps + 4), pd = rd32(ps + 12);
        for (uint32_t i = 0; i < n && pe; i++) {
            entries_out[i].constantID = rd32(pe + i * 12 + 0);
            entries_out[i].offset     = rd32(pe + i * 12 + 4);
            entries_out[i].size       = rd32(pe + i * 12 + 8);
        }
        spec_out->mapEntryCount = n;
        spec_out->pMapEntries = n ? entries_out : NULL;
        spec_out->dataSize = rd32(ps + 8);
        spec_out->pData = pd ? G2H(pd) : NULL;
        out->pSpecializationInfo = spec_out;
    }
}

static void vk32_CreateGraphicsPipelines(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkPipelineCache cache = (VkPipelineCache)(uintptr_t)ARG64(1);
    uint32_t cnt = ARG(3), arr32 = ARG(4), pout = ARG(6);
    PFN_vkCreateGraphicsPipelines fn = (PFN_vkCreateGraphicsPipelines)load_dev_fn(dev, "vkCreateGraphicsPipelines");
    if (!fn || !dev || !cnt || !arr32 || !pout) RET(VK_ERROR_INITIALIZATION_FAILED, 7);
    VkResult last_r = VK_SUCCESS;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t g = arr32 + i * 96;
        VkGraphicsPipelineCreateInfo ci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
        ci.flags = rd32(g + 8);
        uint32_t scnt = rd32(g + 12), ps32 = rd32(g + 16);
        VkPipelineShaderStageCreateInfo stages[8];
        VkSpecializationInfo specs[8];
        VkSpecializationMapEntry spec_entries[8][32];
        if (scnt > 8) scnt = 8;
        for (uint32_t j = 0; j < scnt; j++) convert_shader_stage(ps32 + j * 32, &stages[j], &specs[j], spec_entries[j]);
        ci.stageCount = scnt;
        ci.pStages = scnt ? stages : NULL;

        VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        uint32_t pvi = rd32(g + 20);
        if (pvi) {
            vi.flags = rd32(pvi + 8);
            vi.vertexBindingDescriptionCount = rd32(pvi + 12);
            uint32_t pb = rd32(pvi + 16), pa = rd32(pvi + 24);
            vi.pVertexBindingDescriptions = pb ? (const VkVertexInputBindingDescription *)G2H(pb) : NULL;
            vi.vertexAttributeDescriptionCount = rd32(pvi + 20);
            vi.pVertexAttributeDescriptions = pa ? (const VkVertexInputAttributeDescription *)G2H(pa) : NULL;
            ci.pVertexInputState = &vi;
        }
        VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
        uint32_t pia = rd32(g + 24);
        if (pia) {
            ia.flags = rd32(pia + 8);
            ia.topology = (VkPrimitiveTopology)rd32(pia + 12);
            ia.primitiveRestartEnable = rd32(pia + 16);
            ci.pInputAssemblyState = &ia;
        }
        VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
        uint32_t pvp = rd32(g + 32);
        if (pvp) {
            vp.flags = rd32(pvp + 8);
            vp.viewportCount = rd32(pvp + 12);
            uint32_t pvs = rd32(pvp + 16), pss = rd32(pvp + 24);
            vp.pViewports = pvs ? (const VkViewport *)G2H(pvs) : NULL;
            vp.scissorCount = rd32(pvp + 20);
            vp.pScissors = pss ? (const VkRect2D *)G2H(pss) : NULL;
            ci.pViewportState = &vp;
        }
        VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
        uint32_t prs = rd32(g + 36);
        if (prs) {
            rs.flags = rd32(prs + 8);
            memcpy(&rs.depthClampEnable, G2H(prs + 12), 40);
            ci.pRasterizationState = &rs;
        }
        VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
        uint32_t pms = rd32(g + 40);
        if (pms) {
            ms.flags = rd32(pms + 8);
            ms.rasterizationSamples = (VkSampleCountFlagBits)rd32(pms + 12);
            ms.sampleShadingEnable = rd32(pms + 16);
            memcpy(&ms.minSampleShading, G2H(pms + 20), 4);
            uint32_t psm = rd32(pms + 24);
            ms.pSampleMask = psm ? (const VkSampleMask *)G2H(psm) : NULL;
            ms.alphaToCoverageEnable = rd32(pms + 28);
            ms.alphaToOneEnable = rd32(pms + 32);
            ci.pMultisampleState = &ms;
        }
        VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
        uint32_t pds = rd32(g + 44);
        if (pds) {
            ds.flags = rd32(pds + 8);
            memcpy(&ds.depthTestEnable, G2H(pds + 12), 84);
            ci.pDepthStencilState = &ds;
        }
        VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
        uint32_t pcb = rd32(g + 48);
        if (pcb) {
            cb.flags = rd32(pcb + 8);
            cb.logicOpEnable = rd32(pcb + 12);
            cb.logicOp = (VkLogicOp)rd32(pcb + 16);
            cb.attachmentCount = rd32(pcb + 20);
            uint32_t pa = rd32(pcb + 24);
            cb.pAttachments = pa ? (const VkPipelineColorBlendAttachmentState *)G2H(pa) : NULL;
            memcpy(cb.blendConstants, G2H(pcb + 28), 16);
            ci.pColorBlendState = &cb;
        }
        VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
        uint32_t pdy = rd32(g + 52);
        if (pdy) {
            dy.flags = rd32(pdy + 8);
            dy.dynamicStateCount = rd32(pdy + 12);
            uint32_t pd = rd32(pdy + 16);
            dy.pDynamicStates = pd ? (const VkDynamicState *)G2H(pd) : NULL;
            ci.pDynamicState = &dy;
        }
        ci.layout = (VkPipelineLayout)(uintptr_t)rd64g(g + 56);
        ci.renderPass = (VkRenderPass)(uintptr_t)rd64g(g + 64);
        ci.subpass = rd32(g + 72);
        ci.basePipelineHandle = (VkPipeline)(uintptr_t)rd64g(g + 80);
        ci.basePipelineIndex = (int32_t)rd32(g + 88);
        VkPipeline pipe = VK_NULL_HANDLE;
        VkResult r = fn(dev, cache, 1, &ci, NULL, &pipe);
        if (r != VK_SUCCESS) { last_r = r; TM_WARN("[vk32] vkCreateGraphicsPipelines -> %d", r); }
        wr64g(pout + i * 8, (uint64_t)(uintptr_t)pipe);
    }
    RET(last_r, 7);
}

static void vk32_CreateComputePipelines(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkPipelineCache cache = (VkPipelineCache)(uintptr_t)ARG64(1);
    uint32_t cnt = ARG(3), arr32 = ARG(4), pout = ARG(6);
    PFN_vkCreateComputePipelines fn = (PFN_vkCreateComputePipelines)load_dev_fn(dev, "vkCreateComputePipelines");
    if (!fn || !dev || !cnt || !arr32 || !pout) RET(VK_ERROR_INITIALIZATION_FAILED, 7);
    VkResult last_r = VK_SUCCESS;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t c = arr32 + i * 72;
        VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
        VkSpecializationInfo spec;
        VkSpecializationMapEntry spec_entries[32];
        ci.flags = rd32(c + 8);
        convert_shader_stage(c + 16, &ci.stage, &spec, spec_entries);
        ci.layout = (VkPipelineLayout)(uintptr_t)rd64g(c + 48);
        ci.basePipelineHandle = (VkPipeline)(uintptr_t)rd64g(c + 56);
        ci.basePipelineIndex = (int32_t)rd32(c + 64);
        VkPipeline pipe = VK_NULL_HANDLE;
        VkResult r = fn(dev, cache, 1, &ci, NULL, &pipe);
        if (r != VK_SUCCESS) { last_r = r; TM_WARN("[vk32] vkCreateComputePipelines -> %d", r); }
        wr64g(pout + i * 8, (uint64_t)(uintptr_t)pipe);
    }
    RET(last_r, 7);
}
static void vk32_DestroyPipeline(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkPipeline p = (VkPipeline)(uintptr_t)ARG64(1);
    PFN_vkDestroyPipeline fn = (PFN_vkDestroyPipeline)load_dev_fn(dev, "vkDestroyPipeline");
    if (fn && dev && p) fn(dev, p, NULL);
    RET(0, 4);
}

/* ---- Command Pools, Buffers, Fences, Semaphores, QueueSubmit ---- */
static void vk32_CreateCommandPool(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t ci32 = ARG(1), pout = ARG(3);
    PFN_vkCreateCommandPool fn = (PFN_vkCreateCommandPool)load_dev_fn(dev, "vkCreateCommandPool");
    /* VkCommandPoolCreateInfo (16): flags@8, queueFamilyIndex@12 */
    VkCommandPoolCreateInfo ci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    ci.flags = rd32(ci32 + 8);
    ci.queueFamilyIndex = rd32(ci32 + 12);
    VkCommandPool pool = VK_NULL_HANDLE;
    VkResult r = (fn && dev) ? fn(dev, &ci, NULL, &pool) : VK_ERROR_INITIALIZATION_FAILED;
    if (r == VK_SUCCESS && pout) wr64g(pout, (uint64_t)(uintptr_t)pool);
    RET(r, 4);
}
static void vk32_DestroyCommandPool(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkCommandPool pool = (VkCommandPool)(uintptr_t)ARG64(1);
    PFN_vkDestroyCommandPool fn = (PFN_vkDestroyCommandPool)load_dev_fn(dev, "vkDestroyCommandPool");
    if (fn && dev && pool) fn(dev, pool, NULL);
    RET(0, 4);
}
static void vk32_ResetCommandPool(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkCommandPool pool = (VkCommandPool)(uintptr_t)ARG64(1);
    VkCommandPoolResetFlags fl = ARG(3);
    PFN_vkResetCommandPool fn = (PFN_vkResetCommandPool)load_dev_fn(dev, "vkResetCommandPool");
    RET((fn && dev) ? fn(dev, pool, fl) : VK_SUCCESS, 4);
}
static void vk32_AllocateCommandBuffers(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t ai32 = ARG(1), pout = ARG(2);
    PFN_vkAllocateCommandBuffers fn = (PFN_vkAllocateCommandBuffers)load_dev_fn(dev, "vkAllocateCommandBuffers");
    /* VkCommandBufferAllocateInfo (24): commandPool@8, level@16, commandBufferCount@20 */
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    ai.commandPool = (VkCommandPool)(uintptr_t)rd64g(ai32 + 8);
    ai.level = (VkCommandBufferLevel)rd32(ai32 + 16);
    ai.commandBufferCount = rd32(ai32 + 20);
    VkCommandBuffer cbs[64];
    uint32_t n = ai.commandBufferCount > 64 ? 64 : ai.commandBufferCount;
    ai.commandBufferCount = n;
    VkResult r = (fn && dev) ? fn(dev, &ai, cbs) : VK_ERROR_INITIALIZATION_FAILED;
    if (r == VK_SUCCESS && pout) {
        for (uint32_t i = 0; i < n; i++) wr32(pout + i * 4, dh_wrap(cbs[i]));
    }
    RET(r, 3);
}
static void vk32_FreeCommandBuffers(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkCommandPool pool = (VkCommandPool)(uintptr_t)ARG64(1);
    uint32_t cnt = ARG(3), pcbs = ARG(4);
    PFN_vkFreeCommandBuffers fn = (PFN_vkFreeCommandBuffers)load_dev_fn(dev, "vkFreeCommandBuffers");
    VkCommandBuffer cbs[64];
    if (cnt > 64) cnt = 64;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t g = rd32(pcbs + i * 4);
        cbs[i] = (VkCommandBuffer)dh_unwrap(g);
        dh_free(g);
    }
    if (fn && dev && cnt) fn(dev, pool, cnt, cbs);
    RET(0, 5);
}

static void vk32_CreateFence(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t ci32 = ARG(1), pout = ARG(3);
    PFN_vkCreateFence fn = (PFN_vkCreateFence)load_dev_fn(dev, "vkCreateFence");
    VkFenceCreateInfo ci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    ci.flags = ci32 ? rd32(ci32 + 8) : 0;
    VkFence f = VK_NULL_HANDLE;
    VkResult r = (fn && dev) ? fn(dev, &ci, NULL, &f) : VK_ERROR_INITIALIZATION_FAILED;
    if (r == VK_SUCCESS && pout) wr64g(pout, (uint64_t)(uintptr_t)f);
    RET(r, 4);
}
static void vk32_DestroyFence(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkFence f = (VkFence)(uintptr_t)ARG64(1);
    PFN_vkDestroyFence fn = (PFN_vkDestroyFence)load_dev_fn(dev, "vkDestroyFence");
    if (fn && dev && f) fn(dev, f, NULL);
    RET(0, 4);
}
static void vk32_ResetFences(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t cnt = ARG(1), pf = ARG(2);
    PFN_vkResetFences fn = (PFN_vkResetFences)load_dev_fn(dev, "vkResetFences");
    RET((fn && dev) ? fn(dev, cnt, pf ? (const VkFence *)G2H(pf) : NULL) : VK_SUCCESS, 3);
}
static void vk32_WaitForFences(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t cnt = ARG(1), pf = ARG(2), all = ARG(3);
    uint64_t timeout = ARG64(4);
    PFN_vkWaitForFences fn = (PFN_vkWaitForFences)load_dev_fn(dev, "vkWaitForFences");
    TM_BLOCKING_BEGIN();
    VkResult r = (fn && dev) ? fn(dev, cnt, pf ? (const VkFence *)G2H(pf) : NULL, all, timeout) : VK_SUCCESS;
    TM_BLOCKING_END();
    RET(r, 6);
}
static void vk32_GetFenceStatus(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkFence f = (VkFence)(uintptr_t)ARG64(1);
    PFN_vkGetFenceStatus fn = (PFN_vkGetFenceStatus)load_dev_fn(dev, "vkGetFenceStatus");
    RET((fn && dev) ? fn(dev, f) : VK_SUCCESS, 3);
}
static void vk32_CreateSemaphore(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    uint32_t ci32 = ARG(1), pout = ARG(3);
    PFN_vkCreateSemaphore fn = (PFN_vkCreateSemaphore)load_dev_fn(dev, "vkCreateSemaphore");
    VkSemaphoreCreateInfo ci = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    ci.flags = ci32 ? rd32(ci32 + 8) : 0;
    VkSemaphore s = VK_NULL_HANDLE;
    VkResult r = (fn && dev) ? fn(dev, &ci, NULL, &s) : VK_ERROR_INITIALIZATION_FAILED;
    if (r == VK_SUCCESS && pout) wr64g(pout, (uint64_t)(uintptr_t)s);
    RET(r, 4);
}
static void vk32_DestroySemaphore(void) {
    VkDevice dev = (VkDevice)dh_unwrap(ARG(0));
    VkSemaphore s = (VkSemaphore)(uintptr_t)ARG64(1);
    PFN_vkDestroySemaphore fn = (PFN_vkDestroySemaphore)load_dev_fn(dev, "vkDestroySemaphore");
    if (fn && dev && s) fn(dev, s, NULL);
    RET(0, 4);
}

static void vk32_QueueSubmit(void) {
    VkQueue q = (VkQueue)dh_unwrap(ARG(0));
    uint32_t cnt = ARG(1), arr32 = ARG(2);
    VkFence fence = (VkFence)(uintptr_t)ARG64(3);
    PFN_vkQueueSubmit fn = (PFN_vkQueueSubmit)load_dev_fn(g_dev, "vkQueueSubmit");
    maps_sync_to_host(VK_NULL_HANDLE);
    /* VkSubmitInfo (36): waitSemCnt@8, pWaitSems@12, pWaitDstStageMask@16,
     * cmdBufCnt@20, pCmdBufs@24, sigSemCnt@28, pSigSems@32 */
    VkSubmitInfo subs[16];
    VkCommandBuffer cbs[16][32];
    if (cnt > 16) cnt = 16;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t s = arr32 + i * 36;
        memset(&subs[i], 0, sizeof subs[i]);
        subs[i].sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        subs[i].waitSemaphoreCount = rd32(s + 8);
        uint32_t pws = rd32(s + 12), pwm = rd32(s + 16), pcb = rd32(s + 24), pss = rd32(s + 32);
        subs[i].pWaitSemaphores = pws ? (const VkSemaphore *)G2H(pws) : NULL;
        subs[i].pWaitDstStageMask = pwm ? (const VkPipelineStageFlags *)G2H(pwm) : NULL;
        uint32_t cbcnt = rd32(s + 20);
        if (cbcnt > 32) cbcnt = 32;
        for (uint32_t j = 0; j < cbcnt; j++) cbs[i][j] = (VkCommandBuffer)dh_unwrap(rd32(pcb + j * 4));
        subs[i].commandBufferCount = cbcnt;
        subs[i].pCommandBuffers = cbcnt ? cbs[i] : NULL;
        subs[i].signalSemaphoreCount = rd32(s + 28);
        subs[i].pSignalSemaphores = pss ? (const VkSemaphore *)G2H(pss) : NULL;
    }
    TM_BLOCKING_BEGIN();
    VkResult r = (fn && q) ? fn(q, cnt, cnt ? subs : NULL, fence) : VK_ERROR_INITIALIZATION_FAILED;
    TM_BLOCKING_END();
    if (r != VK_SUCCESS) TM_WARN("[vk32] vkQueueSubmit -> %d", r);
    RET(r, 5);
}

/* ---- Command Buffer Recording (vkBeginCommandBuffer / vkCmd*) ---- */
static void vk32_BeginCommandBuffer(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    uint32_t bi32 = ARG(1);
    PFN_vkBeginCommandBuffer fn = (PFN_vkBeginCommandBuffer)load_dev_fn(g_dev, "vkBeginCommandBuffer");
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    VkCommandBufferInheritanceInfo inh = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO };
    if (bi32) {
        bi.flags = rd32(bi32 + 8);
        uint32_t pinh = rd32(bi32 + 12);
        if (pinh) {
            inh.renderPass = (VkRenderPass)(uintptr_t)rd64g(pinh + 8);
            inh.subpass = rd32(pinh + 16);
            inh.framebuffer = (VkFramebuffer)(uintptr_t)rd64g(pinh + 24);
            inh.occlusionQueryEnable = rd32(pinh + 32);
            inh.queryFlags = rd32(pinh + 36);
            inh.pipelineStatistics = rd32(pinh + 40);
            bi.pInheritanceInfo = &inh;
        }
    }
    RET((fn && cb) ? fn(cb, &bi) : VK_ERROR_INITIALIZATION_FAILED, 2);
}
static void vk32_EndCommandBuffer(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    PFN_vkEndCommandBuffer fn = (PFN_vkEndCommandBuffer)load_dev_fn(g_dev, "vkEndCommandBuffer");
    RET((fn && cb) ? fn(cb) : VK_SUCCESS, 1);
}
static void vk32_ResetCommandBuffer(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    PFN_vkResetCommandBuffer fn = (PFN_vkResetCommandBuffer)load_dev_fn(g_dev, "vkResetCommandBuffer");
    RET((fn && cb) ? fn(cb, ARG(1)) : VK_SUCCESS, 2);
}
static void vk32_CmdBeginRenderPass(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    uint32_t bi32 = ARG(1); VkSubpassContents cont = (VkSubpassContents)ARG(2);
    PFN_vkCmdBeginRenderPass fn = (PFN_vkCmdBeginRenderPass)load_dev_fn(g_dev, "vkCmdBeginRenderPass");
    /* VkRenderPassBeginInfo (48): renderPass@8, framebuffer@16, renderArea@24(16B), clearValueCount@40, pClearValues@44 */
    VkRenderPassBeginInfo bi = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    bi.renderPass = (VkRenderPass)(uintptr_t)rd64g(bi32 + 8);
    bi.framebuffer = (VkFramebuffer)(uintptr_t)rd64g(bi32 + 16);
    memcpy(&bi.renderArea, G2H(bi32 + 24), sizeof bi.renderArea);
    bi.clearValueCount = rd32(bi32 + 40);
    uint32_t pc = rd32(bi32 + 44);
    bi.pClearValues = pc ? (const VkClearValue *)G2H(pc) : NULL;
    if (fn && cb) fn(cb, &bi, cont);
    RET(0, 3);
}
static void vk32_CmdEndRenderPass(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    PFN_vkCmdEndRenderPass fn = (PFN_vkCmdEndRenderPass)load_dev_fn(g_dev, "vkCmdEndRenderPass");
    if (fn && cb) fn(cb);
    RET(0, 1);
}
static void vk32_CmdNextSubpass(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    PFN_vkCmdNextSubpass fn = (PFN_vkCmdNextSubpass)load_dev_fn(g_dev, "vkCmdNextSubpass");
    if (fn && cb) fn(cb, (VkSubpassContents)ARG(1));
    RET(0, 2);
}
static void vk32_CmdBindPipeline(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    VkPipelineBindPoint bp = (VkPipelineBindPoint)ARG(1);
    VkPipeline pipe = (VkPipeline)(uintptr_t)ARG64(2);
    PFN_vkCmdBindPipeline fn = (PFN_vkCmdBindPipeline)load_dev_fn(g_dev, "vkCmdBindPipeline");
    if (fn && cb) fn(cb, bp, pipe);
    RET(0, 4);
}
static void vk32_CmdBindDescriptorSets(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    VkPipelineBindPoint bp = (VkPipelineBindPoint)ARG(1);
    VkPipelineLayout lay = (VkPipelineLayout)(uintptr_t)ARG64(2);
    uint32_t first = ARG(4), cnt = ARG(5), pds = ARG(6), dcnt = ARG(7), pdyn = ARG(8);
    PFN_vkCmdBindDescriptorSets fn = (PFN_vkCmdBindDescriptorSets)load_dev_fn(g_dev, "vkCmdBindDescriptorSets");
    if (fn && cb) fn(cb, bp, lay, first, cnt, pds ? (const VkDescriptorSet *)G2H(pds) : NULL,
                     dcnt, pdyn ? (const uint32_t *)G2H(pdyn) : NULL);
    RET(0, 9);
}
static void vk32_CmdBindVertexBuffers(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    uint32_t first = ARG(1), cnt = ARG(2), pb = ARG(3), po = ARG(4);
    PFN_vkCmdBindVertexBuffers fn = (PFN_vkCmdBindVertexBuffers)load_dev_fn(g_dev, "vkCmdBindVertexBuffers");
    if (fn && cb) fn(cb, first, cnt, pb ? (const VkBuffer *)G2H(pb) : NULL, po ? (const VkDeviceSize *)G2H(po) : NULL);
    RET(0, 5);
}
static void vk32_CmdBindIndexBuffer(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    VkBuffer buf = (VkBuffer)(uintptr_t)ARG64(1);
    VkDeviceSize off = ARG64(3);
    VkIndexType it = (VkIndexType)ARG(5);
    PFN_vkCmdBindIndexBuffer fn = (PFN_vkCmdBindIndexBuffer)load_dev_fn(g_dev, "vkCmdBindIndexBuffer");
    if (fn && cb) fn(cb, buf, off, it);
    RET(0, 6);
}
static void vk32_CmdSetViewport(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    PFN_vkCmdSetViewport fn = (PFN_vkCmdSetViewport)load_dev_fn(g_dev, "vkCmdSetViewport");
    if (fn && cb && ARG(3)) fn(cb, ARG(1), ARG(2), (const VkViewport *)G2H(ARG(3)));
    RET(0, 4);
}
static void vk32_CmdSetScissor(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    PFN_vkCmdSetScissor fn = (PFN_vkCmdSetScissor)load_dev_fn(g_dev, "vkCmdSetScissor");
    if (fn && cb && ARG(3)) fn(cb, ARG(1), ARG(2), (const VkRect2D *)G2H(ARG(3)));
    RET(0, 4);
}
static void vk32_CmdPushConstants(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    VkPipelineLayout lay = (VkPipelineLayout)(uintptr_t)ARG64(1);
    PFN_vkCmdPushConstants fn = (PFN_vkCmdPushConstants)load_dev_fn(g_dev, "vkCmdPushConstants");
    if (fn && cb && ARG(6)) fn(cb, lay, ARG(3), ARG(4), ARG(5), G2H(ARG(6)));
    RET(0, 7);
}
static void vk32_CmdDraw(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    PFN_vkCmdDraw fn = (PFN_vkCmdDraw)load_dev_fn(g_dev, "vkCmdDraw");
    if (fn && cb) fn(cb, ARG(1), ARG(2), ARG(3), ARG(4));
    RET(0, 5);
}
static void vk32_CmdDrawIndexed(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    PFN_vkCmdDrawIndexed fn = (PFN_vkCmdDrawIndexed)load_dev_fn(g_dev, "vkCmdDrawIndexed");
    if (fn && cb) fn(cb, ARG(1), ARG(2), ARG(3), (int32_t)ARG(4), ARG(5));
    RET(0, 6);
}
static void vk32_CmdDispatch(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    PFN_vkCmdDispatch fn = (PFN_vkCmdDispatch)load_dev_fn(g_dev, "vkCmdDispatch");
    if (fn && cb) fn(cb, ARG(1), ARG(2), ARG(3));
    RET(0, 4);
}
static void vk32_CmdCopyBuffer(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    VkBuffer src = (VkBuffer)(uintptr_t)ARG64(1), dst = (VkBuffer)(uintptr_t)ARG64(3);
    PFN_vkCmdCopyBuffer fn = (PFN_vkCmdCopyBuffer)load_dev_fn(g_dev, "vkCmdCopyBuffer");
    if (fn && cb && ARG(6)) fn(cb, src, dst, ARG(5), (const VkBufferCopy *)G2H(ARG(6)));
    RET(0, 7);
}
static void vk32_CmdCopyImage(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    VkImage src = (VkImage)(uintptr_t)ARG64(1); VkImageLayout slay = (VkImageLayout)ARG(3);
    VkImage dst = (VkImage)(uintptr_t)ARG64(4); VkImageLayout dlay = (VkImageLayout)ARG(6);
    PFN_vkCmdCopyImage fn = (PFN_vkCmdCopyImage)load_dev_fn(g_dev, "vkCmdCopyImage");
    if (fn && cb && ARG(8)) fn(cb, src, slay, dst, dlay, ARG(7), (const VkImageCopy *)G2H(ARG(8)));
    RET(0, 9);
}
static void vk32_CmdCopyBufferToImage(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    VkBuffer src = (VkBuffer)(uintptr_t)ARG64(1);
    VkImage dst = (VkImage)(uintptr_t)ARG64(3); VkImageLayout dlay = (VkImageLayout)ARG(5);
    PFN_vkCmdCopyBufferToImage fn = (PFN_vkCmdCopyBufferToImage)load_dev_fn(g_dev, "vkCmdCopyBufferToImage");
    if (fn && cb && ARG(7)) fn(cb, src, dst, dlay, ARG(6), (const VkBufferImageCopy *)G2H(ARG(7)));
    RET(0, 8);
}
static void vk32_CmdCopyImageToBuffer(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    VkImage src = (VkImage)(uintptr_t)ARG64(1); VkImageLayout slay = (VkImageLayout)ARG(3);
    VkBuffer dst = (VkBuffer)(uintptr_t)ARG64(4);
    PFN_vkCmdCopyImageToBuffer fn = (PFN_vkCmdCopyImageToBuffer)load_dev_fn(g_dev, "vkCmdCopyImageToBuffer");
    if (fn && cb && ARG(7)) fn(cb, src, slay, dst, ARG(6), (const VkBufferImageCopy *)G2H(ARG(7)));
    RET(0, 8);
}
static void vk32_CmdBlitImage(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    VkImage src = (VkImage)(uintptr_t)ARG64(1); VkImageLayout slay = (VkImageLayout)ARG(3);
    VkImage dst = (VkImage)(uintptr_t)ARG64(4); VkImageLayout dlay = (VkImageLayout)ARG(6);
    PFN_vkCmdBlitImage fn = (PFN_vkCmdBlitImage)load_dev_fn(g_dev, "vkCmdBlitImage");
    if (fn && cb && ARG(8)) fn(cb, src, slay, dst, dlay, ARG(7), (const VkImageBlit *)G2H(ARG(8)), (VkFilter)ARG(9));
    RET(0, 10);
}
static void vk32_CmdClearColorImage(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    VkImage img = (VkImage)(uintptr_t)ARG64(1); VkImageLayout lay = (VkImageLayout)ARG(3);
    PFN_vkCmdClearColorImage fn = (PFN_vkCmdClearColorImage)load_dev_fn(g_dev, "vkCmdClearColorImage");
    if (fn && cb && ARG(4) && ARG(6))
        fn(cb, img, lay, (const VkClearColorValue *)G2H(ARG(4)), ARG(5), (const VkImageSubresourceRange *)G2H(ARG(6)));
    RET(0, 7);
}
static void vk32_CmdClearDepthStencilImage(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    VkImage img = (VkImage)(uintptr_t)ARG64(1); VkImageLayout lay = (VkImageLayout)ARG(3);
    PFN_vkCmdClearDepthStencilImage fn = (PFN_vkCmdClearDepthStencilImage)load_dev_fn(g_dev, "vkCmdClearDepthStencilImage");
    if (fn && cb && ARG(4) && ARG(6)) fn(cb, img, lay, (const VkClearDepthStencilValue *)G2H(ARG(4)), ARG(5), (const VkImageSubresourceRange *)G2H(ARG(6)));
    RET(0, 7);
}
static void vk32_CmdClearAttachments(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    PFN_vkCmdClearAttachments fn = (PFN_vkCmdClearAttachments)load_dev_fn(g_dev, "vkCmdClearAttachments");
    if (fn && cb && ARG(2) && ARG(4)) fn(cb, ARG(1), (const VkClearAttachment *)G2H(ARG(2)), ARG(3), (const VkClearRect *)G2H(ARG(4)));
    RET(0, 5);
}
static void vk32_CmdPipelineBarrier(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    VkPipelineStageFlags srcS = ARG(1), dstS = ARG(2); VkDependencyFlags dep = ARG(3);
    uint32_t mbc = ARG(4), pmb32 = ARG(5), bmc = ARG(6), pbm32 = ARG(7), imc = ARG(8), pim32 = ARG(9);
    PFN_vkCmdPipelineBarrier fn = (PFN_vkCmdPipelineBarrier)load_dev_fn(g_dev, "vkCmdPipelineBarrier");
    VkMemoryBarrier mbs[16];
    VkBufferMemoryBarrier bmbs[16];
    VkImageMemoryBarrier imbs[16];
    if (mbc > 16) mbc = 16;
    for (uint32_t i = 0; i < mbc; i++) {
        uint32_t b = pmb32 + i * 16;
        mbs[i] = (VkMemoryBarrier){ VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, rd32(b + 8), rd32(b + 12) };
    }
    if (bmc > 16) bmc = 16;
    for (uint32_t i = 0; i < bmc; i++) {
        uint32_t b = pbm32 + i * 48;
        bmbs[i] = (VkBufferMemoryBarrier){
            VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, NULL,
            rd32(b + 8), rd32(b + 12), rd32(b + 16), rd32(b + 20),
            (VkBuffer)(uintptr_t)rd64g(b + 24), rd64g(b + 32), rd64g(b + 40)
        };
    }
    if (imc > 16) imc = 16;
    for (uint32_t i = 0; i < imc; i++) {
        uint32_t b = pim32 + i * 64;
        memset(&imbs[i], 0, sizeof imbs[i]);
        imbs[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        imbs[i].srcAccessMask = rd32(b + 8);
        imbs[i].dstAccessMask = rd32(b + 12);
        imbs[i].oldLayout = (VkImageLayout)rd32(b + 16);
        imbs[i].newLayout = (VkImageLayout)rd32(b + 20);
        imbs[i].srcQueueFamilyIndex = rd32(b + 24);
        imbs[i].dstQueueFamilyIndex = rd32(b + 28);
        imbs[i].image = (VkImage)(uintptr_t)rd64g(b + 32);
        memcpy(&imbs[i].subresourceRange, G2H(b + 40), sizeof imbs[i].subresourceRange);
    }
    if (fn && cb) fn(cb, srcS, dstS, dep, mbc, mbc ? mbs : NULL, bmc, bmc ? bmbs : NULL, imc, imc ? imbs : NULL);
    RET(0, 10);
}
static void vk32_CmdExecuteCommands(void) {
    VkCommandBuffer cb = (VkCommandBuffer)dh_unwrap(ARG(0));
    uint32_t cnt = ARG(1), pcbs = ARG(2);
    PFN_vkCmdExecuteCommands fn = (PFN_vkCmdExecuteCommands)load_dev_fn(g_dev, "vkCmdExecuteCommands");
    VkCommandBuffer subs[64];
    if (cnt > 64) cnt = 64;
    for (uint32_t i = 0; i < cnt; i++) subs[i] = (VkCommandBuffer)dh_unwrap(rd32(pcbs + i * 4));
    if (fn && cb && cnt) fn(cb, cnt, subs);
    RET(0, 3);
}
static void vk32_CreateDebugUtilsMessengerEXT(void) {
    if (ARG(3)) wr64g(ARG(3), 1);
    RET(VK_SUCCESS, 4);
}
static void vk32_DestroyDebugUtilsMessengerEXT(void) { RET(0, 4); }

/* ---- Registration ---- */
void sims_vk32_register(void) {
    static const tm_shim_def defs[] = {
        { "vulkan-1.dll", "vkGetInstanceProcAddr", vk32_GetInstanceProcAddr },
        { "vulkan-1.dll", "vkGetDeviceProcAddr", vk32_GetDeviceProcAddr },
        { "vulkan-1.dll", "vkEnumerateInstanceExtensionProperties", vk32_EnumerateInstanceExtensionProperties },
        { "vulkan-1.dll", "vkEnumerateInstanceLayerProperties", vk32_EnumerateInstanceLayerProperties },
        { "vulkan-1.dll", "vkCreateInstance", vk32_CreateInstance },
        { "vulkan-1.dll", "vkDestroyInstance", vk32_DestroyInstance },
        { "vulkan-1.dll", "vkEnumeratePhysicalDevices", vk32_EnumeratePhysicalDevices },
        { "vulkan-1.dll", "vkGetPhysicalDeviceProperties", vk32_GetPhysicalDeviceProperties },
        { "vulkan-1.dll", "vkGetPhysicalDeviceFeatures", vk32_GetPhysicalDeviceFeatures },
        { "vulkan-1.dll", "vkGetPhysicalDeviceMemoryProperties", vk32_GetPhysicalDeviceMemoryProperties },
        { "vulkan-1.dll", "vkGetPhysicalDeviceMemoryProperties2", vk32_GetPhysicalDeviceMemoryProperties2 },
        { "vulkan-1.dll", "vkGetPhysicalDeviceMemoryProperties2KHR", vk32_GetPhysicalDeviceMemoryProperties2 },
        { "vulkan-1.dll", "vkGetPhysicalDeviceFormatProperties", vk32_GetPhysicalDeviceFormatProperties },
        { "vulkan-1.dll", "vkGetPhysicalDeviceQueueFamilyProperties", vk32_GetPhysicalDeviceQueueFamilyProperties },
        { "vulkan-1.dll", "vkEnumerateDeviceExtensionProperties", vk32_EnumerateDeviceExtensionProperties },
        { "vulkan-1.dll", "vkEnumerateDeviceLayerProperties", vk32_EnumerateDeviceLayerProperties },
        { "vulkan-1.dll", "vkCreateWin32SurfaceKHR", vk32_CreateWin32SurfaceKHR },
        { "vulkan-1.dll", "vkDestroySurfaceKHR", vk32_DestroySurfaceKHR },
        { "vulkan-1.dll", "vkGetPhysicalDeviceSurfaceSupportKHR", vk32_GetPhysicalDeviceSurfaceSupportKHR },
        { "vulkan-1.dll", "vkGetPhysicalDeviceSurfaceCapabilitiesKHR", vk32_GetPhysicalDeviceSurfaceCapabilitiesKHR },
        { "vulkan-1.dll", "vkGetPhysicalDeviceSurfaceFormatsKHR", vk32_GetPhysicalDeviceSurfaceFormatsKHR },
        { "vulkan-1.dll", "vkGetPhysicalDeviceSurfacePresentModesKHR", vk32_GetPhysicalDeviceSurfacePresentModesKHR },
        { "vulkan-1.dll", "vkCreateDevice", vk32_CreateDevice },
        { "vulkan-1.dll", "vkDestroyDevice", vk32_DestroyDevice },
        { "vulkan-1.dll", "vkGetDeviceQueue", vk32_GetDeviceQueue },
        { "vulkan-1.dll", "vkDeviceWaitIdle", vk32_DeviceWaitIdle },
        { "vulkan-1.dll", "vkQueueWaitIdle", vk32_QueueWaitIdle },
        { "vulkan-1.dll", "vkCreateSwapchainKHR", vk32_CreateSwapchainKHR },
        { "vulkan-1.dll", "vkDestroySwapchainKHR", vk32_DestroySwapchainKHR },
        { "vulkan-1.dll", "vkGetSwapchainImagesKHR", vk32_GetSwapchainImagesKHR },
        { "vulkan-1.dll", "vkAcquireNextImageKHR", vk32_AcquireNextImageKHR },
        { "vulkan-1.dll", "vkQueuePresentKHR", vk32_QueuePresentKHR },
        { "vulkan-1.dll", "vkAllocateMemory", vk32_AllocateMemory },
        { "vulkan-1.dll", "vkFreeMemory", vk32_FreeMemory },
        { "vulkan-1.dll", "vkMapMemory", vk32_MapMemory },
        { "vulkan-1.dll", "vkUnmapMemory", vk32_UnmapMemory },
        { "vulkan-1.dll", "vkFlushMappedMemoryRanges", vk32_FlushMappedMemoryRanges },
        { "vulkan-1.dll", "vkInvalidateMappedMemoryRanges", vk32_InvalidateMappedMemoryRanges },
        /* Resources & pipelines */
        { "vulkan-1.dll", "vkCreateShaderModule", vk32_CreateShaderModule },
        { "vulkan-1.dll", "vkDestroyShaderModule", vk32_DestroyShaderModule },
        { "vulkan-1.dll", "vkCreateBuffer", vk32_CreateBuffer },
        { "vulkan-1.dll", "vkDestroyBuffer", vk32_DestroyBuffer },
        { "vulkan-1.dll", "vkGetBufferMemoryRequirements", vk32_GetBufferMemoryRequirements },
        { "vulkan-1.dll", "vkBindBufferMemory", vk32_BindBufferMemory },
        { "vulkan-1.dll", "vkCreateImage", vk32_CreateImage },
        { "vulkan-1.dll", "vkDestroyImage", vk32_DestroyImage },
        { "vulkan-1.dll", "vkGetImageMemoryRequirements", vk32_GetImageMemoryRequirements },
        { "vulkan-1.dll", "vkBindImageMemory", vk32_BindImageMemory },
        { "vulkan-1.dll", "vkCreateImageView", vk32_CreateImageView },
        { "vulkan-1.dll", "vkDestroyImageView", vk32_DestroyImageView },
        { "vulkan-1.dll", "vkCreateSampler", vk32_CreateSampler },
        { "vulkan-1.dll", "vkDestroySampler", vk32_DestroySampler },
        { "vulkan-1.dll", "vkCreateDescriptorSetLayout", vk32_CreateDescriptorSetLayout },
        { "vulkan-1.dll", "vkDestroyDescriptorSetLayout", vk32_DestroyDescriptorSetLayout },
        { "vulkan-1.dll", "vkCreateDescriptorPool", vk32_CreateDescriptorPool },
        { "vulkan-1.dll", "vkDestroyDescriptorPool", vk32_DestroyDescriptorPool },
        { "vulkan-1.dll", "vkAllocateDescriptorSets", vk32_AllocateDescriptorSets },
        { "vulkan-1.dll", "vkFreeDescriptorSets", vk32_FreeDescriptorSets },
        { "vulkan-1.dll", "vkUpdateDescriptorSets", vk32_UpdateDescriptorSets },
        { "vulkan-1.dll", "vkCreatePipelineLayout", vk32_CreatePipelineLayout },
        { "vulkan-1.dll", "vkDestroyPipelineLayout", vk32_DestroyPipelineLayout },
        { "vulkan-1.dll", "vkCreateRenderPass", vk32_CreateRenderPass },
        { "vulkan-1.dll", "vkDestroyRenderPass", vk32_DestroyRenderPass },
        { "vulkan-1.dll", "vkCreateFramebuffer", vk32_CreateFramebuffer },
        { "vulkan-1.dll", "vkDestroyFramebuffer", vk32_DestroyFramebuffer },
        { "vulkan-1.dll", "vkCreateGraphicsPipelines", vk32_CreateGraphicsPipelines },
        { "vulkan-1.dll", "vkCreateComputePipelines", vk32_CreateComputePipelines },
        { "vulkan-1.dll", "vkDestroyPipeline", vk32_DestroyPipeline },
        /* Command pools, buffers, sync, submit */
        { "vulkan-1.dll", "vkCreateCommandPool", vk32_CreateCommandPool },
        { "vulkan-1.dll", "vkDestroyCommandPool", vk32_DestroyCommandPool },
        { "vulkan-1.dll", "vkResetCommandPool", vk32_ResetCommandPool },
        { "vulkan-1.dll", "vkAllocateCommandBuffers", vk32_AllocateCommandBuffers },
        { "vulkan-1.dll", "vkFreeCommandBuffers", vk32_FreeCommandBuffers },
        { "vulkan-1.dll", "vkCreateFence", vk32_CreateFence },
        { "vulkan-1.dll", "vkDestroyFence", vk32_DestroyFence },
        { "vulkan-1.dll", "vkResetFences", vk32_ResetFences },
        { "vulkan-1.dll", "vkWaitForFences", vk32_WaitForFences },
        { "vulkan-1.dll", "vkGetFenceStatus", vk32_GetFenceStatus },
        { "vulkan-1.dll", "vkCreateSemaphore", vk32_CreateSemaphore },
        { "vulkan-1.dll", "vkDestroySemaphore", vk32_DestroySemaphore },
        { "vulkan-1.dll", "vkQueueSubmit", vk32_QueueSubmit },
        /* Recording */
        { "vulkan-1.dll", "vkBeginCommandBuffer", vk32_BeginCommandBuffer },
        { "vulkan-1.dll", "vkEndCommandBuffer", vk32_EndCommandBuffer },
        { "vulkan-1.dll", "vkResetCommandBuffer", vk32_ResetCommandBuffer },
        { "vulkan-1.dll", "vkCmdBeginRenderPass", vk32_CmdBeginRenderPass },
        { "vulkan-1.dll", "vkCmdEndRenderPass", vk32_CmdEndRenderPass },
        { "vulkan-1.dll", "vkCmdNextSubpass", vk32_CmdNextSubpass },
        { "vulkan-1.dll", "vkCmdBindPipeline", vk32_CmdBindPipeline },
        { "vulkan-1.dll", "vkCmdBindDescriptorSets", vk32_CmdBindDescriptorSets },
        { "vulkan-1.dll", "vkCmdBindVertexBuffers", vk32_CmdBindVertexBuffers },
        { "vulkan-1.dll", "vkCmdBindIndexBuffer", vk32_CmdBindIndexBuffer },
        { "vulkan-1.dll", "vkCmdSetViewport", vk32_CmdSetViewport },
        { "vulkan-1.dll", "vkCmdSetScissor", vk32_CmdSetScissor },
        { "vulkan-1.dll", "vkCmdPushConstants", vk32_CmdPushConstants },
        { "vulkan-1.dll", "vkCmdDraw", vk32_CmdDraw },
        { "vulkan-1.dll", "vkCmdDrawIndexed", vk32_CmdDrawIndexed },
        { "vulkan-1.dll", "vkCmdDispatch", vk32_CmdDispatch },
        { "vulkan-1.dll", "vkCmdCopyBuffer", vk32_CmdCopyBuffer },
        { "vulkan-1.dll", "vkCmdCopyImage", vk32_CmdCopyImage },
        { "vulkan-1.dll", "vkCmdCopyBufferToImage", vk32_CmdCopyBufferToImage },
        { "vulkan-1.dll", "vkCmdCopyImageToBuffer", vk32_CmdCopyImageToBuffer },
        { "vulkan-1.dll", "vkCmdBlitImage", vk32_CmdBlitImage },
        { "vulkan-1.dll", "vkCmdClearColorImage", vk32_CmdClearColorImage },
        { "vulkan-1.dll", "vkCmdClearDepthStencilImage", vk32_CmdClearDepthStencilImage },
        { "vulkan-1.dll", "vkCmdClearAttachments", vk32_CmdClearAttachments },
        { "vulkan-1.dll", "vkCmdPipelineBarrier", vk32_CmdPipelineBarrier },
        { "vulkan-1.dll", "vkCmdExecuteCommands", vk32_CmdExecuteCommands },
        { "vulkan-1.dll", "vkCreateDebugUtilsMessengerEXT", vk32_CreateDebugUtilsMessengerEXT },
        { "vulkan-1.dll", "vkDestroyDebugUtilsMessengerEXT", vk32_DestroyDebugUtilsMessengerEXT },
        { "vulkan-1.dll", "__unimpl", vk32_unimpl_trap },
    };
    tm_register_shims(defs, sizeof(defs) / sizeof(defs[0]));
}

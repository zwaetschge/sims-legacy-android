# Changelog

## 0.1.1 (Mobile-First Touch Controls, 2-Row Sims HUD & Win32 Mouse/IME Fixes)
- **3-Mode Mobile Touch Control System (`SimsTouchOverlay.java`, persisted in `SharedPreferences`):**
  - **Touch** *(default)*: 1-finger tap sends a clean hover → press → release with zero stray clicks before panning, pinching, or holding; 1-finger drag in the game world pans the camera smoothly (with anchor-vector feedback), while automatically using left-drag inside the bottom-left Sims UI panel; 1-finger long-press (`360 ms`) performs haptic right-click / right-drag without firing a left-click first.
  - **Drag / Build**: immediate 1:1 left-click + drag for placing walls, floors, pools, and rotating furniture.
  - **Cursor / Trackpad**: crisp custom white/dark-outline pointer arrow rendered over the game (`1.35×` trackpad gain, hover tooltips, tap = left-click, double-tap & hold = left-drag, long-press = right-click).
- **Universal 2-Finger Gestures & Fixed Pinch-to-Zoom:**
  - 2-finger drag = camera pan, 2-finger pinch = smooth zoom (fixed `±120` double-multiplication bug so each pinch notch sends exact `±120 WHEEL_DELTA`), 2-finger tap = right-click across all modes.
- **2-Row Bilingual Sims Quick Toolbar (EN / DE):**
  - Collapsible top-right toolbar with Camera Rotate (`↶`/`↷`), Floor Up/Down (`▲`/`▼`), Walls (`Home`), Right-Click, `Pause` / `1x` / `2x` / `3x`, Next Sim (`Space`), Soft Keyboard, and Quit, plus auto-fading mode gesture hints and tap-ripple feedback.
- **Hardware Mouse & S-Pen / Stylus Auto-Detection:**
  - Full `onGenericMotionEvent` hover + scroll wheel and 1:1 mouse/stylus buttons; automatically hides the touch mode bar until finger input resumes.
- **Native Win32 Input & Soft-Keyboard IME Fixes (`user32.c`, `input.c`, `sims_compat.c`, `jni_main.c`, `MainActivity.java`):**
  - Populated `MSG.pt` mouse coordinates in `q_post()`, synthesized `WM_LBUTTONDBLCLK`/`WM_RBUTTONDBLCLK`, completed `vk_to_dik()`/`WM_CHAR` mappings for Sims hotkeys (`,`, `.`, `-`, `=`), fixed `ReleaseCapture`, and added Gboard / Samsung Keyboard `TextWatcher` + `nativeChar` JNI support.
- **Hardware-Verified on Samsung Galaxy Tab S8 Ultra (Adreno 730, Android 16):**
  - Verified live inside Goth Mansion: 1-finger tap & camera pan, 2-finger pan/zoom, HUD rotate (`↶`/`↷`), floor switching (`▲`/`▼`), and Cursor/Trackpad mode.

## 0.1.0 (Initial Clean-Room Lazy-JIT Android ARM64 Release — Locked 60 FPS Live Mode)
- **Clean-Room x86-32 → ARM64 Cranelift Lazy JIT (`jit/`, `acjit-v6`):**
  - Full x86-32 PE32 + in-RAM SteamStub 3.1 AES-256-CBC unpacking (`Sims.exe`, `ijl10.dll`, `gimex.dll`), `EFLAGS.ID/AC` preservation, EFLAGS-across-`RET` for MSVC CRT `_CIlog10`, and persistent on-device code cache (`ARMv8.0-A` baseline `-march=armv8-a -moutline-atomics`, Android 15/16 16-KiB ELF alignment).
- **Direct Native Vulkan 1.1 Bridge (`gfx/vk32/vk32_bridge.c`):**
  - 113 Vulkan entry points with UMA-safe buffer-only shadow synchronization (`33/33` SPIR-V shaders, `30/30` pipelines, zero translation overhead).
  - Supports **Auto / Bundled Mesa Turnip (Adreno 6xx) / System Vulkan / Custom Driver Import (`.zip` Adrenotools or `.so` via SAF)** via `libadrenotools`.
- **Win32 Runtime & DirectSound 8 → AAudio (`runtime/src/`):**
  - Native Win32 compatibility layer with Android 16 FUSE `FindFirstFileA` synthetic `"."`/`".."` entries, `O(log N)` read-only game-directory cache, DirectSound 8 software mixer → AAudio `48000 Hz` stereo float, and isolated `:game` process for clean restart without Force Stop.
- **Bilingual EN / DE Android Launcher (`ch.plum.simsrecomp`):**
  - On-device SAF folder & ZIP/ZIP64 import, automatic removable SD-card detection (`getExternalFilesDirs`), fail-fast game validation, resolution (`720p / 900p / 1080p / Native`) & FPS (`60 / 30 / Uncapped`) selectors, accessible saves (`Android/media/ch.plum.simsrecomp/`) + ZIP export/import, Clear Cache, 1-Tap Copy Log, and Export Log for GitHub via SAF.
- **Hardware-Verified on Samsung Galaxy Tab S8 Ultra (Adreno 730, Android 16):**
  - Verified EA intro, loading screen, full populated Neighborhood 1 + all 7 expansion packs, and **locked 60.0 FPS** Live Mode inside Goth Mansion (`1152×720`, `Present #11600+`, `3–5` active DirectSound buffers).

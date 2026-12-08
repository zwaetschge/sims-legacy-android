# Project: sims-legacy-android

Clean-room x86-32 → ARM64 recompilation runtime for **The Sims Legacy Collection** (PC Steam, AppID `3314060`, `Sims.exe` `6.80 MB` PE32 x86-32, native Vulkan 1.0/1.1 + DirectSound 8) on Android — supporting both prebuilt clean-room **Lazy JIT APK** and reproducible **Self-Build AOT** path.
No Wine, no Box64, no x86 emulator, and zero copyrighted game files in the repository or release APKs.

## Architecture
- **CPU**: Clean-room on-device x86-32 → ARM64/x86-64 Cranelift Lazy JIT (`jit/`), supporting multi-PE loading (`Sims.exe` + `ijl10.dll` + `gimex.dll`) and persistent disk code cache.
- **DRM (User's own Steam copy)**: Transparent in-RAM SteamStub 3.1 x86-32 AES-256-CBC unpacker (`runtime/src/sims_steamstub.c`); original `Sims.exe` on disk is never modified.
- **Graphics**: Direct native x86-32 ↔ 64-bit Vulkan thunk bridge (`gfx/vk32/vk32_bridge.c`, implementing `vulkan-1.dll` with `VK_KHR_win32_surface` → `VK_KHR_android_surface`/`VK_KHR_xlib_surface`, no DXVK translation overhead).
- **Audio**: DirectSound 8 software mixer (`runtime/src/ac_dsound.c`) → AAudio.
- **Win32 Runtime**: `runtime/src/` (`tmrt` base + `sims_compat.c` for Win32/SRW/OLEAUT32/GDI32/USER32/offline `steam_api.dll`).

## Clean-Room Gate
Run `python3 tools/audit_clean_tree.py` before committing or releasing.

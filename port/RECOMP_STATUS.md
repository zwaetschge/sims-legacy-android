# The Sims Legacy Collection Android — Port Status & Verification Ledger

Target build: **The Sims Legacy Collection** (PC Steam, AppID `3314060`, `Sims.exe` `6.80 MB` PE32 x86-32, native Vulkan 1.0/1.1 + DirectSound 8, `3.5 GB` total game data).

## Verification Ledger

### Host Bring-Up (Linux x86-64, Xvfb 1280×720, Mesa Lavapipe)
| Milestone | Status | Evidence |
|---|---|---|
| PE32 + SteamStub 3.1 x86-32 in-RAM AES-256-CBC unpack (`OEP 0x00AD4310 → 0x007A8A86`) | **HOST-VERIFIED** | Unpacks `0x579c00` bytes cleanly in RAM; `Sims.exe` `426` imports (`0` missing), `ijl10.dll` (`803` relocs, `32` imports, `DllMain=TRUE`), `gimex.dll` (`103` imports, `DllMain=TRUE`) |
| Cranelift x86-32 JIT (`EFLAGS.ID/AC` preservation + EFLAGS-across-`RET` for MSVC CRT `_CIlog10`) | **HOST-VERIFIED** | `6,100+` cached functions in `acjit-v6`; passes Pentium CPUID probe, full UCRT `sprintf_s("%3.1lf")` float formatting, and Live Mode |
| Native x86-32 ↔ 64-bit Vulkan bridge (`gfx/vk32/vk32_bridge.c`, 113 Vulkan entry points, UMA-safe buffer-only shadow sync) | **HOST-VERIFIED** | `33/33` SPIR-V shaders, `30/30` pipelines (`0` errors), `1280×720` swapchain, `Present #1..#1600+` at full speed |
| EA Intro, Loading Screen, Populated Neighborhood 1 & Goth Mansion Live Mode + Audio | **HOST-VERIFIED** | Visual screenshots verified ([docs/images/host-loading.png](../docs/images/host-loading.png), [docs/images/host-neighborhood.png](../docs/images/host-neighborhood.png)); enters Goth mansion into Live Mode (`Present #900+`, `5` DirectSound buffers, peak `0.64–0.74`); `FreeLibraryAndExitThread` deadlock fixed |

### Android ARM64 Hardware Verification (Samsung Galaxy Tab S8 Ultra, Adreno 730, Android 16 / API 36)
| Milestone | Status | Evidence |
|---|---|---|
| ARM64 Cranelift JIT (`aarch64-linux-android` `libacjit.a`) + `libsimsrecomp.so` | **DEVICE-VERIFIED** | `-march=armv8-a -moutline-atomics` (ARMv8.0-A baseline), `0` lifted symbols (`llvm-nm`), `16-KiB` PT_LOAD alignment (`0x4000`), NDK-only `NEEDED` |
| Clean-room Lazy-JIT APK (`ch.plum.simsrecomp` v0.1.0, `versionCode 8`) + Bilingual EN/DE Launcher + SD Card Auto-Detect + Custom Vulkan Driver + Export Log (GitHub) | **DEVICE-VERIFIED** | Installed & launched on Android 16 ([docs/images/dev-launcher.png](../docs/images/dev-launcher.png)); auto-detected `3.5 GB` game copy on removable SD card; `zipalign -c -P 16 4` PASS, v2+v3 signed (`--v4-signing-enabled false`), `tools/audit_clean_tree.py` PASS |
| Loading Screen, All 7 Expansion Packs & Populated Neighborhood 1 | **DEVICE-VERIFIED** | Crisp loading screen ([docs/images/dev-loading.png](../docs/images/dev-loading.png)) and full populated Neighborhood 1 with Old Town, Downtown, Vacation, Studio Town & Magic Town ([docs/images/dev-neighborhood.png](../docs/images/dev-neighborhood.png)); fixed Android 16 FUSE `readdir` missing `"."`/`".."` (`FindFirstFileA` synthetic dot entries) and added `O(log N)` read-only game-dir cache |
| Live Mode In-Game Gameplay (Goth Mansion), 60 FPS Vulkan & AAudio | **DEVICE-VERIFIED** | Full-screen 16:10 (`1152×720`) Live Mode inside Goth mansion on Adreno 730 System Vulkan (`Present #3600 → #4200` in `10 s` = **locked 60.0 FPS**, `Present #11600+`), Mortimer/Bella/Cassandra live simulation & UI ([docs/images/dev-ingame.png](../docs/images/dev-ingame.png)), AAudio `48000 Hz` stereo float (`3–5` buffers, peak `0.45–0.67`), and clean `:game` process restart without Force Stop |
| Revamped Mobile Touch Controls, Win32 Mouse/IME Fixes & 2-Row Sims HUD (`v0.1.1-lazy`, `versionCode 9`) | **DEVICE-VERIFIED** | Verified on Galaxy Tab S8 Ultra inside Goth mansion: 1-finger tap (zero stray clicks), 1-finger & 2-finger smooth camera pan, fixed `±1` (`±120 WHEEL_DELTA`) pinch zoom, HUD camera rotate (`↶`/`↷`, `,`/`.`), floor up/down (`▲`/`▼`, `PgUp`/`PgDn`), walls (`Home`), speeds (`Pause`/`1x`/`2x`/`3x`), Next Sim (`Space`), Trackpad/Cursor mode with custom arrow overlay, `MSG.pt` + double-click synthesis + `ReleaseCapture` + Gboard/Samsung IME `TextWatcher` + `nativeChar` |

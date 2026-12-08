# The Sims Legacy Collection Android — Port Status & Verification Ledger

Target build: **The Sims Legacy Collection** (PC Steam, AppID `3314060`, `Sims.exe` `6.80 MB` PE32 x86-32, native Vulkan 1.0/1.1 + DirectSound 8, `3.5 GB` total game data).

## Verification Ledger

### Host Bring-Up (Linux x86-64, Xvfb 1280×720, Mesa Lavapipe)
| Milestone | Status | Evidence |
|---|---|---|
| PE32 + SteamStub 3.1 x86-32 in-RAM AES-256-CBC unpack (`OEP 0x00AD4310 → 0x007A8A86`) | **HOST-VERIFIED** | Unpacks `0x579c00` bytes cleanly in RAM; `Sims.exe` `426` imports (`0` missing), `ijl10.dll` (`803` relocs, `32` imports, `DllMain=TRUE`), `gimex.dll` (`103` imports, `DllMain=TRUE`) |
| Cranelift x86-32 JIT (`EFLAGS.ID/AC` preservation for Pentium CPUID probe) | **HOST-VERIFIED** | `5,913+` cached functions in `acjit-v5`; passes CPUID check and runs full engine |
| Native x86-32 ↔ 64-bit Vulkan bridge (`gfx/vk32/vk32_bridge.c`, 113 Vulkan entry points, UMA-safe buffer-only shadow sync) | **HOST-VERIFIED** | `33/33` SPIR-V shaders, `30/30` pipelines (`0` errors), `1280×720` swapchain, `Present #1..#1600+` at full speed |
| EA Intro, Loading Screen, Expansion Init & Populated Neighborhood 1 + Audio | **HOST-VERIFIED** | Visual screenshots verified ([docs/images/host-loading.png](../docs/images/host-loading.png), [docs/images/host-neighborhood.png](../docs/images/host-neighborhood.png)); DirectSound mixer playing live audio (`3–5` buffers, peak `0.67–0.74`); `FreeLibraryAndExitThread` deadlock fixed |

### Android ARM64 Build & Hardware Verification
| Milestone | Status | Evidence |
|---|---|---|
| ARM64 Cranelift JIT (`aarch64-linux-android` `libacjit.a`) + `libsimsrecomp.so` | **BUILT & AUDITED** | `-march=armv8-a -moutline-atomics` (ARMv8.0-A baseline), `0` lifted symbols, `16-KiB` PT_LOAD alignment (`0x4000`), NDK-only `NEEDED` |
| Clean-room Lazy-JIT APK (`ch.plum.simsrecomp` v0.1.0) + Bilingual EN/DE Launcher + Custom Vulkan Driver + Export Log (GitHub) + Dual-Mode `build.sh` | **BUILT & AUDITED** | `zipalign -c -P 16 4` PASS, v2+v3 signed (`--v4-signing-enabled false`), `tools/audit_clean_tree.py` PASS |
| Real Android Hardware Verification (in-game gameplay, touch controls, audio, screenshots) | **PENDING DEVICE** | Requires an active Android ARM64 device via ADB before public release |

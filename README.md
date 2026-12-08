# The Sims: Legacy Collection — Android ARM64 (Clean-Room Lazy JIT & Self-Build AOT)

**[Deutsch (README.de.md)](README.de.md)**

A clean-room x86-32 → ARM64 native recompilation & Lazy-JIT port of **The Sims: Legacy Collection** (PC Steam, AppID `3314060`) for Android (`ch.plum.simsrecomp`) — offering **both** a prebuilt 100% clean-room **Lazy JIT APK** and a reproducible **Self-Build ARM64 AOT APK** path (with automatic Lazy-JIT fallback).

- **No Wine, no Box64, no x86 emulator**: `Sims.exe`, `ijl10.dll`, and `gimex.dll` execute via a clean-room Rust `iced-x86` + Cranelift ARM64 JIT (`acjit-v6`) with persistent on-device code cache, paired with a native Win32 runtime, direct x86-32 ↔ ARM64 Vulkan 1.1 bridge (`gfx/vk32/vk32_bridge.c`), and a DirectSound 8 → AAudio software mixer.
- **Zero translation overhead**: Unlike Direct3D ports, *The Sims: Legacy Collection* speaks native Vulkan 1.1 directly through our UMA-safe x86-32 ↔ ARM64 bridge.

> [!IMPORTANT]
> **Legal / Bring Your Own Copy (BYOC)**
> This repository and all prebuilt Lazy-JIT APKs contain **zero copyrighted game files, EA assets, or recompiled game code**. You must supply your own legally owned PC copy of **The Sims: Legacy Collection** (Steam). *The Sims* and *The Sims: Legacy Collection* are trademarks of Electronic Arts Inc.; this project is not affiliated with or endorsed by EA or Valve.

## Android ARM64 Hardware Screenshots (Galaxy Tab S8 Ultra · Adreno 730 · Android 16)

| Live Mode — Goth Mansion (Locked 60.0 FPS · New 2-Row Touch HUD) | Populated Neighborhood 1 + All 7 Expansion Packs |
|---|---|
| ![Live Mode running at 60 FPS on Galaxy Tab S8 Ultra](docs/images/dev-ingame.png) | ![Neighborhood 1 running on Galaxy Tab S8 Ultra](docs/images/dev-neighborhood.png) |

| Bilingual Android Launcher (DE / EN) | Loading Screen (Direct Native Vulkan 1.1) |
|---|---|
| ![Bilingual Launcher on Android 16](docs/images/dev-launcher.png) | ![Loading screen on Galaxy Tab S8 Ultra](docs/images/dev-loading.png) |

> **Hardware Verification (`v0.1.1-lazy`):** Verified on **Samsung Galaxy Tab S8 Ultra (Snapdragon 8 Gen 1 · Adreno 730 · Android 16 · System Vulkan)** loading directly from removable SD card (`3.5 GB`): EA intro, loading screen, full populated Neighborhood 1 + all 7 expansion packs (Old Town, Downtown, Vacation, Studio Town, Magic Town), **locked `60.0 fps`** Live Mode inside Goth Mansion (`1152×720`, `Present #11600+`), `48000 Hz` AAudio stereo float, full 3-mode touch controls & 2-row HUD, and clean `:game` process restart without Force Stop.

## Quick Start (No PC Needed): Prebuilt Clean-Room Lazy JIT APK

1. Download **`SimsLegacy-Android-0.1.1-lazy.apk`** (~6 MB) from **[GitHub Releases](https://github.com/zwaetschge/sims-legacy-android/releases/latest)** and install it on your ARM64 Android device (Android 10+ / Vulkan 1.1+).
2. Copy your legally owned **The Sims: Legacy Collection** PC folder (or a `.zip` of it, ~3.5 GB) onto your device or removable SD card.
3. Open **The Sims Legacy**, tap **Import Folder** or **Import ZIP / ZIP64** — or copy the folder to `Android/data/ch.plum.simsrecomp/files/game/` (internal or SD card) and tap **Rescan Storage / SD**.
4. Tap **Play**! Boot #1 compiles encountered x86-32 functions on-device into the persistent JIT cache; Boot #2+ starts straight from cache.

| | **Lazy JIT Edition (`--lazy`)** | **Self-Build AOT Edition (`--aot`)** |
| :--- | :--- | :--- |
| **APK Size** | **~6 MB** (100% clean-room, `0` lifted symbols) | Local personal build (do **not** redistribute) |
| **PC Build Required?** | **No** (ready on [GitHub Releases](https://github.com/zwaetschge/sims-legacy-android/releases/latest), or `./build.sh --lazy`) | Yes (Docker build with your PC copy) |
| **How Game Code Runs** | On-device **Cranelift ARM64 JIT** + persistent disk cache (`acjit-v6`) | User-compiled ARM64 AOT objects + automatic Lazy-JIT fallback |
| **Vulkan / Audio / Controls** | Identical (Direct Vulkan 1.1, DirectSound 8 → AAudio, 3-Mode Touch / Mouse / S-Pen) | Identical |

## Features

- **Mobile-First Touch, Mouse & S-Pen Controls**:
  - **3 instant touch modes** (persisted across launches):
    - **Touch** *(default)*: 1-finger tap = clean hover → click with zero stray clicks; 1-finger drag = smooth camera pan (auto left-drag inside the bottom-left Sims UI panel); long-press = haptic right-click / drag.
    - **Drag / Build**: immediate 1:1 left-click + drag for walls, floors, pools, and rotating furniture.
    - **Cursor / Trackpad**: crisp on-screen cursor arrow (`1.35×` trackpad gain), hover tooltips, tap-to-click, double-tap & hold to drag, long-press right-click.
  - **Universal 2-finger gestures** in all modes: 2-finger drag = camera pan, 2-finger pinch = smooth zoom, 2-finger tap = right-click.
  - **2-row collapsible Sims quick toolbar (EN / DE)**: Rotate Camera (`↶`/`↷`), Floor Up/Down (`▲`/`▼`), Walls (`Home`), Right-Click, `Pause` / `1x` / `2x` / `3x`, Next Sim (`Space`), Soft Keyboard (full Gboard / Samsung Keyboard IME support), and Quit.
  - **Hardware Mouse & S-Pen / Stylus**: automatic 1:1 hover, scroll wheel, and button support (auto-hides touch mode bar while using mouse/stylus).
- **On-Device Game Import & Accessible Saves (EN / DE localized)**:
  - Android SAF **Folder picker**, **ZIP / ZIP64 archive import**, or direct **USB / SD-card auto-detection** (`getExternalFilesDirs`).
  - Fail-fast validation (`Sims.exe`, `gimex.dll`, `ijl10.dll`, `GameData/`, `UIGraphics/`) before copying multi-GB files.
  - Accessible saves in `Android/media/ch.plum.simsrecomp/` + 1-tap ZIP Save Export/Import.
- **Direct Native Vulkan + Custom Driver Support**:
  - **Auto / Bundled Mesa Turnip (Adreno 6xx) / System Vulkan / Custom Driver Import (`.zip` Adrenotools or `.so` via SAF)** via `libadrenotools` with automatic System fallback.
  - Resolution selector (`720p / 900p / 1080p / Native`), FPS cap (`60 / 30 / Uncapped`), Clear Cache, **1-Tap Copy Log**, and **Export Log (GitHub)** via Android SAF (`ACTION_CREATE_DOCUMENT`) with automatic diagnostic header.
  - ARMv8.0-A baseline compatible (`-march=armv8-a -moutline-atomics`) and Android 15/16 16-KiB ELF page aligned (`zipalign -P 16`).

## Required PC Files

Provide your legally owned **The Sims: Legacy Collection** (Steam, AppID `3314060`) installation folder containing at minimum:
- `Sims.exe`, `gimex.dll`, `ijl10.dll`
- `GameData/`, `UIGraphics/`, `SoundData/`, `UserData*/`, and expansion directories (`ExpansionPack*/`, `Deluxe/`)

## Building from Source (Docker — Linux, macOS & Windows WSL2)

```bash
git clone https://github.com/zwaetschge/sims-legacy-android.git
cd sims-legacy-android

# Option 1: Build 100% clean-room Lazy-JIT APK (zero game files needed)
./build.sh --lazy

# Option 2: Self-Build AOT APK from your own PC copy (with Lazy-JIT fallback)
./build.sh --aot "/path/to/The Sims Legacy Collection"

# Option 3: Build Linux x86-64 debug host (Xvfb + Lavapipe)
./build.sh --host
```

Before committing any changes, verify the repository contains zero game files, binaries, or private paths:

```bash
python3 tools/audit_clean_tree.py
```

## Status, Changelog & License

- **Verification Ledger** (host-verified vs. Android hardware-verified): [port/RECOMP_STATUS.md](port/RECOMP_STATUS.md)
- **Release History**: [CHANGELOG.md](CHANGELOG.md)
- **License & Third-Party Notices**: Original runtime, JIT glue, Vulkan bridge, Android launcher, and build tools are licensed under the [MIT License](LICENSE). See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for third-party open-source attributions (`Cranelift`, `iced-x86`, `libadrenotools`, `Mesa Turnip`) and trademark disclaimers.

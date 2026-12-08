# The Sims Legacy Collection — Android ARM64 Port

[Deutsch](README.de.md)

Clean-room x86-32 → ARM64 native recompilation & Lazy-JIT port of **The Sims: Legacy Collection** (PC Steam, AppID `3314060`) for Android ARM64 (`ch.plum.simsrecomp`).

- **No Wine, no Box64, no x86 emulator**: `Sims.exe`, `ijl10.dll`, and `gimex.dll` execute via a clean-room Cranelift x86-32 → ARM64 compiler with persistent on-device code cache, paired with a native Win32 runtime, direct x86-32 ↔ ARM64 Vulkan 1.1 bridge (`gfx/vk32/vk32_bridge.c`), and a DirectSound 8 → AAudio software mixer.
- **100% Clean-Room & BYOC (Bring Your Own Copy)**: This repository and prebuilt APKs contain **zero** copyrighted game files, game assets, or lifted symbols. You provide your own legally owned PC copy of *The Sims Legacy Collection*.

| Live Mode — Goth Mansion (60 FPS on Galaxy Tab S8 Ultra, Adreno 730) | Populated Neighborhood 1 + All 7 Expansions |
|---|---|
| ![Live Mode running at 60 FPS on Galaxy Tab S8 Ultra](docs/images/dev-ingame.png) | ![Neighborhood 1 running on Galaxy Tab S8 Ultra](docs/images/dev-neighborhood.png) |

| Bilingual Launcher (EN / DE) | Loading Screen (Native Vulkan) |
|---|---|
| ![Bilingual Launcher on Android 16](docs/images/dev-launcher.png) | ![Loading screen on Galaxy Tab S8 Ultra](docs/images/dev-loading.png) |

## Features

- **Dual-Mode Support**:
  1. **Prebuilt Clean-Room Lazy-JIT APK** — install directly on Android and import your PC copy on-device (no PC build required).
  2. **Self-Build AOT Path (`./build.sh --aot`)** — reproducible Docker build script for compiling your own ARM64 AOT + Lazy-JIT fallback APK from your PC copy.
- **On-Device Game Import (EN / DE localized)**:
  - Android SAF **Folder picker**, **ZIP / ZIP64 archive import**, or direct **USB / SD-card copy** (`Android/data/ch.plum.simsrecomp/files/game/`).
  - Fail-fast validation before copying multi-GB files (`Sims.exe`, `gimex.dll`, `ijl10.dll`, `GameData/`, `UIGraphics/`).
- **Direct Native Vulkan + Custom Driver Support**:
  - Zero translation overhead (game speaks native Vulkan 1.1 directly through our UMA-safe x86-32 ↔ ARM64 bridge).
  - **Auto / Bundled Mesa Turnip (Adreno 6xx) / System Vulkan / Custom Driver Import (`.zip` Adrenotools or `.so` via SAF)** with automatic System fallback.
- **Mobile-First Touch, Mouse & S-Pen Controls**:
  - **3 instant touch modes** (persisted across launches):
    - **Touch** (default): 1-finger tap = clean click with zero stray clicks, 1-finger drag = smooth camera pan (auto left-drag inside the bottom-left UI panel), long-press = haptic right-click / drag.
    - **Drag / Build**: immediate 1:1 left-click + drag for walls, floors, pools, and rotating furniture.
    - **Cursor / Trackpad**: crisp on-screen cursor arrow with `1.35×` trackpad gain, hover tooltips, tap-to-click, double-tap & hold to drag, long-press right-click.
  - **Universal 2-finger gestures** in all modes: 2-finger drag = camera pan, 2-finger pinch = smooth zoom, 2-finger tap = right-click.
  - **2-row collapsible Sims quick toolbar**: Rotate Camera (`↶`/`↷`), Floor Up/Down (`▲`/`▼`), Walls (`Home`), Right-Click, `Pause` / `1x` / `2x` / `3x`, Next Sim (`Space`), Soft Keyboard (full Gboard / Samsung Keyboard IME support), and Quit.
  - **Hardware Mouse & S-Pen / Stylus**: automatic 1:1 hover, scroll wheel, and button support (auto-hides touch mode bar while using mouse/stylus).
  - Resolution selector (`720p / 900p / 1080p / Native`), FPS cap (`60 / 30 / Uncapped`), accessible saves in `Android/media/ch.plum.simsrecomp/` + ZIP Save Export/Import.
  - **1-Tap Copy Log** + **Export Log (GitHub)** via Android SAF (`ACTION_CREATE_DOCUMENT`) with automatic diagnostic header.
  - ARMv8.0-A baseline compatible (`-march=armv8-a -moutline-atomics`) and Android 15/16 16-KiB ELF page aligned.

## Quick Start (Prebuilt Clean-Room Lazy-JIT APK)

1. Download the latest `SimsLegacy-Android-*-lazy.apk` from **GitHub Releases** and install it on your Android ARM64 device (Android 10+ / Vulkan 1.1+).
2. Copy your legally owned **The Sims Legacy Collection** PC folder (or a `.zip` of it) onto your device or SD card.
3. Open **The Sims Legacy**, tap **Import Folder** or **Import ZIP / ZIP64** (or place it in `Android/data/ch.plum.simsrecomp/files/game/` and tap **Rescan Storage / SD**).
4. Tap **Play**! (First boot compiles the JIT cache and initializes the neighborhoods — subsequent launches start much faster.)

## Self-Build Guide (Linux / macOS / Windows WSL2)

```bash
git clone https://github.com/zwaetschge/sims-legacy-android.git
cd sims-legacy-android

# Option 1: Build 100% clean-room Lazy-JIT APK (no game files needed)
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

## Status & Verification

See [port/RECOMP_STATUS.md](port/RECOMP_STATUS.md) for the separated host-verified vs. Android hardware-verified ledger.

## Legal

This project is an independent clean-room compatibility runtime and recompilation toolchain. *The Sims* and *The Sims Legacy Collection* are trademarks of Electronic Arts Inc. No game code, binaries, or assets are distributed here.

# Third-Party Notices & Legal Disclaimer

## Game files and binaries (not included)

This repository and all prebuilt Lazy-JIT APKs contain **no** copyrighted files from *The Sims* or
*The Sims: Legacy Collection* (© Electronic Arts Inc.): no game executables (`Sims.exe`), game DLLs
(`gimex.dll`, `ijl10.dll`), `.far` / `.iff` archives, sprites, audio, saves, or lifted game code.

To run or self-build the AOT Android application you must supply your own legally owned PC copy of
**The Sims: Legacy Collection** (Steam, AppID `3314060`). **Never upload or redistribute Self-Build
AOT APKs, lifted C sources, or game data** derived from your copy of the game.

---

## Open-source dependencies used by the build

| Component | Usage | License |
|---|---|---|
| [Cranelift](https://github.com/bytecodealliance/wasmtime) (`cranelift-codegen`, `cranelift-frontend`) | On-device x86-32 → ARM64 / x86-64 code generation in the clean-room Lazy JIT (`jit/`) | Apache-2.0 with LLVM Exception |
| [`iced-x86`](https://github.com/icedland/iced) | x86-32 instruction decoding in `jit/` | MIT |
| [`libadrenotools`](https://github.com/bylaws/libadrenotools) | Custom Vulkan driver loading on Android (`third_party/libadrenotools`, fetched at build time) | BSD-2-Clause |
| [Mesa Turnip](https://github.com/K11MCH1/AdrenoToolsDrivers) (Freedreno Vulkan driver) | Optional bundled Vulkan driver for Qualcomm Adreno 6xx GPUs (`libvulkan_turnip.so`, fetched at build time) | MIT |
| Vulkan Headers | Native Vulkan 1.1 API bindings (`gfx/vk32/`) | Apache-2.0 (© The Khronos Group Inc.) |
| `recomp32` runtime headers (`third_party/recomp32/`) | Clean-room x86-32 guest CPU/SIMD header definitions | MIT |
| Gradle Wrapper (`android/gradlew`, `android/gradle/wrapper/`) | Android APK packaging | Apache-2.0 (© Gradle Inc.) |

## Build-time tooling (`docker/Dockerfile`)

- **Android SDK / NDK r27 (`27.3.13750724`) / CMake `3.31.6` / Build-Tools `35.0.0`** — Apache-2.0 / Android SDK License
- **Rust / Cargo (`aarch64-linux-android`)** — MIT / Apache-2.0
- **OpenJDK 17** — GPL-2.0-with-classpath-exception

---

## Trademarks

*The Sims* and *The Sims: Legacy Collection* are trademarks or registered trademarks of Electronic
Arts Inc. This project is an independent, unofficial open-source compatibility runtime and
recompilation toolchain and is not affiliated with, endorsed, or sponsored by Electronic Arts Inc.
or Valve Corporation.

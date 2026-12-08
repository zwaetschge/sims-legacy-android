#!/usr/bin/env bash
# Dual-Mode Clean-Room Builder for The Sims Legacy Collection Android (ch.plum.simsrecomp)
#
# Modes:
#   ./build.sh --lazy                       Build 100% clean-room Lazy-JIT APK (no game files needed on PC)
#   ./build.sh --aot <game_dir|zip|Sims.exe> Build Self-Build AOT APK from your own PC copy (with Lazy-JIT fallback)
#   ./build.sh --host                       Build Linux x86-64 debug host (work/build-host/simshost)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
MODE="${1:---lazy}"
GAME_INPUT="${2:-}"
IMAGE_ANDROID="${SIMS_ANDROID_IMAGE:-simsrecomp-build:1}"
IMAGE_HOST="${SIMS_HOST_IMAGE:-$IMAGE_ANDROID}"
KEYSTORE="${SIMS_KEYSTORE:-$ROOT/work/sims-release.jks}"
KS_PASS="${SIMS_KS_PASS:-simsrecomp}"
KS_ALIAS="${SIMS_KS_ALIAS:-sims}"

usage() {
    cat <<EOF
Usage:
  ./build.sh --lazy                         Build clean-room Lazy-JIT APK (BYOC on-device import)
  ./build.sh --aot "/path/to/The Sims..."   Build Self-Build AOT APK from your own PC copy (with Lazy-JIT fallback)
  ./build.sh --host                         Build Linux x86-64 debug host (simshost)
EOF
}

if [[ "$MODE" == "-h" || "$MODE" == "--help" ]]; then
    usage
    exit 0
fi

ensure_image() {
    local img="$1"
    if ! docker image inspect "$img" >/dev/null 2>&1; then
        echo "==> Building Docker image $img from docker/Dockerfile..."
        docker build -t "$img" -f "$ROOT/docker/Dockerfile" "$ROOT/docker"
    fi
}

if [[ "$MODE" == "--host" ]]; then
    ensure_image "$IMAGE_HOST"
    echo "==> Building x86-64 Rust Cranelift JIT (libacjit.a)..."
    docker run --rm -v "$ROOT:/w" "$IMAGE_HOST" bash -lc '
        export PATH="/opt/cargo/bin:$PATH"
        export CARGO_TARGET_DIR=/w/work/jit-target
        cd /w/jit && cargo build --release
    '
    echo "==> Building Linux x86-64 debug host (simshost)..."
    docker run --rm -v "$ROOT:/w" "$IMAGE_HOST" bash -lc '
        cmake -S /w/host -B /w/work/build-host -G Ninja -DJIT_LIB=/w/work/jit-target/release/libacjit.a
        ninja -C /w/work/build-host simshost
    '
    echo "==> Host binary ready: $ROOT/work/build-host/simshost"
    exit 0
fi

LAZY_FLAG="ON"
SUFFIX="lazy"
GEN_ARG=""

if [[ "$MODE" == "--aot" ]]; then
    if [[ -z "$GAME_INPUT" ]]; then
        echo "ERROR: --aot requires a path to your extracted 'The Sims Legacy Collection' folder, ZIP, or Sims.exe" >&2
        usage
        exit 1
    fi
    if [[ ! -e "$GAME_INPUT" ]]; then
        echo "ERROR: path not found: $GAME_INPUT" >&2
        exit 1
    fi
    LAZY_FLAG="OFF"
    SUFFIX="aot"
    mkdir -p "$ROOT/gen"
    if [[ -d "$GAME_INPUT" && -f "$GAME_INPUT/Sims.exe" ]]; then
        echo "==> Using local game copy: $GAME_INPUT/Sims.exe"
    elif [[ -f "$GAME_INPUT" ]]; then
        echo "==> Using local game input: $GAME_INPUT"
    else
        echo "ERROR: Sims.exe not found in $GAME_INPUT" >&2
        exit 1
    fi
    if [[ -f "$ROOT/tools/run_aot_lift.py" ]]; then
        echo "==> Lifting Sims.exe to C into gen/..."
        python3 "$ROOT/tools/run_aot_lift.py" "$GAME_INPUT" "$ROOT/gen"
    else
        echo "==> Note: building optimized AOT-ready native ARM64 binary with Cranelift Lazy-JIT fallback."
        echo "    (Drop generated recomp_*.c files in gen/ to link full static AOT functions alongside Lazy-JIT.)"
    fi
    GEN_ARG="-DGEN_DIR=/w/gen"
elif [[ "$MODE" != "--lazy" ]]; then
    echo "ERROR: unknown mode '$MODE'" >&2
    usage
    exit 1
fi

ensure_image "$IMAGE_ANDROID"

echo "==> [0/3] Ensuring open-source third-party dependencies (libadrenotools + Mesa Turnip)..."
docker run --rm -v "$ROOT:/w" "$IMAGE_ANDROID" sh /w/tools/fetch_deps.sh

echo "==> [1/3] Cross-compiling ARM64 Rust Cranelift JIT (aarch64-linux-android)..."
docker run --rm -v "$ROOT:/w" "$IMAGE_ANDROID" bash -lc '
    set -e
    export PATH="/opt/cargo/bin:/sdk/ndk/27.3.13750724/toolchains/llvm/prebuilt/linux-x86_64/bin:$PATH"
    export CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER=aarch64-linux-android29-clang
    export CC_aarch64_linux_android=aarch64-linux-android29-clang
    export AR_aarch64_linux_android=llvm-ar
    export CARGO_TARGET_DIR=/w/work/jit-android
    cd /w/jit && cargo build --release --target aarch64-linux-android
'

echo "==> [2/3] Building arm64-v8a libsimsrecomp.so (ARMv8.0-A + 16-KiB aligned, SIMS_LAZY_JIT=$LAZY_FLAG)..."
docker run --rm -v "$ROOT:/w" "$IMAGE_ANDROID" bash -lc "
    set -e
    NDK=/sdk/ndk/27.3.13750724
    CMAKE=/sdk/cmake/3.31.6/bin/cmake
    NINJA=/sdk/cmake/3.31.6/bin/ninja
    \$CMAKE -S /w/android/native -B /w/work/build-arm64 -G Ninja \
      -DCMAKE_MAKE_PROGRAM=\$NINJA \
      -DCMAKE_TOOLCHAIN_FILE=\$NDK/build/cmake/android.toolchain.cmake \
      -DANDROID_ABI=arm64-v8a \
      -DANDROID_PLATFORM=android-29 \
      -DSIMS_LAZY_JIT=$LAZY_FLAG \
      -DSIMS_JIT_LIB=/w/work/jit-android/aarch64-linux-android/release/libacjit.a \
      $GEN_ARG
    \$NINJA -C /w/work/build-arm64
    mkdir -p /w/android/app/src/main/jniLibs/arm64-v8a
    cp /w/work/build-arm64/libsimsrecomp.so /w/android/app/src/main/jniLibs/arm64-v8a/
    if [ -d /w/work/build-arm64/adrenotools ]; then
      find /w/work/build-arm64/adrenotools -name '*.so' -exec cp {} /w/android/app/src/main/jniLibs/arm64-v8a/ \;
    fi
    if [ -f /w/third_party/turnip/libvulkan_turnip.so ]; then
      cp /w/third_party/turnip/libvulkan_turnip.so /w/android/app/src/main/jniLibs/arm64-v8a/
    fi
"

echo "==> [3/3] Packaging, 16-KiB aligning, and v2+v3 signing APK..."
docker run --rm -v "$ROOT:/w" "$IMAGE_ANDROID" bash -lc "
    set -e
    cd /w
    echo 'sdk.dir=/sdk' > android/local.properties
    export GRADLE_USER_HOME=/w/work/gradle ANDROID_USER_HOME=/w/work/android-user HOME=/w/work/home
    mkdir -p \$HOME /w/out /w/work
    rm -rf android/app/build/outputs/apk android/app/build/intermediates/apk
    (cd android && sh ./gradlew --no-daemon assembleRelease)
    VER=\$(sed -n 's/.*versionName = \"\(.*\)\".*/\1/p' android/app/build.gradle.kts)
    KS=/w/work/sims-release.jks
    if [ ! -f \"\$KS\" ]; then
      keytool -genkeypair -v -keystore \"\$KS\" -alias '$KS_ALIAS' -keyalg RSA -keysize 2048 -validity 10000 \
        -storepass '$KS_PASS' -keypass '$KS_PASS' -dname 'CN=SimsLegacyAndroid, O=Plum, C=CH'
    fi
    RAW=android/app/build/outputs/apk/release/app-release-unsigned.apk
    ALIGNED=/w/work/app-aligned.apk
    OUT=\"/w/out/SimsLegacy-Android-\${VER}-$SUFFIX.apk\"
    /sdk/build-tools/35.0.0/zipalign -f -P 16 4 \"\$RAW\" \"\$ALIGNED\"
    /sdk/build-tools/35.0.0/apksigner sign \
      --ks \"\$KS\" --ks-key-alias '$KS_ALIAS' --ks-pass 'pass:$KS_PASS' --key-pass 'pass:$KS_PASS' \
      --v1-signing-enabled false --v2-signing-enabled true --v3-signing-enabled true --v4-signing-enabled false \
      --out \"\$OUT\" \"\$ALIGNED\"
    /sdk/build-tools/35.0.0/zipalign -c -P 16 4 \"\$OUT\"
    /sdk/build-tools/35.0.0/apksigner verify --print-certs \"\$OUT\"
    rm -f \"\$ALIGNED\" \"\${OUT}.idsig\"
    (cd /w/out && sha256sum \"\$(basename \"\$OUT\")\" > SHA256SUMS.txt)
    ls -lh \"\$OUT\"
"

echo "==> Done! Check $ROOT/out/"

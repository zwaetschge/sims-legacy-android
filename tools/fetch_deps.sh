#!/bin/sh
# Fetch open-source third-party build dependencies into third_party/ (never committed):
#   - libadrenotools (BSD-2-Clause, custom Vulkan driver loader)
#   - Mesa Turnip v26.0.0-R8 GMEM (MIT, optional bundled Vulkan driver for Adreno 6xx GPUs)
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
TP="$ROOT/third_party"

mkdir -p "$TP"
cd "$TP"

if [ ! -d libadrenotools/.git ]; then
  echo "==> Fetching libadrenotools..."
  git clone -q --depth 1 --recursive https://github.com/bylaws/libadrenotools.git libadrenotools
fi

if [ ! -f turnip/libvulkan_turnip.so ]; then
  echo "==> Fetching Mesa Turnip v26.0.0-R8 GMEM..."
  mkdir -p turnip
  TMPZIP=$(mktemp /tmp/turnip.XXXXXX.zip)
  if curl -fsSL -o "$TMPZIP" "https://github.com/K11MCH1/AdrenoToolsDrivers/releases/download/v26.0.0-rc08/Turnip_v26.0.0_R8_Gmem.zip"; then
    python3 -c 'import zipfile, sys; z=zipfile.ZipFile(sys.argv[1]); n=[x for x in z.namelist() if x.endswith(".so")][0]; open(sys.argv[2],"wb").write(z.read(n))' "$TMPZIP" turnip/libvulkan_turnip.so
  else
    echo "warning: could not fetch Turnip ZIP; continuing without bundled Turnip"
  fi
  rm -f "$TMPZIP"
fi

echo "==> third_party ready"

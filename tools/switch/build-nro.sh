#!/usr/bin/env bash
# Build PSBox Nintendo Switch prototype (.nro) using Docker devkitpro/devkita64.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT_DIR="$REPO_ROOT/build-switch"
GEN_DIR="$OUT_DIR/generated"
ROMFS_DIR="$OUT_DIR/romfs/fonts"

mkdir -p "$GEN_DIR" "$ROMFS_DIR"

# Stage fonts in RomFS (including NanumGothic-Regular.ttf for Korean Hangul).
cp -f "$REPO_ROOT/assets/fonts/Inter-Regular.ttf" "$ROMFS_DIR/"
cp -f "$REPO_ROOT/assets/fonts/Inter-SemiBold.ttf" "$ROMFS_DIR/"
cp -f "$REPO_ROOT/assets/fonts/Inter-Bold.ttf" "$ROMFS_DIR/"
if [[ -f "$REPO_ROOT/assets/fonts/NanumGothic-Regular.ttf" ]]; then
    cp -f "$REPO_ROOT/assets/fonts/NanumGothic-Regular.ttf" "$ROMFS_DIR/"
fi

# Generate embedded C++ byte arrays for Inter fonts and PixelLab icons.
python3 - "$REPO_ROOT" "$GEN_DIR" <<'PY'
import os, sys

repo, gen = sys.argv[1], sys.argv[2]
items = [
    ("assets/fonts/Inter-Regular.ttf", "xc_builtin_font_Regular", "font_Regular.cpp"),
    ("assets/fonts/Inter-SemiBold.ttf", "xc_builtin_font_SemiBold", "font_SemiBold.cpp"),
    ("assets/fonts/Inter-Bold.ttf", "xc_builtin_font_Bold", "font_Bold.cpp"),
    ("assets/icons/kbm.png", "xc_icon_kbm_png", "icon_kbm_png.cpp"),
    ("assets/icons/pad.png", "xc_icon_pad_png", "icon_pad_png.cpp"),
    ("assets/icons/star.png", "xc_icon_star_png", "icon_star_png.cpp"),
    ("assets/icons/gear.png", "xc_icon_gear_png", "icon_gear_png.cpp"),
    ("assets/icons/store_steam.png", "xc_icon_store_steam_png", "icon_store_steam_png.cpp"),
    ("assets/icons/store_xbox.png", "xc_icon_store_xbox_png", "icon_store_xbox_png.cpp"),
    ("assets/icons/store_epic.png", "xc_icon_store_epic_png", "icon_store_epic_png.cpp"),
    ("assets/icons/store_gog.png", "xc_icon_store_gog_png", "icon_store_gog_png.cpp"),
    ("assets/icons/store_ubisoft.png", "xc_icon_store_ubisoft_png", "icon_store_ubisoft_png.cpp"),
    ("assets/icons/store_ea.png", "xc_icon_store_ea_png", "icon_store_ea_png.cpp"),
    ("assets/icons/store_battlenet.png", "xc_icon_store_battlenet_png", "icon_store_battlenet_png.cpp"),
    ("assets/icons/store_gaijin.png", "xc_icon_store_gaijin_png", "icon_store_gaijin_png.cpp"),
]

for rel, sym, out_name in items:
    src = os.path.join(repo, rel)
    dst = os.path.join(gen, out_name)
    if os.path.exists(dst) and os.path.getmtime(dst) >= os.path.getmtime(src):
        continue
    data = open(src, "rb").read() + b"\x00"
    with open(dst, "w") as f:
        f.write("#include <cstddef>\n")
        f.write(f"extern const unsigned char {sym}[] = {{\n")
        for i in range(0, len(data), 16):
            chunk = ",".join(f"0x{b:02x}" for b in data[i:i+16])
            f.write(f"    {chunk},\n")
        f.write("};\n")
        f.write(f"extern const std::size_t {sym}_size = {len(data)};\n")
    print(f"Embedded {rel} -> {out_name} ({len(data)} bytes)")
PY

# Compile inside devkitpro/devkita64 container.
docker run --rm \
    -u "$(id -u):$(id -g)" \
    -v "$REPO_ROOT":/work \
    -w /work/switch \
    devkitpro/devkita64 \
    make -j"$(nproc)"

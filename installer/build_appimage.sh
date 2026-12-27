#!/usr/bin/env bash
# Build a portable x86_64 AppImage for Spider-Man (2000) HD Recomp (VenomProject)
# Usage: ./installer/build_appimage.sh [BUILD_DIR] [OUT_DIR]
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="${1:-$REPO_ROOT/build}"
OUT_DIR="${2:-$REPO_ROOT/dist}"
TOOLS_DIR="${TOOLS_DIR:-$HOME/tools}"
APPDIR="${APPDIR_STAGE:-$BUILD_DIR/AppDir}"

mkdir -p "$TOOLS_DIR" "$OUT_DIR"

if [ ! -x "$BUILD_DIR/SpideyLauncher" ] || [ ! -x "$BUILD_DIR/SpideyHDRecomp" ]; then
    echo "Error: Build SpideyLauncher and SpideyHDRecomp first in $BUILD_DIR" >&2
    exit 1
fi
if [ ! -f "$REPO_ROOT/decompressed_rdram.bin" ]; then
    echo "Error: Missing $REPO_ROOT/decompressed_rdram.bin" >&2
    exit 1
fi

if [ ! -x "$TOOLS_DIR/linuxdeploy-x86_64.AppImage" ]; then
    curl -fsSL -o "$TOOLS_DIR/linuxdeploy-x86_64.AppImage" \
      "https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage"
    chmod +x "$TOOLS_DIR/linuxdeploy-x86_64.AppImage"
fi
if [ ! -x "$TOOLS_DIR/appimagetool-x86_64.AppImage" ]; then
    curl -fsSL -o "$TOOLS_DIR/appimagetool-x86_64.AppImage" \
      "https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage"
    chmod +x "$TOOLS_DIR/appimagetool-x86_64.AppImage"
fi

ICON_PNG="$BUILD_DIR/venomproject.png"
python3 - "$REPO_ROOT/assets/venom.ico" "$ICON_PNG" <<'PY'
import struct, sys
data = open(sys.argv[1], "rb").read()
_, _, count = struct.unpack_from("<HHH", data, 0)
best = None
for i in range(count):
    w, h, cols, res, planes, bpp, size, offset = struct.unpack_from("<BBBBHHII", data, 6 + i * 16)
    chunk = data[offset:offset + size]
    if chunk.startswith(b"\x89PNG\r\n\x1a\n"):
        rw = 256 if w == 0 else w
        if best is None or rw > best[0]:
            best = (rw, chunk)
if best is None:
    raise SystemExit("No PNG icon entry found inside assets/venom.ico")
open(sys.argv[2], "wb").write(best[1])
PY

rm -rf "$APPDIR"
mkdir -p \
    "$APPDIR/usr/bin" \
    "$APPDIR/usr/lib" \
    "$APPDIR/usr/share/VenomProject/assets/game_ui" \
    "$APPDIR/usr/share/VenomProject/config" \
    "$APPDIR/usr/share/applications" \
    "$APPDIR/usr/share/icons/hicolor/256x256/apps"

cp "$BUILD_DIR/SpideyLauncher" "$APPDIR/usr/bin/SpideyLauncher"
cp "$BUILD_DIR/SpideyHDRecomp" "$APPDIR/usr/bin/SpideyHDRecomp"
chmod +x "$APPDIR/usr/bin/SpideyLauncher" "$APPDIR/usr/bin/SpideyHDRecomp"

cp "$REPO_ROOT/decompressed_rdram.bin" "$APPDIR/usr/share/VenomProject/decompressed_rdram.bin"
cp "$REPO_ROOT/assets/launcher_bg.jpg" "$APPDIR/usr/share/VenomProject/assets/launcher_bg.jpg"
if [ -d "$REPO_ROOT/assets/game_ui" ]; then
    cp -a "$REPO_ROOT/assets/game_ui/." "$APPDIR/usr/share/VenomProject/assets/game_ui/"
fi
if [ -f "$REPO_ROOT/config/mods.json" ]; then
    cp "$REPO_ROOT/config/mods.json" "$APPDIR/usr/share/VenomProject/config/mods.json"
fi

cp "$ICON_PNG" "$APPDIR/usr/share/icons/hicolor/256x256/apps/venomproject.png"
cp "$ICON_PNG" "$APPDIR/venomproject.png"
ln -sf venomproject.png "$APPDIR/.DirIcon"

cat > "$APPDIR/usr/share/applications/venomproject.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=Spider-Man (2000) HD Recomp
Comment=Static N64 Recompilation of Spider-Man (2000) powered by RT64
Exec=SpideyLauncher
Icon=venomproject
Categories=Game;ActionGame;
Terminal=false
EOF
cp "$APPDIR/usr/share/applications/venomproject.desktop" "$APPDIR/venomproject.desktop"

export APPIMAGE_EXTRACT_AND_RUN=1
export NO_STRIP=1
"$TOOLS_DIR/linuxdeploy-x86_64.AppImage" \
    --appdir "$APPDIR" \
    --executable "$APPDIR/usr/bin/SpideyLauncher" \
    --executable "$APPDIR/usr/bin/SpideyHDRecomp" \
    --desktop-file "$APPDIR/usr/share/applications/venomproject.desktop" \
    --icon-file "$ICON_PNG"

# Keep host Vulkan, X11/Wayland, GTK3, audio, systemd, and glibc/libstdc++ drivers unbundled
for pat in \
    'libvulkan.so*' 'libGL*.so*' 'libEGL*.so*' 'libdrm*.so*' 'libgbm*.so*' \
    'libX*.so*' 'libxcb*.so*' 'libwayland*.so*' 'libxkbcommon.so*' \
    'libgtk*.so*' 'libgdk*.so*' 'libglib*.so*' 'libgobject*.so*' 'libgio*.so*' 'libgmodule*.so*' \
    'libpango*.so*' 'libcairo*.so*' 'libatk*.so*' 'libatspi*.so*' 'libepoxy*.so*' 'libharfbuzz*.so*' \
    'libfontconfig*.so*' 'libfreetype*.so*' 'libpixman*.so*' 'libpng*.so*' 'libglycin*.so*' \
    'libgraphite2*.so*' 'libthai*.so*' 'libdatrie*.so*' 'liblcms2*.so*' 'libbrotli*.so*' 'libbz2*.so*' \
    'libpcre2*.so*' 'libffi*.so*' 'libselinux*.so*' 'libmount*.so*' 'libblkid*.so*' 'libapparmor*.so*' 'libseccomp*.so*' \
    'libasound*.so*' 'libpulse*.so*' 'libdbus*.so*' 'libsystemd*.so*' 'libasyncns*.so*' \
    'libsndfile*.so*' 'libFLAC*.so*' 'libvorbis*.so*' 'libopus*.so*' 'libogg*.so*' 'libmpg123*.so*' 'libmp3lame*.so*' \
    'libc.so*' 'libm.so*' 'libdl.so*' 'libpthread*.so*' 'libstdc++*.so*' 'libgcc_s*.so*' 'libatomic*.so*'; do
    rm -f "$APPDIR/usr/lib/"$pat 2>/dev/null || true
done

rm -f "$APPDIR/AppRun"
cat > "$APPDIR/AppRun" <<'EOF'
#!/usr/bin/env bash
set -e
HERE="$(dirname "$(readlink -f "${0}")")"
export APPDIR="$HERE"
export LD_LIBRARY_PATH="${HERE}/usr/lib:${LD_LIBRARY_PATH:-}"
if [ "${1:-}" = "--game" ]; then
    shift
    exec "${HERE}/usr/bin/SpideyHDRecomp" "$@"
fi
exec "${HERE}/usr/bin/SpideyLauncher" "$@"
EOF
chmod +x "$APPDIR/AppRun"

OUT_APPIMAGE="$OUT_DIR/SpideyHDRecomp-x86_64.AppImage"
rm -f "$OUT_APPIMAGE"
ARCH=x86_64 "$TOOLS_DIR/appimagetool-x86_64.AppImage" --no-appstream "$APPDIR" "$OUT_APPIMAGE"
chmod +x "$OUT_APPIMAGE"
ls -lh "$OUT_APPIMAGE"
sha256sum "$OUT_APPIMAGE"

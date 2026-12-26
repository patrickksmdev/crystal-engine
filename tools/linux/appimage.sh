#!/usr/bin/env bash
# Builds build/dist/CrystalEngine-<version>-x86_64.AppImage (or stops with a ready AppDir
# if appimagetool is not installed).
# Contains NO game code, assets, saves, or libcrystal_game.so.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
VERSION="${1:-$(git -C "$ROOT" describe --tags --abbrev=0 2>/dev/null || echo v0.1.0)}"
ARCH="$(uname -m)"
BUILD_DIR="$ROOT/build"
DIST_DIR="$BUILD_DIR/dist"
APPDIR="$DIST_DIR/CrystalEngine.AppDir"
OUT_APPIMAGE="$DIST_DIR/CrystalEngine-${VERSION}-${ARCH}.AppImage"

EXE="$BUILD_DIR/crystal_engine"
if [ ! -x "$EXE" ]; then
    echo "ERROR: $EXE not found. Build crystal_engine first:"
    echo "  cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --target crystal_engine -j\$(nproc)"
    exit 1
fi

echo "==> Preparing AppDir at $APPDIR"
rm -rf "$APPDIR"
mkdir -p "$APPDIR/usr/bin" "$APPDIR/usr/lib" "$APPDIR/usr/share/crystal-engine"

install -m 755 "$EXE" "$APPDIR/usr/bin/crystal_engine"
install -m 755 "$ROOT/tools/linux/AppRun" "$APPDIR/AppRun"
install -m 644 "$ROOT/tools/linux/crystal-engine.desktop" "$APPDIR/io.github.patrickksmdev.CrystalEngine.desktop"
mkdir -p "$APPDIR/usr/share/applications"
install -m 644 "$ROOT/tools/linux/crystal-engine.desktop" "$APPDIR/usr/share/applications/io.github.patrickksmdev.CrystalEngine.desktop"
if [ -f "$ROOT/tools/linux/crystal-engine.svg" ]; then
    install -m 644 "$ROOT/tools/linux/crystal-engine.svg" "$APPDIR/crystal-engine.svg"
fi
if [ -f "$ROOT/tools/linux/crystal-engine.png" ]; then
    install -m 644 "$ROOT/tools/linux/crystal-engine.png" "$APPDIR/crystal-engine.png"
    mkdir -p "$APPDIR/usr/share/icons/hicolor/256x256/apps"
    install -m 644 "$ROOT/tools/linux/crystal-engine.png" "$APPDIR/usr/share/icons/hicolor/256x256/apps/crystal-engine.png"
    ln -sf crystal-engine.png "$APPDIR/.DirIcon"
fi
if [ -f "$ROOT/recomplauncher.json" ]; then
    install -m 644 "$ROOT/recomplauncher.json" "$APPDIR/recomplauncher.json"
fi

# Ship the generator scripts and minimal headers (no game files or generated C sources)
cp -a "$ROOT/tools" "$APPDIR/usr/share/crystal-engine/tools"
rm -rf "$APPDIR/usr/share/crystal-engine/tools/__pycache__" \
       "$APPDIR/usr/share/crystal-engine/tools/linux"
mkdir -p "$APPDIR/usr/share/crystal-engine/runtime/src"
cp -a "$ROOT"/runtime/src/*.h "$APPDIR/usr/share/crystal-engine/runtime/src/"
cp -a "$ROOT/CMakeLists.txt" "$APPDIR/usr/share/crystal-engine/CMakeLists.txt"

# Bundle pure-Python packages with ctypes native libs (unicorn, capstone) from .venv
SITE_PKGS="$(ls -d "$ROOT"/.venv/lib/python*/site-packages "$ROOT"/../.venv/lib/python*/site-packages 2>/dev/null | head -n 1 || true)"
if [ -n "$SITE_PKGS" ]; then
    echo "==> Bundling Python packages (unicorn, capstone)"
    mkdir -p "$APPDIR/usr/share/crystal-engine/pylibs"
    for pkg in unicorn capstone capstone.libs; do
        if [ -d "$SITE_PKGS/$pkg" ]; then
            cp -a "$SITE_PKGS/$pkg" "$APPDIR/usr/share/crystal-engine/pylibs/"
        fi
    done
    find "$APPDIR/usr/share/crystal-engine/pylibs" -name '__pycache__' -type d -exec rm -rf {} + 2>/dev/null || true
else
    echo "WARNING: .venv site-packages not found; AppImage users will need unicorn/capstone installed."
fi

# Copy non-system shared libraries needed by crystal_engine (SDL2, FFmpeg, etc.).
# Core system/graphics libs stay on the host for driver compatibility.
skip_lib() {
    case "$1" in
        libc.so*|libm.so*|libdl.so*|librt.so*|libpthread.so*|libresolv.so*|libgcc_s.so*|libstdc++.so*|\
        ld-linux*.so*|libvulkan.so*|libGL*.so*|libEGL*.so*|libwayland*.so*|libX11*.so*|libXext*.so*|\
        libXcursor*.so*|libXi*.so*|libXrandr*.so*|libXss*.so*|libXfixes*.so*|libxcb*.so*|libxkb*.so*|\
        libdrm*.so*|libgbm*.so*|libasound*.so*|libpulse*.so*|libpipewire*.so*|libdbus*.so*|\
        libfontconfig*.so*|libfreetype*.so*|libudev*.so*|libsystemd*.so*)
            return 0 ;;
        *) return 1 ;;
    esac
}

echo "==> Bundling portable shared libraries"
ldd "$EXE" | awk '/=> \// { print $1, $3 }' | while read -r soname path; do
    if skip_lib "$soname"; then
        continue
    fi
    if [ -f "$path" ]; then
        cp -L "$path" "$APPDIR/usr/lib/$soname" 2>/dev/null || true
    fi
done

echo "==> AppDir ready: $APPDIR"
du -sh "$APPDIR"

APPIMAGETOOL=""
if command -v appimagetool >/dev/null 2>&1; then
    APPIMAGETOOL="appimagetool"
elif [ -x "$ROOT/tools/linux/appimagetool-${ARCH}.AppImage" ]; then
    APPIMAGETOOL="$ROOT/tools/linux/appimagetool-${ARCH}.AppImage"
fi

if [ -n "$APPIMAGETOOL" ]; then
    echo "==> Building $OUT_APPIMAGE"
    APPIMAGE_EXTRACT_AND_RUN=1 ARCH="$ARCH" "$APPIMAGETOOL" "$APPDIR" "$OUT_APPIMAGE"
    ls -lh "$OUT_APPIMAGE"
else
    echo ""
    echo "NOTE: appimagetool not found. AppDir is ready at:"
    echo "  $APPDIR"
fi

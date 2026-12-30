#!/bin/bash
set -euo pipefail

echo "================================================================"
echo "  StudioKey Pro — Broadcast Auto Chroma Key Installer (macOS)"
echo "================================================================"

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
OBS_APP="/Applications/OBS.app"
LIBOBS_BIN="$OBS_APP/Contents/Frameworks/libobs.framework/Versions/A/libobs"
INSTALL_DIR="$HOME/Library/Application Support/obs-studio/plugins"
BUNDLE_DIR="$INSTALL_DIR/studiokey-pro.plugin"

if [ ! -f "$LIBOBS_BIN" ]; then
    echo "ERROR: Could not find OBS Studio at $OBS_APP"
    echo "Please install OBS Studio into /Applications first."
    exit 1
fi

if ! command -v clang >/dev/null 2>&1; then
    echo "Xcode Command Line Tools are required. Installing..."
    xcode-select --install
    echo "After installation finishes, re-run this script."
    exit 1
fi

ARCH="$(uname -m)"
OBS_VER="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$OBS_APP/Contents/Info.plist" 2>/dev/null || echo '31.0.0')"
echo "Detected macOS arch : $ARCH"
echo "Detected OBS Studio : v$OBS_VER"

BUILD_TMP="$(mktemp -d /tmp/studiokey-build.XXXXXX)"
trap 'rm -rf "$BUILD_TMP"' EXIT

echo "[1/4] Fetching libobs + simde headers (tiny sparse checkout)..."
OBS_TAG="$OBS_VER"
git clone --depth 1 --filter=blob:none --sparse --branch "$OBS_TAG" \
    https://github.com/obsproject/obs-studio.git "$BUILD_TMP/obs-src" >/dev/null 2>&1 || \
git clone --depth 1 --filter=blob:none --sparse \
    https://github.com/obsproject/obs-studio.git "$BUILD_TMP/obs-src" >/dev/null 2>&1

(
    cd "$BUILD_TMP/obs-src"
    git sparse-checkout set libobs >/dev/null 2>&1
)

# Apple Silicon (arm64) libobs headers require header-only SIMDe (<simde/x86/sse2.h>)
git clone --depth 1 --filter=blob:none --sparse \
    https://github.com/simd-everywhere/simde.git "$BUILD_TMP/simde-src" >/dev/null 2>&1
(
    cd "$BUILD_TMP/simde-src"
    git sparse-checkout set simde >/dev/null 2>&1
)

# Generate minimal obsconfig.h required by libobs headers
cat > "$BUILD_TMP/obs-src/libobs/obsconfig.h" <<EOF
#pragma once
#define OBS_VERSION "$OBS_VER"
#define OBS_DATA_PATH ""
#define OBS_INSTALL_PREFIX ""
#define OBS_PLUGIN_DESTINATION ""
#define OBS_RELATIVE_PREFIX ""
#define OBS_RELEASE_CANDIDATE_MAJOR 0
#define OBS_RELEASE_CANDIDATE_MINOR 0
#define OBS_RELEASE_CANDIDATE_PATCH 0
#define OBS_BETA_MAJOR 0
#define OBS_BETA_MINOR 0
#define OBS_BETA_PATCH 0
EOF

echo "[2/4] Compiling StudioKey Pro native $ARCH OBS plugin..."
mkdir -p "$BUILD_TMP/studiokey-pro.plugin/Contents/MacOS"
mkdir -p "$BUILD_TMP/studiokey-pro.plugin/Contents/Resources/locale"

clang -arch "$ARCH" -O3 -std=c11 -bundle \
    -mmacosx-version-min=11.0 \
    -I"$BUILD_TMP/obs-src/libobs" \
    -I"$BUILD_TMP/simde-src" \
    -I"$SCRIPT_DIR/src" \
    "$SCRIPT_DIR/src/plugin-main.c" \
    "$SCRIPT_DIR/src/studiokey-filter.c" \
    "$SCRIPT_DIR/src/studiokey-analyzer.c" \
    "$SCRIPT_DIR/src/studiokey-uvc-macos.c" \
    "$LIBOBS_BIN" \
    -framework IOKit \
    -framework CoreFoundation \
    -lm \
    -Wl,-rpath,@executable_path/../Frameworks \
    -o "$BUILD_TMP/studiokey-pro.plugin/Contents/MacOS/studiokey-pro"

# Ensure install name points cleanly to OBS's bundled libobs framework
install_name_tool -change \
    "$LIBOBS_BIN" \
    "@rpath/libobs.framework/Versions/A/libobs" \
    "$BUILD_TMP/studiokey-pro.plugin/Contents/MacOS/studiokey-pro" 2>/dev/null || true

echo "[3/4] Packaging plugin bundle & Metal-ready GPU shader..."
cp "$SCRIPT_DIR/cmake/macos/Info.plist.in" "$BUILD_TMP/studiokey-pro.plugin/Contents/Info.plist"
cp "$SCRIPT_DIR/data/studiokey.effect" "$BUILD_TMP/studiokey-pro.plugin/Contents/Resources/studiokey.effect"
cp "$SCRIPT_DIR/data/locale/en-US.ini" "$BUILD_TMP/studiokey-pro.plugin/Contents/Resources/locale/en-US.ini"

codesign --force --deep --sign - "$BUILD_TMP/studiokey-pro.plugin" >/dev/null 2>&1 || true

echo "[4/4] Installing into OBS Studio plugins folder..."
mkdir -p "$INSTALL_DIR"
rm -rf "$BUNDLE_DIR"
cp -R "$BUILD_TMP/studiokey-pro.plugin" "$BUNDLE_DIR"

echo ""
echo "SUCCESS! StudioKey Pro installed to:"
echo "  $BUNDLE_DIR"
echo ""
echo "Next steps:"
echo "  1. Restart OBS Studio."
echo "  2. Right-click your Logitech webcam source -> Filters."
echo "  3. Click '+' -> 'StudioKey Pro (Broadcast Auto Chroma Key)'."
echo "  4. Click 'AUTO KEY (Analyze Screen & Optimize)'!"
echo "  (For even cleaner results, step out of frame for 1 sec and click 'Capture Clean Plate'.)"

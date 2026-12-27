#!/bin/bash
#
# Build "iPod Shuffle Restore.app" (universal arm64 + x86_64), ad-hoc sign it,
# and package a DMG plus a CLI tarball into dist/.
#
# Usage: scripts/build_app.sh
# Requirements: Xcode command line tools (swiftc, codesign, hdiutil, iconutil)
#
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

VERSION="${VERSION:-$(grep -E '^#define ISR_VERSION ' include/isr.h | sed -E 's/.*"([^"]+)".*/\1/')}"
APP_NAME="iPod Shuffle Restore"
APP_DIR="$ROOT/build/$APP_NAME.app"
TMP="$ROOT/build/.tmp"
DIST="$ROOT/dist"
ARCHS="${ARCHS:-arm64 x86_64}"

CFLAGS="-O2 -Wall -Wextra -Wpedantic -std=c11 -Iinclude"
CORE_SRC="src/main.c src/scsi_macos.c src/s5l.c src/zip.c src/inflate.c src/sha256.c src/crc32.c src/plist.c src/ipsw.c src/util.c"

echo "== ipod-shuffle-restore $VERSION =="
rm -rf "$TMP" "$APP_DIR"
mkdir -p "$TMP" "$APP_DIR/Contents/MacOS" "$APP_DIR/Contents/Resources" "$DIST"

gui_bins=()
cli_bins=()

for arch in $ARCHS; do
    echo "-- building $arch --"
    cc $CFLAGS -arch "$arch" -mmacosx-version-min=13.0 \
        -o "$TMP/ipod-shuffle-restore-$arch" $CORE_SRC \
        -framework IOKit -framework CoreFoundation
    xcrun swiftc -O -parse-as-library -swift-version 5 \
        -target "${arch}-apple-macos13.0" \
        app/AppModel.swift app/ContentView.swift app/iPodShuffleRestoreApp.swift \
        -o "$TMP/gui-$arch"
    gui_bins+=("$TMP/gui-$arch")
    cli_bins+=("$TMP/ipod-shuffle-restore-$arch")
done

if [ "${#gui_bins[@]}" -gt 1 ]; then
    lipo -create "${gui_bins[@]}" -output "$APP_DIR/Contents/MacOS/$APP_NAME"
    lipo -create "${cli_bins[@]}" -output "$APP_DIR/Contents/MacOS/ipod-shuffle-restore"
else
    cp "${gui_bins[0]}" "$APP_DIR/Contents/MacOS/$APP_NAME"
    cp "${cli_bins[0]}" "$APP_DIR/Contents/MacOS/ipod-shuffle-restore"
fi

cp app/Info.plist "$APP_DIR/Contents/Info.plist"
plutil -replace CFBundleShortVersionString -string "$VERSION" "$APP_DIR/Contents/Info.plist"
plutil -replace CFBundleVersion -string "$VERSION" "$APP_DIR/Contents/Info.plist"
cp assets/AppIcon.icns "$APP_DIR/Contents/Resources/AppIcon.icns"
chmod +x "$APP_DIR/Contents/MacOS/$APP_NAME" "$APP_DIR/Contents/MacOS/ipod-shuffle-restore"

echo "-- signing (ad-hoc) --"
codesign --force --deep --sign - "$APP_DIR" >/dev/null
codesign --verify --deep --strict "$APP_DIR"

echo "-- packaging DMG --"
DMG_ROOT="$TMP/dmg-root"
rm -rf "$DMG_ROOT"
mkdir -p "$DMG_ROOT"
cp -R "$APP_DIR" "$DMG_ROOT/"
ln -s /Applications "$DMG_ROOT/Applications"
DMG="$DIST/iPod-Shuffle-Restore-${VERSION}.dmg"
rm -f "$DMG"
hdiutil create -volname "$APP_NAME" -srcfolder "$DMG_ROOT" -ov -format UDZO "$DMG" >/dev/null

echo "-- packaging CLI tarball --"
CLI_DIR="$TMP/cli"
mkdir -p "$CLI_DIR"
cp "$APP_DIR/Contents/MacOS/ipod-shuffle-restore" "$CLI_DIR/"
cp LICENSE "$CLI_DIR/" 2>/dev/null || true
cp README.md "$CLI_DIR/" 2>/dev/null || true
CLI_TGZ="$DIST/ipod-shuffle-restore-${VERSION}-macos.tar.gz"
rm -f "$CLI_TGZ"
tar -czf "$CLI_TGZ" -C "$CLI_DIR" .

echo
echo "Built:"
ls -lh "$APP_DIR" >/dev/null
ls -lh "$DMG" "$CLI_TGZ"
echo
shasum -a 256 "$DMG" "$CLI_TGZ"

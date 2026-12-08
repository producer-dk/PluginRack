#!/bin/zsh
# Builds a distributable mac/build/release/dk-plug-in-rack-<version>-mac.dmg (+ .zip). Version: ../VERSION
#
#   ./release.sh                       ad-hoc signed (works on any Mac after "Open" from the right-click menu)
#   DEVELOPER_ID="Developer ID Application: Name (TEAMID)" NOTARY_PROFILE=prof ./release.sh
#                                      Developer ID signed + notarized (opens normally everywhere)
#   (NOTARY_PROFILE: created once with `xcrun notarytool store-credentials prof`)
set -euo pipefail
cd "$(dirname "$0")"

source ../scripts/version.sh
./build.sh
APP="build/$PR_PRODUCT_NAME.app"
VER=$PR_VERSION
OUT=build/release
STAGE=build/release/stage
DMG="$OUT/$PR_PACKAGE_NAME-$VER-mac.dmg"
rm -rf build/release; mkdir -p "$STAGE"

ENT=Resources/PluginRack.entitlements
# ~/Documents syncs with iCloud, which keeps adding attributes (even quarantine) that codesign refuses:
# sign a clean copy outside it.
CLEAN=$(mktemp -d)
trap 'rm -rf "$CLEAN"' EXIT
ditto --noextattr --norsrc "$APP" "$CLEAN/$PR_PRODUCT_NAME.app"
APP="$CLEAN/$PR_PRODUCT_NAME.app"
if [[ -n "${DEVELOPER_ID:-}" ]]; then
  echo "Signing with: $DEVELOPER_ID"
  codesign --force --options runtime --timestamp --sign "$DEVELOPER_ID" "$APP/Contents/MacOS/vst3scan"
  codesign --force --options runtime --timestamp --entitlements "$ENT" --sign "$DEVELOPER_ID" "$APP"
else
  echo "No DEVELOPER_ID: ad-hoc signature (keeps the pinned designated requirement from build.sh)"
fi
codesign --verify --deep --strict "$APP"

# --- Styled DMG: background with install text, fixed icon layout, volume icon ---
VOL="$PR_PRODUCT_NAME $VER"
RW=$OUT/rw.dmg
ditto "$APP" "$STAGE/$PR_PRODUCT_NAME.app"
cp "Resources/Producer dk YouTube.webloc" "$STAGE/"
ln -s /Applications "$STAGE/Applications"
mkdir "$STAGE/.background"
cp Resources/dmg-background.tiff "$STAGE/.background/background.tiff"
cp Resources/AppIcon.icns "$STAGE/.VolumeIcon.icns"
hdiutil detach "/Volumes/$VOL" -quiet 2>/dev/null || true
hdiutil create -volname "$VOL" -srcfolder "$STAGE" -fs HFS+ -format UDRW -size 40m -ov "$RW" >/dev/null
rm -rf build/release/stage
MNT="/Volumes/$VOL"
hdiutil attach "$RW" -readwrite -noverify -noautoopen -mountpoint "$MNT" >/dev/null
SetFile -a C "$MNT" 2>/dev/null || xcrun SetFile -a C "$MNT"
SetFile -a V "$MNT/.VolumeIcon.icns" 2>/dev/null || true
# Finder can take a while to notice a new disk (e.g. with many images mounted): wait for it before styling.
for i in {1..60}; do
  osascript -e "tell application \"Finder\" to exists disk \"$VOL\"" 2>/dev/null | grep -q true && break
  sleep 1
done
# Window 640x400 content; icon positions must match Tools/MakeDMGBackground (renders Resources/dmg-background.tiff).
osascript <<OSA
tell application "Finder"
  tell disk "$VOL"
    open
    set current view of container window to icon view
    set toolbar visible of container window to false
    set statusbar visible of container window to false
    set the bounds of container window to {200, 120, 840, 548}
    set opts to the icon view options of container window
    set arrangement of opts to not arranged
    set icon size of opts to 112
    set text size of opts to 13
    set background picture of opts to file ".background:background.tiff"
    set position of item "$PR_PRODUCT_NAME.app" of container window to {160, 170}
    set position of item "Applications" of container window to {480, 170}
    set position of item "Producer dk YouTube.webloc" of container window to {320, 270}
    update without registering applications
    delay 1
    close
    open
    set toolbar visible of container window to false
    set statusbar visible of container window to false
    set the bounds of container window to {200, 120, 840, 548}
    delay 1
    close
  end tell
end tell
OSA
rm -rf "$MNT/.fseventsd"
chmod -Rf go-w "$MNT" 2>/dev/null || true
sync
hdiutil detach "$MNT" -quiet || { sleep 2; hdiutil detach "$MNT" -force -quiet; }
hdiutil convert "$RW" -format UDZO -imagekey zlib-level=9 -ov -o "$DMG" >/dev/null
rm -f "$RW"

if [[ -n "${DEVELOPER_ID:-}" ]]; then
  codesign --force --timestamp --sign "$DEVELOPER_ID" "$DMG"
  if [[ -n "${NOTARY_PROFILE:-}" ]]; then
    xcrun notarytool submit "$DMG" --keychain-profile "$NOTARY_PROFILE" --wait
    xcrun stapler staple "$DMG"
  fi
fi
( cd "$OUT" && ditto -c -k --keepParent "../$PR_PRODUCT_NAME.app" "$PR_PACKAGE_NAME-$VER-mac.zip" )
shasum -a 256 "$DMG" "$OUT/$PR_PACKAGE_NAME-$VER-mac.zip"
echo "Release: $DMG"

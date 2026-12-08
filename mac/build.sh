#!/bin/zsh
# Builds "mac/build/dk PLUG-IN-RACK.app" (Apple Silicon, ad-hoc signed) with AU + VST3 hosting.
set -euo pipefail
cd "$(dirname "$0")"
source ../scripts/version.sh

./build_vst3.sh

APP="build/$PR_PRODUCT_NAME.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"

BRIDGE=../shared/vst3host/vst3host.h
LINK=(build/obj/libvst3host.a -lc++ -framework Cocoa -framework CoreFoundation)

# APP_STORE=1 (mac/app-store/build-app-store.sh) leaves out the in-app updater: the App Store updates that build.
SWIFT_DEFS=()
[[ -n "${APP_STORE:-}" ]] && SWIFT_DEFS=(-D APP_STORE)
swiftc -O -parse-as-library -swift-version 5 $SWIFT_DEFS \
  -target arm64-apple-macos14.4 \
  -import-objc-header $BRIDGE \
  -framework AVFoundation -framework AudioToolbox -framework CoreAudio \
  -framework CoreAudioKit -framework SwiftUI -framework AppKit \
  Sources/*.swift -Xlinker build/obj/libvst3host.a -lc++ -framework Cocoa \
  -o "$APP/Contents/MacOS/PluginRack"

clang -O2 -arch arm64 -mmacosx-version-min=14.4 -I../shared/vst3host Tools/vst3scan.c $LINK -o "$APP/Contents/MacOS/vst3scan"

# Offline plugin test harness (not part of the app).
swiftc -O -swift-version 5 -target arm64-apple-macos14.4 \
  -import-objc-header $BRIDGE \
  Sources/SystemAudioEngine.swift Sources/CoreAudioUtil.swift Tests/main.swift \
  -Xlinker build/obj/libvst3host.a -lc++ -framework Cocoa -o build/chaintest

cp Info.plist "$APP/Contents/Info.plist"
/usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString $PR_VERSION" -c "Set :CFBundleVersion $PR_BUILD" "$APP/Contents/Info.plist"
cp Resources/AppIcon.icns "$APP/Contents/Resources/AppIcon.icns"
# en / ko: the system audio permission text (and standard macOS menus) follow the system language
# ditto without attributes: files in ~/Documents carry iCloud/quarantine attributes that codesign refuses.
for l in en ko; do ditto --noextattr --norsrc Resources/$l.lproj "$APP/Contents/Resources/$l.lproj"; done
# ~/Documents syncs with iCloud, which keeps putting Finder attributes on the bundle that codesign refuses:
# sign a clean copy outside it, then put it back.
SIGNDIR=$(mktemp -d)
ditto --noextattr --norsrc "$APP" "$SIGNDIR/app.app"
codesign --force --sign - "$SIGNDIR/app.app/Contents/MacOS/vst3scan"
# Ad-hoc signatures change every build; pinning the designated requirement to the bundle ID keeps
# macOS privacy permissions (system audio recording) attached to the app across rebuilds.
codesign --force --sign - -r='designated => identifier "local.pluginrack.app"' "$SIGNDIR/app.app"
rm -rf "$APP"
ditto --noextattr --norsrc "$SIGNDIR/app.app" "$APP"
rm -rf "$SIGNDIR"
echo "Built $APP ($PR_VERSION build $PR_BUILD)"

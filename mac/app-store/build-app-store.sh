#!/bin/zsh
# Builds the Mac App Store package: mac/build/app-store/dk-plug-in-rack-<version>-appstore.pkg
#
#   TEAM_ID=7BYE47NT84 BUNDLE_ID=com.producerdk.pluginrack \
#   PROFILE=~/Downloads/dk_PLUG_IN_RACK_Mac_App_Store.provisionprofile \
#   mac/app-store/build-app-store.sh
#
# Needs, in the login keychain: an "Apple Distribution" (or "3rd Party Mac Developer Application") certificate and a
# "Mac Installer Distribution" (or "3rd Party Mac Developer Installer") certificate for TEAM_ID, and a Mac App Store
# provisioning profile for BUNDLE_ID. Upload the .pkg with Transporter, or:
#   xcrun altool --upload-package <pkg> -t macos --apiKey <KEY_ID> --apiIssuer <ISSUER_ID>   (key in ~/.appstoreconnect/private_keys)
#
# The store build runs in the App Sandbox: AUs load out of process (iLok/PACE plugins keep working there), VST3 is
# not offered (see RackModel.sandboxed), so the VST3 scanner is left out of the bundle.
set -euo pipefail
cd "$(dirname "$0")/.."
source ../scripts/version.sh

: ${TEAM_ID:?set TEAM_ID (Apple Developer team id)}
: ${BUNDLE_ID:?set BUNDLE_ID (the App Store Connect bundle id)}
: ${PROFILE:?set PROFILE (Mac App Store .provisionprofile)}
APP_SIGN=${APP_SIGN:-"Apple Distribution"}
INSTALLER_SIGN=${INSTALLER_SIGN:-"3rd Party Mac Developer Installer"}

APP_STORE=1 ./build.sh   # without the in-app updater (the App Store updates this build)
OUT=build/app-store
APP="$OUT/$PR_PRODUCT_NAME.app"
PKG="$OUT/$PR_PACKAGE_NAME-$PR_VERSION-appstore.pkg"
rm -rf "$OUT"; mkdir -p "$OUT"
ditto --noextattr --norsrc "build/$PR_PRODUCT_NAME.app" "$APP"
rm -f "$APP/Contents/MacOS/vst3scan"

INFO="$APP/Contents/Info.plist"
/usr/libexec/PlistBuddy -c "Set :CFBundleIdentifier $BUNDLE_ID" "$INFO"
/usr/libexec/PlistBuddy -c "Delete :ITSAppUsesNonExemptEncryption" "$INFO" 2>/dev/null || true
/usr/libexec/PlistBuddy -c "Add :ITSAppUsesNonExemptEncryption bool false" "$INFO"
cp "$PROFILE" "$APP/Contents/embedded.provisionprofile"

# App Store entitlements = sandbox entitlements + the app/team identifiers the provisioning profile grants.
ENT="$OUT/app.entitlements"
cp app-store/AppStore.entitlements "$ENT"
/usr/libexec/PlistBuddy -c "Add :com.apple.application-identifier string $TEAM_ID.$BUNDLE_ID" \
                        -c "Add :com.apple.developer.team-identifier string $TEAM_ID" "$ENT"

# App Store processing rejects extended attributes inside the bundle (error 91109), e.g. the quarantine flag on a
# provisioning profile from ~/Downloads. Strip them all before signing.
# Sign outside ~/Documents: iCloud keeps adding Finder attributes there, which codesign refuses.
SIGNDIR=$(mktemp -d)
trap 'rm -rf "$SIGNDIR"' EXIT
ditto --noextattr --norsrc "$APP" "$SIGNDIR/$PR_PRODUCT_NAME.app"
APP="$SIGNDIR/$PR_PRODUCT_NAME.app"
xattr -cr "$APP"
codesign --force --timestamp --sign "$APP_SIGN" --entitlements "$ENT" "$APP"
codesign --verify --deep --strict "$APP"
productbuild --component "$APP" /Applications --sign "$INSTALLER_SIGN" "$PKG"
pkgutil --check-signature "$PKG" | head -3
echo "App Store package: $PKG"

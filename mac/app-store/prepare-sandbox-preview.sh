#!/bin/bash
# Ad-hoc-signed sandboxed copy of the app for testing the Mac App Store build locally (same entitlements and bundle
# layout as build-app-store.sh, separate bundle id so its settings and permissions stay apart). Does not launch it.
#   mac/app-store/prepare-sandbox-preview.sh "mac/build/dk PLUG-IN-RACK.app" "/tmp/Sandbox Preview.app"
set -euo pipefail
if [[ $# -ne 2 ]]; then
    echo "Usage: $0 <built app bundle> <new output app path>" >&2
    exit 2
fi

src=$1
dest=$2
here=$(cd "$(dirname "$0")" && pwd)
[[ -f "$src/Contents/Info.plist" && ! -e "$dest" ]]
[[ "$dest" == *.app ]]

temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
preview="$temp/Preview.app"
ditto --noextattr --norsrc "$src" "$preview"
rm -f "$preview/Contents/MacOS/vst3scan"
info="$preview/Contents/Info.plist"
/usr/libexec/PlistBuddy -c 'Set :CFBundleIdentifier local.pluginrack.app.sandboxpreview' \
    -c 'Set :CFBundleDisplayName dk PLUG-IN-RACK Sandbox Preview' "$info"
codesign --force --sign - --entitlements "$here/AppStore.entitlements" "$preview"
codesign --verify --deep --strict "$preview"
ditto --noextattr --norsrc "$preview" "$dest"

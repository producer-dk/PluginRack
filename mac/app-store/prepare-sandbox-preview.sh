#!/bin/bash
# Ad-hoc-signed copy for testing App Sandbox compatibility. Does not launch the app.
set -euo pipefail
if [[ $# -ne 2 ]]; then
    echo "Usage: $0 <built app bundle> <new output app path>" >&2
    exit 2
fi

src=$1
dest=$2
here=$(cd "$(dirname "$0")" && pwd)
[[ -f "$src/Contents/Info.plist" && -x "$src/Contents/MacOS/vst3scan" && ! -e "$dest" ]]
[[ "$dest" == *.app ]]

temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
preview="$temp/Preview.app"
ditto --noextattr --norsrc "$src" "$preview"
info="$preview/Contents/Info.plist"
/usr/libexec/PlistBuddy -c 'Set :CFBundleIdentifier local.pluginrack.app.sandboxpreview' \
    -c 'Set :CFBundleDisplayName dk PLUG-IN-RACK Sandbox Preview' "$info"
codesign --force --sign - --identifier local.pluginrack.app.sandboxpreview.vst3scan \
    --entitlements "$here/Scanner.entitlements" "$preview/Contents/MacOS/vst3scan"
codesign --force --sign - --entitlements "$here/SandboxPreview.entitlements" "$preview"
codesign --verify --deep --strict "$preview"
ditto --noextattr --norsrc "$preview" "$dest"

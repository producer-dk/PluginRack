#!/bin/zsh
# Regenerates every app icon from shared/tools/MakeIcon (the "dk" logo):
#   shared/resources/icon-1024.png -> mac/Resources/AppIcon.icns + windows/res/app.ico
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf -- "${tmp:?}"' EXIT
swiftc -O shared/tools/MakeIcon/main.swift -o "$tmp/makeicon"
"$tmp/makeicon" shared/resources/icon-1024.png
mkdir "$tmp/AppIcon.iconset"
for s in 16 32 128 256 512; do
  sips -z $s $s shared/resources/icon-1024.png --out "$tmp/AppIcon.iconset/icon_${s}x${s}.png" >/dev/null
  sips -z $((s*2)) $((s*2)) shared/resources/icon-1024.png --out "$tmp/AppIcon.iconset/icon_${s}x${s}@2x.png" >/dev/null
done
iconutil -c icns "$tmp/AppIcon.iconset" -o mac/Resources/AppIcon.icns
for s in 16 20 24 32 40 48 64 128 256; do sips -z $s $s shared/resources/icon-1024.png --out "$tmp/ico$s.png" >/dev/null; done
python3 - "$tmp" windows/res/app.ico <<'PY'
import struct, sys, os
d, out = sys.argv[1], sys.argv[2]
sizes = [16, 20, 24, 32, 40, 48, 64, 128, 256]
imgs = [open(os.path.join(d, f"ico{s}.png"), "rb").read() for s in sizes]
hdr = struct.pack("<HHH", 0, 1, len(sizes)); off = 6 + 16 * len(sizes); ent = b""
for s, b in zip(sizes, imgs):
    ent += struct.pack("<BBBBHHII", s % 256, s % 256, 0, 0, 1, 32, len(b), off); off += len(b)
open(out, "wb").write(hdr + ent + b"".join(imgs))
PY
echo "Icons updated: mac/Resources/AppIcon.icns, windows/res/app.ico"

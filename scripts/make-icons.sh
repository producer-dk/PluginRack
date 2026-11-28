#!/bin/zsh
# Regenerates bundled icons from the checked-in app artwork:
#   shared/resources/icon-1024.png -> mac/Resources/AppIcon.icns + windows/res/app.ico
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf -- "${tmp:?}"' EXIT
for size in 16 20 24 32 40 48 64 128 256 512; do
  sips -z "$size" "$size" shared/resources/icon-1024.png --out "$tmp/$size.png" >/dev/null
done
cp shared/resources/icon-1024.png "$tmp/1024.png"

python3 - "$tmp" <<'PYTHON'
import struct
import sys
from pathlib import Path

icons = Path(sys.argv[1])

# ICNS stores standard and Retina PNGs as separate chunks.
mac_sizes = [
    (b"ic10", 1024), (b"ic09", 512), (b"ic08", 256), (b"ic07", 128),
    (b"icp5", 32), (b"icp4", 16), (b"ic14", 512), (b"ic13", 256),
    (b"ic12", 64), (b"ic11", 32),
]
mac_chunks = []
for kind, size in mac_sizes:
    image = (icons / f"{size}.png").read_bytes()
    mac_chunks.append(struct.pack(">4sI", kind, len(image) + 8) + image)
mac_data = b"".join(mac_chunks)
Path("mac/Resources/AppIcon.icns").write_bytes(struct.pack(">4sI", b"icns", len(mac_data) + 8) + mac_data)

# ICO dimensions are one byte each, with zero representing 256.
windows_sizes = [16, 20, 24, 32, 40, 48, 64, 128, 256]
images = [(icons / f"{size}.png").read_bytes() for size in windows_sizes]
header = struct.pack("<HHH", 0, 1, len(images))
offset = len(header) + 16 * len(images)
entries = []
for size, image in zip(windows_sizes, images):
    entries.append(struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(image), offset))
    offset += len(image)
Path("windows/res/app.ico").write_bytes(header + b"".join(entries + images))
PYTHON
echo "Icons updated: mac/Resources/AppIcon.icns, windows/res/app.ico"

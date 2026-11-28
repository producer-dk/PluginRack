#!/bin/zsh
# Builds dk PLUG-IN-RACK.   ./build.sh [mac|windows|all]   (default: all)
#   mac      -> "mac/build/dk PLUG-IN-RACK.app"
#   windows  -> windows/build/dist/PluginRack.exe   (cross-compiled; needs `brew install mingw-w64`)
set -euo pipefail
cd "$(dirname "$0")"
target=${1:-all}
[[ -f third_party/vst3sdk/base/source/fobject.cpp ]] || git submodule update --init --recursive
case $target in
  mac) mac/build.sh ;;
  windows|win) windows/build.sh ;;
  all) mac/build.sh && windows/build.sh ;;
  *) echo "usage: $0 [mac|windows|all]" >&2; exit 2 ;;
esac

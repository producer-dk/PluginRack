#!/bin/zsh
# Builds the Windows release (cross-compiled on macOS with mingw-w64 + NSIS):
#   windows/build/release/dk-plug-in-rack-<ver>-windows-setup.exe   installer (Start menu, uninstaller)
#   windows/build/release/dk-plug-in-rack-<ver>-windows.zip         portable copy
#   windows/build/release/dk-plug-in-rack-<ver>-windows-arm64.zip   portable copy for Windows on ARM (needs llvm-mingw)
# Version comes from ../VERSION.
set -euo pipefail
cd "$(dirname "$0")"
source ../scripts/version.sh
VER=$PR_VERSION
./build.sh
rm -rf build/release build/stage
mkdir -p build/stage build/release
cp build/dist/PluginRack.exe build/dist/vst3scan.exe build/dist/PluginRackAPO.dll build/dist/PluginRackAPOSetup.exe build/stage/
x86_64-w64-mingw32-strip build/stage/PluginRack.exe build/stage/vst3scan.exe build/stage/PluginRackAPO.dll build/stage/PluginRackAPOSetup.exe
# Notepad reads UTF-8 with a BOM reliably; use CRLF line endings.
printf '\xEF\xBB\xBF' > build/stage/README.txt
sed 's/$/\r/' installer/readme.txt >> build/stage/README.txt
# makensis crashes (std::bad_alloc) when no locale is set.
( cd installer && LC_ALL=en_US.UTF-8 makensis -V2 -DVERSION=$VER -DBUILD=$PR_BUILD PluginRack.nsi )
( cd build/stage && zip -q -X "../release/$PR_PACKAGE_NAME-$VER-windows.zip" PluginRack.exe vst3scan.exe PluginRackAPO.dll PluginRackAPOSetup.exe README.txt )
# ARM64 portable copy, when llvm-mingw is available (see toolchain.sh). Skip with NO_ARM64=1.
if [[ -z "${NO_ARM64:-}" ]] && ( ARCH=arm64; source ./toolchain.sh ) >/dev/null 2>&1; then
  ARCH=arm64 ./build.sh
  ( ARCH=arm64; source ./toolchain.sh
    rm -rf build/stage-arm64; mkdir -p build/stage-arm64
    cp $DIST/PluginRack.exe $DIST/vst3scan.exe $DIST/PluginRackAPO.dll $DIST/PluginRackAPOSetup.exe build/stage/README.txt build/stage-arm64/
    $STRIP build/stage-arm64/*.exe build/stage-arm64/*.dll
    cd build/stage-arm64 && zip -q -X "../release/$PR_PACKAGE_NAME-$VER-windows-arm64.zip" PluginRack.exe vst3scan.exe PluginRackAPO.dll PluginRackAPOSetup.exe README.txt )
else
  echo "llvm-mingw not found: skipping the ARM64 zip"
fi
shasum -a 256 build/release/*
echo "Release: windows/build/release ($VER build $PR_BUILD)"

#!/bin/zsh
# Builds the Windows release (cross-compiled on macOS with mingw-w64 + NSIS):
#   windows/build/release/dk-plug-in-rack-<ver>-windows-setup.exe   installer (x64 and ARM64: picks the files for the PC)
#   windows/build/release/dk-plug-in-rack-<ver>-windows.zip         portable copy
#   windows/build/release/dk-plug-in-rack-<ver>-windows-arm64.zip   portable copy for Windows on ARM (needs llvm-mingw)
# Version comes from ../VERSION.
#   ./release.sh           build, stage and package (the usual local release)
#   ./release.sh stage     build and stage the binaries only (build/stage, build/stage-arm64)
#   ./release.sh package   make the installer and zips from the staged binaries
# CI runs stage, has the staged binaries code-signed, then runs package (.github/workflows/release-windows.yml).
set -euo pipefail
cd "$(dirname "$0")"
source ../scripts/version.sh
VER=$PR_VERSION
MODE=${1:-all}
case $MODE in
  all|stage|package) ;;
  *) echo "usage: $0 [stage|package]" >&2; exit 1 ;;
esac
if [[ $MODE != package ]]; then
./build.sh
rm -rf build/release build/stage
mkdir -p build/stage build/release
cp build/dist/PluginRack.exe build/dist/vst3scan.exe build/dist/PluginRackAPO.dll build/dist/PluginRackAPOSetup.exe build/stage/
x86_64-w64-mingw32-strip build/stage/PluginRack.exe build/stage/vst3scan.exe build/stage/PluginRackAPO.dll build/stage/PluginRackAPOSetup.exe
# Notepad reads UTF-8 with a BOM reliably; use CRLF line endings.
printf '\xEF\xBB\xBF' > build/stage/README.txt
sed 's/$/\r/' installer/readme.txt >> build/stage/README.txt
# ARM64 build (llvm-mingw, see toolchain.sh): goes into the installer and its own portable zip. Windows on ARM
# cannot load an x64 APO into its audio engine, so a release without it would leave ARM PCs silent in APO mode.
# NO_ARM64=1 builds an x64-only installer that refuses to install on ARM64.
rm -rf build/stage-arm64
if [[ -z "${NO_ARM64:-}" ]]; then
  ( ARCH=arm64; source ./toolchain.sh ) >/dev/null 2>&1 || { echo "llvm-mingw not found (set LLVM_MINGW, or NO_ARM64=1)" >&2; exit 1; }
  ARCH=arm64 ./build.sh
  ( ARCH=arm64; source ./toolchain.sh
    mkdir -p build/stage-arm64
    cp $DIST/PluginRack.exe $DIST/vst3scan.exe $DIST/PluginRackAPO.dll $DIST/PluginRackAPOSetup.exe build/stage/README.txt build/stage-arm64/
    $STRIP build/stage-arm64/*.exe build/stage-arm64/*.dll )
fi
fi # stage

[[ $MODE == stage ]] && { echo "Staged: windows/build/stage* ($VER build $PR_BUILD)"; exit 0; }
[[ -f build/stage/PluginRack.exe ]] || { echo "nothing staged: run $0 stage first" >&2; exit 1; }
rm -rf build/release
mkdir -p build/release
NSIS_ARM64=()
[[ -f build/stage-arm64/PluginRack.exe ]] && NSIS_ARM64=(-DHAVE_ARM64)
# makensis crashes (std::bad_alloc) when no locale is set.
( cd installer && LC_ALL=en_US.UTF-8 makensis -V2 -DVERSION=$VER -DBUILD=$PR_BUILD $NSIS_ARM64 PluginRack.nsi )
( cd build/stage && zip -q -X "../release/$PR_PACKAGE_NAME-$VER-windows.zip" PluginRack.exe vst3scan.exe PluginRackAPO.dll PluginRackAPOSetup.exe README.txt )
if [[ -d build/stage-arm64 ]]; then
  ( cd build/stage-arm64 && zip -q -X "../release/$PR_PACKAGE_NAME-$VER-windows-arm64.zip" PluginRack.exe vst3scan.exe PluginRackAPO.dll PluginRackAPOSetup.exe README.txt )
fi
# Signature for the in-app updater (key: $UPDATE_SIGNING_KEY or ~/.config/dk-plug-in-rack/update-signing-key.pem)
if [[ -n "${UPDATE_SIGNING_KEY:-}" || -f ~/.config/dk-plug-in-rack/update-signing-key.pem ]]; then
  for f in build/release/*-windows-setup.exe; do ../scripts/sign-update.sh "$f"; done
else
  echo "no update signing key: installer not signed for the in-app updater" >&2
fi
shasum -a 256 build/release/*
echo "Release: windows/build/release ($VER build $PR_BUILD)"

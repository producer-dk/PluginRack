#!/bin/zsh
# Cross-compiles the Windows build of PluginRack (statically linked, no DLLs needed).
#   ./build.sh               x64 (mingw-w64 GCC)   -> windows/build/dist/
#   ARCH=arm64 ./build.sh    ARM64 (llvm-mingw)    -> windows/build/dist-arm64/
# Output: PluginRack.exe, vst3scan.exe, PluginRackAPO.dll (the audio-engine effect), PluginRackAPOSetup.exe
#   LIB_ONLY=1 ./build.sh   only builds the VST3 hosting library
set -euo pipefail
cd "$(dirname "$0")"
ROOT=..
source ../scripts/version.sh
SDK=$ROOT/third_party/vst3sdk
source ./toolchain.sh
mkdir -p $OBJ $DIST
DEFS=(-DRELEASE=1 -DUNICODE -D_UNICODE -DNOMINMAX -D_WIN32_WINNT=0x0A00 "-DPR_VERSION_W=L\"$PR_VERSION\"")
FLAGS=(-c -O2 -std=c++17 -I$SDK -I$ROOT/shared/vst3host -Isrc $DEFS -municode)
SDKSRCS=(
  $SDK/base/source/fobject.cpp $SDK/base/source/baseiids.cpp $SDK/base/source/fstring.cpp
  $SDK/base/source/updatehandler.cpp $SDK/base/source/fdebug.cpp $SDK/base/source/fbuffer.cpp
  $SDK/base/source/fstreamer.cpp $SDK/base/thread/source/flock.cpp
  $SDK/pluginterfaces/base/coreiids.cpp $SDK/pluginterfaces/base/funknown.cpp
  $SDK/pluginterfaces/base/ustring.cpp $SDK/pluginterfaces/base/conststringtable.cpp
  $SDK/public.sdk/source/common/memorystream.cpp $SDK/public.sdk/source/common/commoniids.cpp
  $SDK/public.sdk/source/common/commonstringconvert.cpp $SDK/public.sdk/source/common/threadchecker_win32.cpp
  $SDK/public.sdk/source/vst/vstinitiids.cpp $SDK/public.sdk/source/vst/utility/stringconvert.cpp
  $SDK/public.sdk/source/vst/hosting/module.cpp $SDK/public.sdk/source/vst/hosting/module_win32.cpp
  $SDK/public.sdk/source/vst/hosting/plugprovider.cpp $SDK/public.sdk/source/vst/hosting/hostclasses.cpp
  $SDK/public.sdk/source/vst/hosting/pluginterfacesupport.cpp $SDK/public.sdk/source/vst/hosting/connectionproxy.cpp
  $SDK/public.sdk/source/vst/hosting/parameterchanges.cpp $SDK/public.sdk/source/vst/hosting/eventlist.cpp
  $SDK/public.sdk/source/vst/hosting/processdata.cpp $SDK/public.sdk/source/vst/hosting/hostdataexchangehandler.cpp
)
HDRS=(src/*.h(N) apo/*.h(N) $ROOT/shared/vst3host/vst3host.h)
newest_hdr=$(ls -t $HDRS | head -1)
compile() { # src obj [lang] [extra flags...]
  local s=$1 o=$2 lang=${3:-}
  if [[ ! -f $o || $s -nt $o || build.sh -nt $o || $newest_hdr -nt $o ]]; then
    echo "  CXX ${s:t}"
    if [[ -n $lang ]]; then $CXX -x $lang $FLAGS -w $s -o $o; else $CXX $FLAGS ${@:4} $s -o $o; fi
  fi
}
# MinGW has no std::aligned_alloc: build the data-exchange handler from a copy whose alignedalloc.h
# uses _aligned_malloc/_aligned_free like MSVC (the SDK itself stays untouched).
PATCH=$OBJ/sdkpatch
mkdir -p $PATCH/hosting $PATCH/utility
for f in hosting/hostdataexchangehandler.cpp hosting/hostdataexchangehandler.h utility/ringbuffer.h; do
  cp -p $SDK/public.sdk/source/vst/$f $PATCH/$f
done
sed 's/#elif defined(_MSC_VER)$/#elif defined(_MSC_VER) || defined(__MINGW32__)/; s/^#if defined(_MSC_VER)$/#if defined(_MSC_VER) || defined(__MINGW32__)/' \
  $SDK/public.sdk/source/vst/utility/alignedalloc.h > $PATCH/utility/alignedalloc.h.new
cmp -s $PATCH/utility/alignedalloc.h.new $PATCH/utility/alignedalloc.h 2>/dev/null || mv $PATCH/utility/alignedalloc.h.new $PATCH/utility/alignedalloc.h
SDKSRCS=(${SDKSRCS:#*hostdataexchangehandler.cpp} $PATCH/hosting/hostdataexchangehandler.cpp)

libobjs=()
for s in $SDKSRCS; do o=$OBJ/sdk_${${s:t}%.*}.o; compile $s $o "" -w; libobjs+=$o; done
compile $ROOT/shared/vst3host/vst3host.mm $OBJ/vst3host.o c++; libobjs+=$OBJ/vst3host.o
rm -f $OBJ/libvst3host.a
$AR rcs $OBJ/libvst3host.a $libobjs
echo "Built $OBJ/libvst3host.a"
[[ -n "${LIB_ONLY:-}" ]] && exit 0

appobjs=()
for s in src/*.cpp; do
  [[ ${s:t} == vst3scan.cpp ]] && continue
  o=$OBJ/app_${${s:t}%.*}.o; compile $s $o "" -Wall -Wno-unknown-pragmas -Wno-missing-braces; appobjs+=$o
done
compile src/vst3scan.cpp $OBJ/vst3scan.o "" -Wall
# Every binary gets the same ProductName/ProductVersion (res/version.rc): code signing checks them.
RCDEFS=(-I res -DPR_V1=${PR_VERSION_PARTS[1]} -DPR_V2=${PR_VERSION_PARTS[2]} -DPR_V3=${PR_VERSION_PARTS[3]} -DPR_BUILD=$PR_BUILD
  "-DPR_VERSION_STR=\\\"$PR_VERSION\\\"")
$WINDRES $RCDEFS res/app.rc -O coff -o $OBJ/app.res
$WINDRES $RCDEFS res/vst3scan.rc -O coff -o $OBJ/vst3scan.res
$WINDRES $RCDEFS apo/apo.rc -O coff -o $OBJ/apo.res
$WINDRES $RCDEFS apo/apotool.rc -O coff -o $OBJ/apotool.res
LIBS=(-lole32 -loleaut32 -luuid -lcomctl32 -lcomdlg32 -lgdi32 -lgdiplus -luser32 -lshell32 -lshlwapi -lavrt -lksuser -lwinmm -ldwmapi -luxtheme -lpropsys -lwinhttp -lbcrypt)
LDFLAGS=($LDSTATIC -municode)
$CXX $LDFLAGS -mwindows $appobjs $OBJ/app.res $OBJ/libvst3host.a $LIBS -o $DIST/PluginRack.exe
$CXX $LDFLAGS -mconsole $OBJ/vst3scan.o $OBJ/vst3scan.res $OBJ/app_common.o $OBJ/libvst3host.a $LIBS -o $DIST/vst3scan.exe
# APO: the system effect DLL loaded by audiodg.exe, and its (elevated) setup tool
apoobjs=()
for s in apo/apo.cpp apo/apo_chain.cpp; do
  o=$OBJ/apo_${${s:t}%.*}.o; compile $s $o "" -Wall -Wno-unknown-pragmas -Iapo; apoobjs+=$o
done
compile apo/apotool.cpp $OBJ/apotool.o "" -Wall -Wno-unknown-pragmas -Iapo
$CXX ${LDSTATIC} -shared $apoobjs $OBJ/apo.res apo/apo.def $OBJ/libvst3host.a -lole32 -loleaut32 -luuid -luser32 -lgdi32 -lshell32 -lshlwapi \
  -o $DIST/PluginRackAPO.dll
$CXX $LDFLAGS -mwindows $OBJ/apotool.o $OBJ/apotool.res -lole32 -loleaut32 -luuid -ladvapi32 -lshell32 -luser32 \
  -o $DIST/PluginRackAPOSetup.exe
echo "Built $DIST ($ARCH): PluginRack.exe, vst3scan.exe, PluginRackAPO.dll, PluginRackAPOSetup.exe ($PR_VERSION build $PR_BUILD)"

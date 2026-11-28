#!/bin/zsh
# Builds the PR Test Gain VST3 bundle (Windows x64) into windows/build/dist/VST3/PRTestGain.vst3
set -euo pipefail
cd "$(dirname "$0")/.."
SDK=../third_party/vst3sdk
OBJ=build/obj/testplugin
OUT=build/dist/VST3/PRTestGain.vst3/Contents/x86_64-win
mkdir -p build/obj/testplugin build/dist/VST3/PRTestGain.vst3/Contents/x86_64-win
SRCS=(
  $SDK/base/source/fobject.cpp $SDK/base/source/baseiids.cpp $SDK/base/source/fstring.cpp
  $SDK/base/source/updatehandler.cpp $SDK/base/source/fdebug.cpp $SDK/base/source/fbuffer.cpp
  $SDK/base/source/fstreamer.cpp $SDK/base/thread/source/flock.cpp
  $SDK/pluginterfaces/base/coreiids.cpp $SDK/pluginterfaces/base/funknown.cpp
  $SDK/pluginterfaces/base/ustring.cpp $SDK/pluginterfaces/base/conststringtable.cpp
  $SDK/public.sdk/source/common/pluginview.cpp $SDK/public.sdk/source/common/commoniids.cpp
  $SDK/public.sdk/source/vst/vstaudioeffect.cpp $SDK/public.sdk/source/vst/vstcomponent.cpp
  $SDK/public.sdk/source/vst/vstcomponentbase.cpp $SDK/public.sdk/source/vst/vsteditcontroller.cpp
  $SDK/public.sdk/source/vst/vstbus.cpp $SDK/public.sdk/source/vst/vstparameters.cpp
  $SDK/public.sdk/source/vst/vstinitiids.cpp $SDK/public.sdk/source/main/pluginfactory.cpp
  $SDK/public.sdk/source/main/dllmain.cpp
  testplugin/testgain.cpp
)
objs=()
for s in $SRCS; do
  o=$OBJ/${${s:t}%.*}.o
  if [[ ! -f $o || $s -nt $o ]]; then
    x86_64-w64-mingw32-g++ -c -O2 -std=c++17 -I$SDK -DRELEASE=1 -DUNICODE -D_UNICODE -DNOMINMAX -w $s -o $o
  fi
  objs+=$o
done
x86_64-w64-mingw32-g++ -shared -static -static-libgcc -static-libstdc++ $objs -lole32 -luuid -lgdi32 -luser32 \
  -o $OUT/PRTestGain.vst3
echo "Built $OUT/PRTestGain.vst3"

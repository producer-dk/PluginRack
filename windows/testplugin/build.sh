#!/bin/zsh
# Builds the PR Test Gain VST3 bundle into windows/build/dist[-arm64]/VST3/PRTestGain.vst3 (ARCH=x64 | arm64)
set -euo pipefail
cd "$(dirname "$0")/.."
SDK=../third_party/vst3sdk
source ./toolchain.sh
OUT=$DIST/VST3/PRTestGain.vst3/Contents/$VSTARCH
OBJ=$OBJ/testplugin
mkdir -p $OBJ $OUT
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
    $CXX -c -O2 -std=c++17 -I$SDK -DRELEASE=1 -DUNICODE -D_UNICODE -DNOMINMAX -w $s -o $o
  fi
  objs+=$o
done
$CXX -shared $LDSTATIC $objs -lole32 -luuid -lgdi32 -luser32 \
  -o $OUT/PRTestGain.vst3
echo "Built $OUT/PRTestGain.vst3"

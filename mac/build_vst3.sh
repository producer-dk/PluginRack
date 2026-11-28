#!/bin/zsh
# Compiles the VST3 SDK hosting sources + our bridge into build/obj/libvst3host.a
set -euo pipefail
cd "$(dirname "$0")"
SDK=../third_party/vst3sdk
OBJ=build/obj
mkdir -p $OBJ
SRCS=(
  $SDK/base/source/fobject.cpp $SDK/base/source/baseiids.cpp $SDK/base/source/fstring.cpp
  $SDK/base/source/updatehandler.cpp $SDK/base/source/fdebug.cpp $SDK/base/source/fbuffer.cpp
  $SDK/base/source/fstreamer.cpp $SDK/base/source/fcommandline.h(N)
  $SDK/base/thread/source/flock.cpp
  $SDK/pluginterfaces/base/coreiids.cpp $SDK/pluginterfaces/base/funknown.cpp
  $SDK/pluginterfaces/base/ustring.cpp $SDK/pluginterfaces/base/conststringtable.cpp
  $SDK/public.sdk/source/common/memorystream.cpp $SDK/public.sdk/source/common/commoniids.cpp $SDK/public.sdk/source/common/commonstringconvert.cpp $SDK/public.sdk/source/common/threadchecker_mac.mm
  $SDK/public.sdk/source/vst/vstinitiids.cpp
  $SDK/public.sdk/source/vst/utility/stringconvert.cpp
  $SDK/public.sdk/source/vst/hosting/module.cpp $SDK/public.sdk/source/vst/hosting/module_mac.mm
  $SDK/public.sdk/source/vst/hosting/plugprovider.cpp $SDK/public.sdk/source/vst/hosting/hostclasses.cpp
  $SDK/public.sdk/source/vst/hosting/pluginterfacesupport.cpp $SDK/public.sdk/source/vst/hosting/connectionproxy.cpp
  $SDK/public.sdk/source/vst/hosting/parameterchanges.cpp $SDK/public.sdk/source/vst/hosting/eventlist.cpp
  $SDK/public.sdk/source/vst/hosting/processdata.cpp $SDK/public.sdk/source/vst/hosting/hostdataexchangehandler.cpp
  ../shared/vst3host/vst3host.mm
  Sources/drawcounter.mm
)
FLAGS=(-c -O2 -std=c++17 -arch arm64 -mmacosx-version-min=14.4 -DRELEASE=1 -I$SDK -I../shared/vst3host -fobjc-arc -w)
objs=()
for s in $SRCS; do
  [[ $s == *.h ]] && continue
  o=$OBJ/${${s:t}%.*}.o
  objs+=$o
  if [[ ! -f $o || $s -nt $o ]]; then
    if [[ $s == *.mm ]]; then clang++ -x objective-c++ $FLAGS $s -o $o
    else clang++ $FLAGS $s -o $o; fi
  fi
done
rm -f $OBJ/libvst3host.a
libtool -static -o $OBJ/libvst3host.a $objs 2>/dev/null
echo "Built $OBJ/libvst3host.a"

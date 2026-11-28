# Sourced by the Windows build scripts. ARCH=x64 (default) or ARCH=arm64.
#   x64:   mingw-w64 GCC from Homebrew (brew install mingw-w64)
#   arm64: llvm-mingw (https://github.com/mstorsjo/llvm-mingw); set LLVM_MINGW=/path/to/llvm-mingw-...,
#          or unpack it next to the repository as ../toolchains/llvm-mingw-*
# Sets: CXX AR WINDRES STRIP LDSTATIC (static runtime flags) OBJ DIST VSTARCH (bundle folder name)
ARCH=${ARCH:-x64}
case $ARCH in
  x64)
    CXX=x86_64-w64-mingw32-g++ AR=x86_64-w64-mingw32-ar WINDRES=x86_64-w64-mingw32-windres STRIP=x86_64-w64-mingw32-strip
    LDSTATIC=(-static -static-libgcc -static-libstdc++)
    OBJ=build/obj DIST=build/dist VSTARCH=x86_64-win ;;
  arm64)
    if [[ -z "${LLVM_MINGW:-}" ]]; then
      _cands=(${0:A:h}/../../toolchains/llvm-mingw-*(N/) /opt/llvm-mingw*(N/))
      (( ${#_cands} )) || { echo "llvm-mingw not found: set LLVM_MINGW (see windows/toolchain.sh)" >&2; exit 1; }
      LLVM_MINGW=${_cands[1]}
    fi
    _t=${LLVM_MINGW:A}/bin/aarch64-w64-mingw32
    CXX=$_t-clang++ AR=${LLVM_MINGW:A}/bin/llvm-ar WINDRES=$_t-windres STRIP=$_t-strip
    LDSTATIC=(-static)
    OBJ=build/obj-arm64 DIST=build/dist-arm64 VSTARCH=arm64-win ;;
  *) echo "unknown ARCH=$ARCH (x64 | arm64)" >&2; exit 1 ;;
esac

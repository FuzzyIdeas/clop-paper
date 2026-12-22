#!/usr/bin/env bash
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
CORE="$(cd "$HERE/../../core" && pwd)"
ARCH="${ARCH:-$(uname -m)}"
if [ "$ARCH" = "x86_64" ]; then
  JPEGLI="$CORE/third_party/jpegli/mac-x64"
  STATIC="$CORE/prebuilt/x64/libpdfium.a"
  WORK="$CORE/build/out/x64"
  LIBDIR="$HERE/lib/x64"
else
  JPEGLI="$CORE/third_party/jpegli/mac-arm64"
  STATIC="$CORE/prebuilt/libpdfium.a"
  WORK="$CORE/build/out"
  LIBDIR="$HERE/lib"
fi
mkdir -p "$LIBDIR"
mkdir -p "$WORK"

if [ ! -f "$STATIC" ]; then
  echo "ERROR: $STATIC not found, run core/build/apply-tree.sh first." >&2
  exit 1
fi

clang++ -std=c++17 -O2 -arch "$ARCH" -fvisibility=hidden -DNDEBUG \
  -I"$JPEGLI" -I"$JPEGLI/include" \
  -c "$CORE/src/paper_jpegli_wrap.cc" -o "$WORK/paper_jpegli_wrap.o"

clang -std=c11 -O2 -arch "$ARCH" -I"$HERE/include" \
  -c "$HERE/cpaper_wrap.c" -o "$WORK/cpaper_wrap.o"

clang++ -shared -arch "$ARCH" -o "$LIBDIR/libcloppaper.dylib" \
  "$WORK/cpaper_wrap.o" "$WORK/paper_jpegli_wrap.o" \
  -Wl,-force_load,"$STATIC" \
  "$JPEGLI/libjpegli-static.a" "$JPEGLI/libhwy.a" \
  -exported_symbols_list "$HERE/cpaper.syms" \
  -install_name @rpath/libcloppaper.dylib \
  -framework CoreFoundation -framework CoreGraphics -framework CoreText \
  -framework AppKit -framework Foundation

echo "built: $LIBDIR/libcloppaper.dylib"

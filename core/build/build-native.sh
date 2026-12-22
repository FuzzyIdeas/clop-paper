#!/usr/bin/env bash
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
CORE="$(cd "$HERE/.." && pwd)"
ROOT="$(cd "$CORE/.." && pwd)"

ARCH="${ARCH:-$(uname -m)}"
SRC="$CORE/src"
DRV="$CORE/driver"
INC="$ROOT/sdk/native/include"
if [ "$ARCH" = "x86_64" ]; then
  JPEGLI="$CORE/third_party/jpegli/mac-x64"
  STATIC="$CORE/prebuilt/x64/libpdfium.a"
  OUTDIR="$CORE/build/out/x64"
  BINDIR="$ROOT/cli/prebuilt/x64"
else
  JPEGLI="$CORE/third_party/jpegli/mac-arm64"
  STATIC="$CORE/prebuilt/libpdfium.a"
  OUTDIR="$CORE/build/out"
  BINDIR="$ROOT/cli/prebuilt"
fi
mkdir -p "$OUTDIR" "$BINDIR"

if [ ! -f "$STATIC" ]; then
  echo "ERROR: $STATIC not found." >&2
  echo "  Run core/build/apply-tree.sh first." >&2
  exit 1
fi
if ! nm "$STATIC" 2>/dev/null | grep ' T _ClopPaper_Execute' >/dev/null; then
  echo "ERROR: libpdfium.a does not export ClopPaper_*." >&2
  exit 1
fi

clang++ -std=c++17 -O2 -arch "$ARCH" -fvisibility=hidden -DNDEBUG \
  -I"$JPEGLI" -I"$JPEGLI/include" \
  -c "$SRC/paper_jpegli_wrap.cc" \
  -o "$OUTDIR/paper_jpegli_wrap.o"

clang++ -std=c++17 -arch "$ARCH" -I"$INC" -c "$DRV/clop_paper_worker.cpp" -o "$OUTDIR/clop_paper_worker.o"

clang++ -arch "$ARCH" -Wl,-dead_strip -Wl,-x -Wl,-exported_symbols_list,/dev/null -o "$BINDIR/clop-paper" \
  "$OUTDIR/clop_paper_worker.o" \
  "$OUTDIR/paper_jpegli_wrap.o" \
  -Wl,-force_load,"$STATIC" \
  "$JPEGLI/libjpegli-static.a" "$JPEGLI/libhwy.a" \
  -framework CoreFoundation -framework CoreGraphics -framework AppKit \
  -framework CoreText -framework Foundation

if [ -f "$DRV/clop_paper_render.cpp" ]; then
  clang++ -std=c++17 -arch "$ARCH" -I"$INC" -c "$DRV/clop_paper_render.cpp" -o "$OUTDIR/clop_paper_render.o"
  clang++ -arch "$ARCH" -o "$BINDIR/clop-paper-render" \
    "$OUTDIR/clop_paper_render.o" \
    "$OUTDIR/paper_jpegli_wrap.o" \
    -Wl,-force_load,"$STATIC" \
    "$JPEGLI/libjpegli-static.a" "$JPEGLI/libhwy.a" \
    -framework CoreFoundation -framework CoreGraphics -framework AppKit \
    -framework CoreText -framework Foundation
fi

# No symbols at all, apart from the system functions that dyld binds.
strip "$BINDIR/clop-paper"
[ -f "$BINDIR/clop-paper-render" ] && strip "$BINDIR/clop-paper-render"

echo "built: $BINDIR/clop-paper"

#!/usr/bin/env bash
# Usage: core/build/build-jpegli-mac.sh x86_64
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"

ARCH="${1:-$(uname -m)}"
case "$ARCH" in
  x86_64) CPU=x64 ;;
  arm64) CPU=arm64 ;;
  *) echo "unsupported arch $ARCH" >&2; exit 2 ;;
esac

# The copy of jpegli inside libjxl (v0.11.1 and older) stopped getting fixes when jpegli moved to its
# own repository.
JPEGLI_REPO="https://github.com/google/jpegli.git"
JPEGLI_REF="c7d342c25d3587ac0110c915989ad94f414b6c8d"
WORK="${CLOP_PAPER_JPEGLI_WORK:-$ROOT/core/build/jpegli-work}"
SRC="$WORK/jpegli"
BUILD="$WORK/build-jpegli-mac-$CPU"
OUT="$ROOT/core/third_party/jpegli/mac-$CPU"

mkdir -p "$WORK"
if [[ "$(git -C "$SRC" rev-parse HEAD 2>/dev/null)" != "$JPEGLI_REF" ]]; then
  rm -rf "$SRC"
  git init -q "$SRC"
  git -C "$SRC" remote add origin "$JPEGLI_REPO"
  git -C "$SRC" fetch -q --depth 1 origin "$JPEGLI_REF"
  git -C "$SRC" checkout -q FETCH_HEAD
fi
# libjpeg-turbo gives jpegli its public headers (jpeglib.h, jmorecfg.h, jconfig.h.in), Highway its SIMD code.
git -C "$SRC" submodule update -q --init --depth 1 \
  third_party/highway third_party/libjpeg-turbo third_party/skcms third_party/lcms
# error.h is rewritten below, so start from the pinned file every time.
git -C "$SRC" checkout -q -- lib/jpegli/error.h

# No jpegli messages or source paths in the binary: the error macros keep their control flow and drop
# the text, which the engine never shows anyway.
cat > "$SRC/lib/jpegli/error.h" <<'EOF_ERROR_H'
#ifndef JPEGLI_LIB_JPEGLI_ERROR_H_
#define JPEGLI_LIB_JPEGLI_ERROR_H_

#include <stdarg.h>
#include <stdint.h>

#include "lib/base/compiler_specific.h"
#include "lib/jpegli/common.h"

namespace jpegli {

bool FormatString(char* buffer, const char* format, ...);

}  // namespace jpegli

#define JPEGLI_ERROR(format, ...)                                       \
  (cinfo->err->msg_parm.s[0] = '\0'),                                   \
      (*cinfo->err->error_exit)(reinterpret_cast<j_common_ptr>(cinfo)), \
      JPEGLI_CRASH()

#define JPEGLI_WARN(format, ...)          \
  (cinfo->err->msg_parm.s[0] = '\0'),    \
      (*cinfo->err->emit_message)(reinterpret_cast<j_common_ptr>(cinfo), -1)

#define JPEGLI_TRACE(level, format, ...) \
  do {                                   \
  } while (0)

#define JPEGLI_CHECK(condition) \
  do {                          \
    if (!(condition)) {         \
      JPEGLI_ERROR("");         \
    }                           \
  } while (0)

#endif  // JPEGLI_LIB_JPEGLI_ERROR_H_
EOF_ERROR_H
PREFIX_MAPS="-fmacro-prefix-map=$SRC/lib/jpegli=s -fmacro-prefix-map=$SRC/lib/base=s -fmacro-prefix-map=$SRC/third_party/highway/hwy=s -fmacro-prefix-map=$SRC/third_party=s"

rm -rf "$BUILD"
cmake -S "$SRC" -B "$BUILD" \
  -DCMAKE_C_FLAGS="$PREFIX_MAPS" \
  -DCMAKE_CXX_FLAGS="$PREFIX_MAPS" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES="$ARCH" \
  -DCMAKE_OSX_DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET:-13.0}" \
  -DBUILD_SHARED_LIBS=OFF \
  -DBUILD_TESTING=OFF \
  -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
  -DJPEGLI_ENABLE_TOOLS=OFF \
  -DJPEGLI_ENABLE_DOXYGEN=OFF \
  -DJPEGLI_ENABLE_MANPAGES=OFF \
  -DJPEGLI_ENABLE_BENCHMARK=OFF \
  -DJPEGLI_ENABLE_FUZZERS=OFF \
  -DJPEGLI_ENABLE_DEVTOOLS=OFF \
  -DJPEGLI_ENABLE_JNI=OFF \
  -DJPEGLI_ENABLE_SJPEG=OFF \
  -DJPEGLI_ENABLE_OPENEXR=OFF \
  -DJPEGLI_ENABLE_TCMALLOC=OFF \
  -DJPEGLI_BUNDLE_LIBPNG=OFF \
  -DHWY_ENABLE_TESTS=OFF \
  -DHWY_ENABLE_EXAMPLES=OFF \
  -DHWY_ENABLE_CONTRIB=OFF \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
  >/dev/null

cmake --build "$BUILD" --target jpegli-static hwy -j "$(sysctl -n hw.ncpu)"

JPEGLI_A="$(find "$BUILD" -name 'libjpegli-static.a' | head -1)"
HWY_A="$(find "$BUILD" -name 'libhwy.a' | head -1)"
[[ -f "$JPEGLI_A" && -f "$HWY_A" ]] || { echo "jpegli build produced no archives" >&2; exit 3; }
lipo -info "$JPEGLI_A" | grep -q "$ARCH" || { echo "$JPEGLI_A is not $ARCH" >&2; exit 3; }

rm -rf "$OUT/lib/jxl"
mkdir -p "$OUT/include" "$OUT/lib/jpegli"
cp -f "$JPEGLI_A" "$OUT/libjpegli-static.a"
cp -f "$HWY_A" "$OUT/libhwy.a"

GEN_INC="$(dirname "$(find "$BUILD" -name 'jconfig.h' -path '*jpegli*' | head -1)")"
[[ -f "$GEN_INC/jmorecfg.h" && -f "$GEN_INC/jpeglib.h" ]] || {
  echo "generated jpegli headers incomplete in $GEN_INC" >&2; exit 3; }
cp -f "$GEN_INC/jconfig.h" "$GEN_INC/jmorecfg.h" "$GEN_INC/jpeglib.h" "$OUT/include/"
[[ -f "$SRC/lib/jpegli/jerror.h" ]] && cp -f "$SRC/lib/jpegli/jerror.h" "$OUT/include/jerror.h"
for h in types.h common.h encode.h decode.h; do
  [[ -f "$SRC/lib/jpegli/$h" ]] && cp -f "$SRC/lib/jpegli/$h" "$OUT/lib/jpegli/$h"
done
mkdir -p "$OUT/lib/base"
cp -f "$SRC/lib/base/include_jpeglib.h" "$OUT/lib/base/include_jpeglib.h"

echo "wrote $OUT"

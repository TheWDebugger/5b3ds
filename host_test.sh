#!/bin/sh
# Build and run the host on a desktop (no devkitPro needed) to smoke-test the JS/canvas layer.
#   tools/host_test.sh [frames] [out_prefix] [events...]
# Needs: gcc, `make deps` done. Runs the real romfs/ content and writes <out_prefix>_final.png
# (plus <out_prefix>_NNNN.png for "N:s" events). Events: "N:k:keycode", "N:c:x,y" (960x540 coords).
set -e
cd "$(dirname "$0")/.."
OUT=${OUT_DIR:-build/host}; mkdir -p "$OUT"
LIBSRC="third_party/quickjs/quickjs.c third_party/quickjs/dtoa.c third_party/quickjs/libregexp.c
        third_party/quickjs/libunicode.c $(ls third_party/plutovg/source/*.c)"
CF="-O2 -std=gnu11 -w -D_GNU_SOURCE -DPLUTOVG_BUILD_STATIC -Isource -Ithird_party/quickjs
    -Ithird_party/plutovg/include -Ithird_party/plutovg/source"
OBJS=""
for f in $LIBSRC; do   # third-party objects are cached
  o="$OUT/$(echo "$f" | tr / _).o"; [ -f "$o" ] || gcc $CF -c "$f" -o "$o"; OBJS="$OBJS $o"
done
gcc $CF source/main.c source/core/cv2d.c $OBJS -o "$OUT/5b3ds_host" -lm
FRAMES=${1:-120}; PREFIX=${2:-$OUT/shot}; [ $# -ge 2 ] && shift 2 || shift $#
"$OUT/5b3ds_host" "$FRAMES" "$PREFIX" "$@"

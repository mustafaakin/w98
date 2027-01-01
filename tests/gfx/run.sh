#!/bin/sh
# Standalone tests for src/host and src/glide. Usage: tests/gfx/run.sh [outdir]
# PNGs are written to outdir (default tests/gfx/out). GFX_WINDOW=1 also smoke-tests a real window.
set -e
cd "$(dirname "$0")/../.."
OUT=${1:-tests/gfx/out}
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
CXX=${CXX:-clang++}
if ! tests/metal.sh; then
    $CXX -std=c++20 -O1 -Isrc src/dinput.cpp src/games.cpp tests/gfx/dinput_test.cpp -o "$OUT/dinput_test"
    "$OUT/dinput_test"
    echo "gfx rendering tests skipped: no Metal device"
    exit 0
fi
FLAGS="-std=c++20 -O2 -g -fno-strict-aliasing -Isrc -Wall -Wno-unused-function -Wno-unused-variable -Wno-missing-field-initializers -Wno-unused-parameter"
LIBS=""
for f in Cocoa Metal MetalKit QuartzCore MetalFX GameController AudioToolbox CoreAudio ImageIO CoreGraphics CoreML Accelerate UniformTypeIdentifiers; do
    LIBS="$LIBS -framework $f"
done
pids=""
objs=""
for f in src/host/*.mm src/glide/*.mm src/host/*.cpp src/glide/*.cpp src/games.cpp tests/gfx/test.cpp; do
    case $f in */gamecfg.cpp) continue ;; esac
    o="$OUT/$(basename "$f").o"
    arc=""
    case $f in *.mm) arc=-fobjc-arc ;; esac
    $CXX $FLAGS $arc -c "$f" -o "$o" &
    pids="$pids $!"
    objs="$objs $o"
done
for p in $pids; do wait "$p"; done
$CXX -o "$OUT/gfx_test" $objs $LIBS
rm -f $objs
TOP=$(pwd)
ROOT=$TOP/data
# Run from another directory so the model is found through cfg.root.
cd "$OUT"
"$OUT/gfx_test" "$ROOT" "$OUT" main
W98_NO_METALFX=1 "$OUT/gfx_test" "$ROOT" "$OUT" nofx
if [ -n "$GFX_WINDOW" ]; then "$OUT/gfx_test" "$ROOT" "$OUT" window; fi
cd "$TOP"
$CXX $FLAGS -O1 -fsanitize=address,undefined src/dinput.cpp src/games.cpp tests/gfx/dinput_test.cpp -o "$OUT/dinput_test"
pids=""; objs=""
for f in src/host/*.mm src/gl/*.mm src/host/*.cpp src/gl/*.cpp src/games.cpp tests/gfx/gl_test.cpp; do
    case $f in */padmap.cpp) continue ;; esac
    o="$OUT/$(basename "$f").o"
    arc=""
    case $f in *.mm) arc=-fobjc-arc ;; esac
    $CXX $FLAGS $arc -c "$f" -o "$o" &
    pids="$pids $!"; objs="$objs $o"
done
for p in $pids; do wait "$p"; done
$CXX -o "$OUT/gl_test" $objs $LIBS
rm -f $objs
"$OUT/gl_test" "$ROOT"
"$OUT/dinput_test"
echo "gfx tests passed"

#!/bin/sh
# Standalone tests for src/ddraw.cpp and src/d3d. Usage: tests/d3d/run.sh
set -e
cd "$(dirname "$0")/../.."
tests/metal.sh || { echo "d3d tests skipped: no Metal device"; exit 0; }
SRC=${D3D_SRC:-src}
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
CXX=${CXX:-clang++}
FLAGS="-std=c++20 -O1 -g -fno-strict-aliasing -I$SRC -Isrc -Wall -Wno-unused-function -Wno-unused-variable -Wno-missing-field-initializers -Wno-unused-parameter"
LIBS=""
for f in Cocoa Metal MetalKit QuartzCore MetalFX GameController AudioToolbox CoreAudio ImageIO CoreGraphics CoreML Accelerate UniformTypeIdentifiers; do
    LIBS="$LIBS -framework $f"
done
pids=""; objs=""; i=0
for f in src/host/*.mm src/host/*.cpp "$SRC/ddraw.cpp" "$SRC"/d3d/*.cpp "$SRC"/d3d/*.mm tests/d3d/test.cpp; do
    i=$((i+1)); o="$OUT/$i.o"; arc=""
    case $f in *.mm) arc=-fobjc-arc ;; esac
    $CXX $FLAGS $arc -c "$f" -o "$o" &
    pids="$pids $!"; objs="$objs $o"
done
for p in $pids; do wait "$p"; done
$CXX -o "$OUT/d3d_test" $objs $LIBS
"$OUT/d3d_test" 1 1
"$OUT/d3d_test" 2 4
echo "d3d tests passed"

#!/bin/sh
# Standalone tests for src/dos/dvga*. Usage: tests/dvga/run.sh [outdir] [bench]
# Sample screens are written to outdir (default /tmp/w98-dvga-test). "bench" builds without sanitizers and times rendering.
set -e
cd "$(dirname "$0")/../.."
OUT=${1:-/tmp/w98-dvga-test}
SRC=src
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
CXX=${CXX:-clang++}
FLAGS="-std=c++20 -fno-strict-aliasing -Isrc -Wall -Wno-unused-function -Wno-unused-variable -Wno-missing-field-initializers -Wno-unused-parameter"
if [ -n "$2" ]; then FLAGS="$FLAGS -O2"; else FLAGS="$FLAGS -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined"; fi
pids=""; objs=""
for f in $SRC/dos/dvga*.cpp tests/dvga/test.cpp; do
    o="$OUT/$(basename "$f").o"
    $CXX $FLAGS -c "$f" -o "$o" & pids="$pids $!"; objs="$objs $o"
done
$CXX $FLAGS -fobjc-arc -c src/png.mm -o "$OUT/png.o" & pids="$pids $!"; objs="$objs $OUT/png.o"
for p in $pids; do wait "$p"; done
$CXX $FLAGS -o "$OUT/dvga_test" $objs -framework Foundation -framework CoreGraphics -framework ImageIO
rm -f $objs
"$OUT/dvga_test" "$OUT" $2
echo "dvga tests passed ($OUT)"

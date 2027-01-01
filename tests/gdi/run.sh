#!/bin/sh
# Standalone tests for src/gdi. Usage: tests/gdi/run.sh [outdir]
# The rendered sample is written to outdir/gdi.png (default /tmp/w98-gdi-test).
set -e
cd "$(dirname "$0")/../.."
OUT=${1:-/tmp/w98-gdi-test}
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
CXX=${CXX:-clang++}
FLAGS="-std=c++20 -O1 -g -fno-strict-aliasing -fsanitize=address,undefined -fno-sanitize-recover=undefined -Isrc -Wall -Wno-unused-function -Wno-unused-variable -Wno-missing-field-initializers -Wno-unused-parameter"
pids=""; objs=""
for f in src/gdi/*.cpp tests/gdi/test.cpp; do
    case "$f" in src/gdi/display.cpp|src/gdi/pixfmt.cpp) continue ;; esac
    o="$OUT/$(basename "$f").o"
    $CXX $FLAGS -c "$f" -o "$o" & pids="$pids $!"; objs="$objs $o"
done
$CXX $FLAGS -fobjc-arc -c src/png.mm -o "$OUT/png.o" & pids="$pids $!"; objs="$objs $OUT/png.o"
for p in $pids; do wait "$p"; done
$CXX $FLAGS -o "$OUT/gdi_test" $objs -framework Foundation -framework CoreGraphics -framework CoreText -framework ImageIO
rm -f $objs
"$OUT/gdi_test" "$(pwd)/data" "$OUT" main
"$OUT/gdi_test" "$(pwd)/data" "$OUT" pal8
"$OUT/gdi_test" "$(pwd)/data" "$OUT" foreign
echo "gdi tests passed ($OUT/gdi.png)"

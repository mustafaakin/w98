#!/bin/sh
# Builds and runs the DOS CPU tests. Usage: tests/dcpu/run.sh [fuzz cases]
set -e
cd "$(dirname "$0")/../.."
OUT=tests/dcpu/out
mkdir -p "$OUT/o"
CXX=${CXX:-clang++}
FLAGS="-std=c++20 -O2 -fno-strict-aliasing -Isrc -Wall -Wno-unused-function -Wno-unused-variable -Wno-missing-field-initializers -Wno-unused-parameter"
pids=""; objs=""
for f in src/cpu/*.cpp src/dos/dcpu.cpp; do
    o="$OUT/o/$(basename "$f" .cpp).o"
    $CXX $FLAGS -c "$f" -o "$o" &
    pids="$pids $!"; objs="$objs $o"
done
for t in unit fuzz bench; do $CXX $FLAGS -c "tests/dcpu/$t.cpp" -o "$OUT/$t.o" & pids="$pids $!"; done
for p in $pids; do wait "$p"; done
for t in unit fuzz bench; do $CXX $objs "$OUT/$t.o" -o "$OUT/$t"; done
"$OUT/unit"
"$OUT/fuzz" "${1:-20000}"
"$OUT/bench"
echo "dcpu tests passed"

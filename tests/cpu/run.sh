#!/bin/sh
# Builds and runs the CPU tests. Usage: tests/cpu/run.sh [fuzz scale] [bench scale]
set -e
cd "$(dirname "$0")/../.."
OUT=tests/cpu/out
mkdir -p "$OUT/o"
CXX=${CXX:-clang++}
CC=${CC:-clang}
FLAGS="-std=c++20 -O2 -g -fno-strict-aliasing -Isrc -Wall -Wno-unused-function -Wno-unused-variable -Wno-missing-field-initializers -Wno-unused-parameter"
FSCALE=${1:-1}
BSCALE=${2:-1}
set --
unset W98_CPU W98_NOJIT W98_JITDUMP

pids=""
objs=""
for f in src/cpu/*.cpp; do
    o="$OUT/o/$(basename "$f" .cpp).o"
    $CXX $FLAGS -c "$f" -o "$o" &
    pids="$pids $!"
    objs="$objs $o"
done
for t in unit fuzz bench; do
    $CXX $FLAGS -c "tests/cpu/$t.cpp" -o "$OUT/$t.o" &
    pids="$pids $!"
done
# Optional cross-check of instruction lengths against capstone.
CAP=""
CAPLIB=""
for d in /opt/homebrew /usr/local; do
    if [ -z "$CAP" ] && [ -f "$d/include/capstone/capstone.h" ] && [ -f "$d/lib/libcapstone.a" ]; then
        CAP="-DHAVE_CAPSTONE -I$d/include"
        CAPLIB="$d/lib/libcapstone.a"
    fi
done
$CXX $FLAGS $CAP -c tests/cpu/coverage.cpp -o "$OUT/coverage.o" &
pids="$pids $!"
[ -n "$CAP" ] || echo "coverage: capstone not found, length cross-check skipped"
for p in $pids; do wait "$p"; done
for t in unit fuzz bench; do $CXX $objs "$OUT/$t.o" -o "$OUT/$t"; done
$CXX $objs "$OUT/coverage.o" $CAPLIB -o "$OUT/coverage"

"$OUT/unit"
if arch -x86_64 /usr/bin/true 2>/dev/null; then
    if $CC -O2 -arch x86_64 -Wl,-pagezero_size,0x1000 tests/cpu/ref_x86.c -o "$OUT/ref_x86"; then
        "$OUT/fuzz" "$OUT/ref_x86" "$FSCALE"
    else echo "fuzz: cannot build the x86_64 reference, skipped"; fi
else
    echo "fuzz: Rosetta unavailable, skipped"
fi
for d in data/D data/C/WINDOWS; do if [ -d "$d" ]; then set -- "$@" "$d"; fi; done
if [ $# -gt 0 ]; then "$OUT/coverage" -q "$@"; else echo "coverage: no game data, skipped"; fi
"$OUT/bench" "$BSCALE"
echo "cpu tests passed"
